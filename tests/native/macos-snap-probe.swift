import Cocoa
import ScreenCaptureKit

final class ProbeWindow: NSWindow {
    var frameless = false

    override func contentRect(forFrameRect rect: NSRect) -> NSRect {
        frameless ? rect : super.contentRect(forFrameRect: rect)
    }

    override func frameRect(forContentRect rect: NSRect) -> NSRect {
        frameless ? rect : super.frameRect(forContentRect: rect)
    }

    override func sendEvent(_ event: NSEvent) {
        if event.type == .leftMouseUp && event.clickCount == 2 &&
            contentLayoutRect.contains(event.locationInWindow) &&
            contentView?.hitTest(event.locationInWindow) == nil {
            switch UserDefaults.standard.string(forKey: "AppleActionOnDoubleClick") {
            case nil, "Maximize": performZoom(nil)
            case "Minimize": performMiniaturize(nil)
            case "Fill": windowCommand("_zoomFill:")
            default: break
            }
            return
        }
        if event.type == .leftMouseDown && contentLayoutRect.contains(event.locationInWindow) &&
            contentView?.hitTest(event.locationInWindow) == nil {
            performDrag(with: event)
            return
        }
        super.sendEvent(event)
    }
}

final class Panels: NSView {
    override func hitTest(_ point: NSPoint) -> NSView? {
        let local = convert(point, from: superview)
        if local.y > bounds.height - 110 && local.x > 100 { return nil }
        return super.hitTest(point)
    }

    override func draw(_ dirtyRect: NSRect) {
        NSColor.clear.setFill()
        bounds.fill(using: .copy)
        let width = bounds.width / 3
        NSColor.white.withAlphaComponent(0.5).setFill()
        NSRect(x: width, y: 0, width: width, height: bounds.height).fill()
        NSColor.white.setFill()
        NSRect(x: 2 * width, y: 0, width: width, height: bounds.height).fill()
        NSColor.systemBlue.setFill()
        NSRect(x: 0, y: bounds.height - 110, width: bounds.width, height: 110).fill()
        ("JustCef     Drag here" as NSString).draw(at: NSPoint(x: 120, y: bounds.height - 80),
            withAttributes: [.foregroundColor: NSColor.white, .font: NSFont.systemFont(ofSize: 17)])
    }
}

let app = NSApplication.shared
let menu = NSMenu()
let windows = NSMenu(title: "Window")
let win = ProbeWindow(contentRect: NSRect(x: 0, y: 0, width: 580, height: 350),
                      styleMask: [.titled, .resizable, .closable, .miniaturizable],
                      backing: .buffered, defer: false)
let manual = CommandLine.arguments.contains("--manual")
let buttons = [NSWindow.ButtonType.closeButton, .miniaturizeButton, .zoomButton]
var failures = 0

func check(_ value: Bool, _ label: String) {
    print(value ? "PASS" : "FAIL", label)
    if !value { failures += 1 }
}

@discardableResult
func windowCommand(_ action: String) -> Bool {
    guard win.isKeyWindow else { return false }
    let menus = [windows] + windows.items.compactMap { $0.submenu }
    for m in menus {
        m.update()
        for (index, item) in m.items.enumerated() where item.action.map(NSStringFromSelector) == action {
            guard item.isEnabled, win.isKeyWindow else { return false }
            m.performActionForItem(at: index)
            return true
        }
    }
    return false
}

func settle(_ ms: Int = 700) async {
    try? await Task.sleep(nanoseconds: UInt64(ms) * 1_000_000)
}

@MainActor
func pixels(_ stage: String) async {
    do {
        let content = try await SCShareableContent.currentProcess
        guard let own = content.windows.first(where: { $0.windowID == win.windowNumber }) else {
            check(false, "probe surface missing")
            return
        }
        let filter = SCContentFilter(desktopIndependentWindow: own)
        let config = SCStreamConfiguration()
        config.width = Int(own.frame.width)
        config.height = Int(own.frame.height)
        config.showsCursor = false
        config.ignoreShadowsSingleWindow = true
        config.shouldBeOpaque = false
        let image = try await SCScreenshotManager.captureImage(contentFilter: filter, configuration: config)
        let bitmap = NSBitmapImageRep(cgImage: image)
        let alpha = [1, 3, 5].map {
            Int((bitmap.colorAt(x: image.width * $0 / 6, y: image.height / 2)!.alphaComponent * 255).rounded())
        }
        check(alpha[0] < 5 && abs(alpha[1] - 128) < 5 && alpha[2] > 250, "\(stage) alpha \(alpha)")
        if let path = ProcessInfo.processInfo.environment["SNAP_OUTPUT"] {
            try bitmap.representation(using: .png, properties: [:])?.write(
                to: URL(fileURLWithPath: path).appendingPathComponent(stage + ".png"))
        }
    } catch { check(false, "surface capture \(error)") }
}

@MainActor
func run() async {
    win.frameless = !CommandLine.arguments.contains("--control")
    if CommandLine.arguments.contains("--full-content") { win.styleMask.insert(.fullSizeContentView) }
    win.title = "JustCef Snap"
    win.titleVisibility = .hidden
    win.titlebarAppearsTransparent = true
    win.isOpaque = false
    win.backgroundColor = .clear
    win.collectionBehavior = [.fullScreenPrimary]
    win.contentView = Panels(frame: win.frame)
    win.center()
    let controls = buttons.compactMap { win.standardWindowButton($0) }
    controls.forEach { $0.isHidden = true }
    win.makeKeyAndOrderFront(nil)
    app.activate()
    await settle()
    if manual {
        print("Manual mode. Drag the blue strip to a screen edge. Quit with Command-Q.")
        fflush(stdout)
        return
    }
    check(win.isKeyWindow && win.isMovable && win.styleMask.contains(.resizable), "movable and resizable")
    check(controls.count == 3 && controls.allSatisfy { $0.isHidden }, "hidden traffic lights")
    await pixels("initial")
    let original = win.frame
    win.setFrame(NSRect(x: original.minX, y: original.minY, width: 720, height: 480), display: true)
    await settle(300)
    check(win.frame.size == NSSize(width: 720, height: 480), "resize")
    await pixels("resized")
    win.setFrame(original, display: true)
    await settle(300)
    let start = win.frame
    print("start", start, "content", win.contentView!.frame, "layout", win.contentLayoutRect)
    let visible = win.screen!.visibleFrame
    let drag = NSPoint(x: 200, y: win.contentView!.bounds.height - 74)
    check(win.contentLayoutRect.contains(drag) && win.contentView!.hitTest(drag) == nil &&
        win.contentView!.hitTest(NSPoint(x: 160, y: 100)) != nil, "drag and client hit tests")
    let point = win.convertPoint(toScreen: NSPoint(x: 500, y: 100))
    let target = { NSWindow.windowNumber(at: point, belowWindowWithWindowNumber: 0) }
    let backing = NSWindow(contentRect: start, styleMask: .borderless, backing: .buffered, defer: false)
    backing.backgroundColor = .purple
    backing.order(.below, relativeTo: win.windowNumber)
    await settle(250)
    let before = target()
    win.ignoresMouseEvents = true
    await settle(250)
    let during = target()
    win.ignoresMouseEvents = false
    await settle(250)
    check(before == win.windowNumber && during == backing.windowNumber && target() == before,
          "hit routing \(before) -> \(during) -> \(target()), expected \(win.windowNumber) -> \(backing.windowNumber)")
    backing.orderOut(nil)
    RunLoop.main.add(Timer(timeInterval: 0.3, repeats: false) { _ in windows.cancelTracking() }, forMode: .common)
    windows.popUp(positioning: nil, at: NSPoint(x: 50, y: 80), in: win.contentView)
    check(windowCommand("_zoomLeft:"), "Window menu left half")
    await settle()
    check(abs(win.frame.width - visible.width / 2) < 50 && abs(win.frame.minX - visible.minX) < 50 &&
          abs(win.frame.height - visible.height) < 50, "tiled \(win.frame) on \(visible)")
    await pixels("tiled")
    check(windowCommand("_zoomUntile:"), "restore menu")
    await settle()
    let afterTile = win.frame
    let tolerance = 1 / win.backingScaleFactor
    check(abs(afterTile.minX - start.minX) <= tolerance && abs(afterTile.maxX - start.maxX) <= tolerance &&
          abs(afterTile.minY - start.minY) <= tolerance && abs(afterTile.maxY - start.maxY) <= tolerance,
          "restored \(win.frame)")
    if [nil, "Maximize"].contains(UserDefaults.standard.string(forKey: "AppleActionOnDoubleClick")) {
        let event = NSEvent.mouseEvent(with: .leftMouseUp, location: drag, modifierFlags: [],
            timestamp: ProcessInfo.processInfo.systemUptime, windowNumber: win.windowNumber,
            context: nil, eventNumber: 1, clickCount: 2, pressure: 0)!
        win.sendEvent(event)
        await settle()
        check(win.frame != start && win.isZoomed, "double-click zoom \(win.frame)")
        if win.isZoomed { win.performZoom(nil) }
        await settle()
    }
    controls.forEach { $0.isHidden = false }
    await settle()
    check(controls.count == 3 && controls.allSatisfy { !$0.isHiddenOrHasHiddenAncestor && $0.isEnabled },
          "visible traffic lights")
    await pixels("buttons")
    let beforeFullscreen = win.frame
    win.toggleFullScreen(nil)
    await settle(1700)
    check(win.styleMask.contains(.fullScreen), "enter fullscreen")
    if win.styleMask.contains(.fullScreen) {
        win.toggleFullScreen(nil)
        await settle(1700)
    }
    check(!win.styleMask.contains(.fullScreen) && win.frame == beforeFullscreen, "exit fullscreen \(win.frame)")
    await pixels("restored")
    check(failures == 0, "complete")
    exit(failures == 0 ? 0 : 1)
}

app.setActivationPolicy(.regular)
let appItem = NSMenuItem()
menu.addItem(appItem)
let appMenu = NSMenu()
appItem.submenu = appMenu
appMenu.addItem(withTitle: "Quit", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
let item = NSMenuItem()
menu.addItem(item)
item.submenu = windows
app.mainMenu = menu
app.windowsMenu = windows
windows.addItem(withTitle: "Minimize", action: #selector(NSWindow.performMiniaturize(_:)), keyEquivalent: "m")
windows.addItem(withTitle: "Zoom", action: #selector(NSWindow.performZoom(_:)), keyEquivalent: "")
windows.addItem(.separator())
windows.addItem(withTitle: "Bring All to Front", action: #selector(NSApplication.arrangeInFront(_:)), keyEquivalent: "")
Task { @MainActor in await run() }
app.run()
