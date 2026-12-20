#!/usr/bin/env python3
import argparse
import ctypes
import json
import os
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
SKIP = 3

import jcipc
from jcipc import C, OK, W, Rd, Ctl, PageServer


def skip(reason):
    print('SKIP: ' + reason)
    sys.exit(SKIP)


class XImage(ctypes.Structure):
    _fields_ = [('width', ctypes.c_int), ('height', ctypes.c_int), ('xoffset', ctypes.c_int), ('format', ctypes.c_int),
                ('data', ctypes.POINTER(ctypes.c_ubyte)), ('byte_order', ctypes.c_int), ('bitmap_unit', ctypes.c_int),
                ('bitmap_bit_order', ctypes.c_int), ('bitmap_pad', ctypes.c_int), ('depth', ctypes.c_int),
                ('bytes_per_line', ctypes.c_int), ('bits_per_pixel', ctypes.c_int)]


class X11:
    def __init__(self, display_name):
        self.x11 = ctypes.cdll.LoadLibrary('libX11.so.6')
        self.xtst = ctypes.cdll.LoadLibrary('libXtst.so.6')
        self.x11.XOpenDisplay.restype = ctypes.c_void_p
        self.x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
        self.x11.XDefaultRootWindow.restype = ctypes.c_ulong
        self.x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
        self.x11.XGetImage.restype = ctypes.POINTER(XImage)
        self.x11.XGetImage.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int, ctypes.c_uint,
                                       ctypes.c_uint, ctypes.c_ulong, ctypes.c_int]
        self.x11.XDestroyImage.argtypes = [ctypes.POINTER(XImage)]
        self.x11.XFlush.argtypes = [ctypes.c_void_p]
        self.x11.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self.x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
        self.xtst.XTestFakeMotionEvent.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
        self.xtst.XTestFakeButtonEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
        self.display = self.x11.XOpenDisplay(display_name.encode())
        if not self.display:
            raise RuntimeError('cannot open X display ' + display_name)
        self.root = self.x11.XDefaultRootWindow(self.display)

    def pixel(self, x, y):
        self.x11.XSync(self.display, 0)
        image = self.x11.XGetImage(self.display, self.root, x, y, 1, 1, 0xffffffff, 2)
        if not image:
            raise RuntimeError('XGetImage failed')
        try:
            data = image.contents.data
            return data[2], data[1], data[0]
        finally:
            self.x11.XDestroyImage(image)

    def click(self, x, y):
        self.xtst.XTestFakeMotionEvent(self.display, -1, x, y, 0)
        self.x11.XFlush(self.display)
        time.sleep(0.3)
        self.xtst.XTestFakeButtonEvent(self.display, 1, 1, 0)
        self.xtst.XTestFakeButtonEvent(self.display, 1, 0, 0)
        self.x11.XFlush(self.display)
        time.sleep(0.3)

    def close(self):
        self.x11.XCloseDisplay(self.display)

failures = []


def check(condition, message):
    print(('PASS ' if condition else 'FAIL ') + message)
    if not condition:
        failures.append(message)


def near(actual, expected, tolerance=12):
    return all(abs(a - e) <= tolerance for a, e in zip(actual, expected))


def request(ctl, opcode, body):
    status, payload = ctl.result(ctl.call(opcode, body))
    if status != OK:
        raise AssertionError('native request %s failed: %r' % (opcode, payload))
    return payload


def evaluate(ctl, window, expression):
    params = json.dumps(dict(expression=expression, returnByValue=True)).encode()
    reader = Rd(request(ctl, C['ExecuteDevTools'], W().i32(window).s('Runtime.evaluate').b1(True).by(params).b))
    if not reader.b1():
        raise AssertionError('Runtime.evaluate failed')
    return json.loads(reader.by()).get('result', {}).get('value')


def runtime_transparency(ctl):
    status, payload = ctl.result(ctl.call(C['GetRuntimeInfo'], b''))
    if status != OK or len(payload) != 3:
        raise AssertionError('runtime info: %r' % ((status, payload),))
    return payload[2]


def stop(ctl):
    if ctl is None:
        return
    if not ctl.closed.is_set():
        ctl.notify(jcipc.CN['Exit'])
        ctl.closed.wait(15)
    ctl.close()


class X11Desktop:
    ozone = 'x11'
    settle = 0.3

    @staticmethod
    def missing():
        compositor = shutil.which('xcompmgr') or shutil.which('picom')
        for tool, path in (('Xvfb', shutil.which('Xvfb')), ('xcompmgr or picom', compositor), ('cc', shutil.which('cc'))):
            if not path:
                return tool + ' is not installed'
        return None

    def __init__(self, work, processes):
        read_fd, write_fd = os.pipe()
        try:
            processes.append(subprocess.Popen(
                ['Xvfb', '-displayfd', str(write_fd), '-screen', '0', '1920x1080x24',
                 '+extension', 'Composite', '-nolisten', 'tcp'], pass_fds=(write_fd,),
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
        finally:
            os.close(write_fd)
        with os.fdopen(read_fd) as ready:
            number = ready.readline().strip()
        if not number.isdigit():
            raise RuntimeError('Xvfb did not allocate a display')
        display = ':' + number
        os.environ['DISPLAY'] = display
        os.environ.pop('WAYLAND_DISPLAY', None)
        self.x = X11(display)
        compositor = shutil.which('xcompmgr') or shutil.which('picom')
        args = [compositor] if compositor.endswith('xcompmgr') else [compositor, '--backend', 'xrender']
        self.compositor = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        processes.append(self.compositor)
        binary = work / 'backdrop'
        subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', str(HERE / 'x11_backdrop.c'), '-lX11', '-o', str(binary)], check=True)
        backdrop = subprocess.Popen([str(binary)], stdout=subprocess.PIPE, text=True)
        processes.append(backdrop)
        ready = backdrop.stdout.readline().split()
        if not ready or ready[0] != 'READY':
            raise AssertionError('backdrop did not start')
        self.clicks = queue.Queue()
        threading.Thread(target=lambda: [self.clicks.put(line.split()) for line in backdrop.stdout], daemon=True).start()
        time.sleep(1)

    def pixel(self, x, y):
        return self.x.pixel(x, y)

    def click(self, x, y):
        self.x.click(x, y)

    def place(self, ctl, window, title, x, y):
        request(ctl, C['SetPosition'], W().i32(window).i32(x).i32(y).b)

    def add_receiver(self, ctl, server):
        pass

    def passed_clicks(self, ctl):
        result = []
        while not self.clicks.empty():
            result.append(self.clicks.get())
        return result

    def finish(self, ctl):
        stop(ctl)
        self.compositor.terminate()
        self.compositor.wait(10)
        ctl = Ctl(['--ozone-platform=x11'])
        ctl.wait_note('Ready')
        check(runtime_transparency(ctl) == 0, 'runtime reports no transparency support without a compositor')
        return ctl

    def close(self):
        self.x.close()


class WaylandDesktop:
    ozone = 'wayland'
    settle = 0.8

    @classmethod
    def missing(cls):
        tools = ['sway', 'swaymsg', 'swaybg', 'grim', 'wayland-scanner', 'cc'] + (['Xwayland'] if cls.ozone == 'x11' else [])
        for tool in tools:
            if not shutil.which(tool):
                return tool + ' is not installed'
        return None

    def __init__(self, work, processes):
        xwayland = self.ozone == 'x11'
        info = work / 'sway-env'
        config = work / 'sway.conf'
        config.write_text('\n'.join([
            'output HEADLESS-1 resolution 1920x1080 position 0 0 scale 1 bg #ff00ff solid_color',
            'default_border none',
            'default_floating_border none',
            'focus_follows_mouse no',
            'for_window [title=".*"] floating enable',
            'xwayland ' + ('enable' if xwayland else 'disable'),
            "exec sh -c 'echo \"$WAYLAND_DISPLAY $SWAYSOCK ${DISPLAY:--}\" > %s'" % info,
        ]) + '\n')
        env = {k: v for k, v in os.environ.items() if k not in ('WAYLAND_DISPLAY', 'DISPLAY', 'SWAYSOCK')}
        env.update(WLR_BACKENDS='headless', WLR_HEADLESS_OUTPUTS='1', WLR_LIBINPUT_NO_DEVICES='1', WLR_RENDERER='pixman')
        processes.append(subprocess.Popen(['sway', '-c', str(config)], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
        deadline = time.time() + 15
        while not (info.exists() and info.read_text().strip()):
            if time.time() > deadline:
                raise AssertionError('headless sway did not start')
            time.sleep(0.1)
        display, socket, x_display = info.read_text().split()
        os.environ.pop('DISPLAY', None)
        os.environ['WAYLAND_DISPLAY'] = display
        os.environ['SWAYSOCK'] = socket
        if xwayland:
            if x_display == '-':
                raise AssertionError('sway did not start XWayland')
            os.environ['DISPLAY'] = x_display
        self.receiver = None

        protocol = HERE / 'wlr-virtual-pointer-unstable-v1.xml'
        header = work / 'wlr-virtual-pointer-unstable-v1-client-protocol.h'
        code = work / 'wlr-virtual-pointer-unstable-v1-protocol.c'
        binary = work / 'wayland-pointer'
        subprocess.run(['wayland-scanner', 'client-header', str(protocol), str(header)], check=True)
        subprocess.run(['wayland-scanner', 'private-code', str(protocol), str(code)], check=True)
        subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter', '-I', str(work),
                        str(HERE / 'wayland_pointer.c'), str(code), '-lwayland-client', '-o', str(binary)], check=True)
        self.pointer = subprocess.Popen([str(binary), '1920', '1080'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        processes.append(self.pointer)
        if self.pointer.stdout.readline().strip() != 'READY':
            raise AssertionError('virtual pointer did not start')
        time.sleep(1)

    def swaymsg(self, *command):
        result = subprocess.run(['swaymsg', *command], capture_output=True, text=True, timeout=20)
        if result.returncode != 0:
            raise AssertionError('swaymsg %r failed: %s' % (command, result.stdout + result.stderr))

    def pixel(self, x, y):
        data = subprocess.check_output(['grim', '-g', '%d,%d 1x1' % (x, y), '-t', 'ppm', '-'], timeout=20)
        return tuple(data[-3:])

    def pointer_command(self, command):
        self.pointer.stdin.write(command + '\n')
        self.pointer.stdin.flush()
        if self.pointer.stdout.readline().strip() != 'OK':
            raise AssertionError('virtual pointer failed: ' + command)

    def click(self, x, y):
        self.pointer_command('move %d %d' % (x - 1, y))
        time.sleep(0.05)
        self.pointer_command('move %d %d' % (x, y))
        time.sleep(self.settle)
        self.pointer_command('press')
        self.pointer_command('release')
        time.sleep(0.3)

    def place(self, ctl, window, title, x, y):
        request(ctl, C['SetTitle'], W().i32(window).s(title).b)
        deadline = time.time() + 10
        while True:
            try:
                self.swaymsg('[title="^%s$"]' % title, 'move', 'position', str(x), str(y))
                break
            except AssertionError:
                if time.time() > deadline:
                    raise
                time.sleep(0.1)

    def add_receiver(self, ctl, server):
        self.receiver = ctl.create(server.origin + '/click-receiver.html', bridge=False, frameless=True)
        ctl.wait_note('LoadingState', lambda r: r.i32() == self.receiver and not r.b1())
        request(ctl, C['SetTitle'], W().i32(self.receiver).s('click-receiver').b)
        deadline = time.time() + 10
        while True:
            try:
                self.swaymsg('[title="^click-receiver$"]', 'floating', 'disable')
                break
            except AssertionError:
                if time.time() > deadline:
                    raise
                time.sleep(0.1)
        time.sleep(0.5)

    def passed_clicks(self, ctl):
        return evaluate(ctl, self.receiver, 'clicks.splice(0)') if self.receiver else []

    def finish(self, ctl):
        return ctl

    def close(self):
        pass


class XWaylandDesktop(WaylandDesktop):
    ozone = 'x11'

    def add_receiver(self, ctl, server):
        self.receiver_ctl = Ctl(['--ozone-platform=wayland'])
        self.receiver_ctl.wait_note('Ready')
        super().add_receiver(self.receiver_ctl, server)

    def passed_clicks(self, ctl):
        return super().passed_clicks(self.receiver_ctl) if self.receiver else []

    def finish(self, ctl):
        stop(getattr(self, 'receiver_ctl', None))
        return ctl


def main():
    parser = argparse.ArgumentParser(description='Linux transparency and click-through check.')
    parser.add_argument('--backend', choices=['x11', 'wayland', 'xwayland'], default=os.environ.get('JUSTCEF_TEST_BACKEND', 'x11'))
    args = parser.parse_args()
    if not sys.platform.startswith('linux'):
        skip('Linux only')
    native = os.environ.get('JUSTCEF_NATIVE', '')
    if not native or not Path(native).is_file():
        skip('JUSTCEF_NATIVE is not set to a patched runtime')
    Desktop = {'x11': X11Desktop, 'wayland': WaylandDesktop, 'xwayland': XWaylandDesktop}[args.backend]
    reason = Desktop.missing()
    if reason:
        skip(reason)
    jcipc.NATIVE = str(Path(native).resolve())

    work = Path(tempfile.mkdtemp(prefix='justcef-transparency-'))
    processes = []
    ctl = None
    server = None
    desktop = None
    try:
        desktop = Desktop(work, processes)
        server = PageServer(str(HERE.parent / 'pages'))
        url = server.origin + '/transparency-probe.html'
        ctl = Ctl(['--ozone-platform=' + desktop.ozone, '--enable-logging=stderr'])
        ctl.wait_note('Ready')
        check(runtime_transparency(ctl) == 1, '%s: runtime reports transparency support' % desktop.ozone)

        tx, ty = 100, 100
        ox, oy = 1000, 100
        transparent = ctl.create(url, bridge=False, frameless=True, transparent=True, captions=True)
        ctl.wait_note('LoadingState', lambda r: r.i32() == transparent and not r.b1())
        desktop.place(ctl, transparent, 'probe-transparent', tx, ty)
        opaque = ctl.create(url, bridge=False, frameless=True)
        ctl.wait_note('LoadingState', lambda r: r.i32() == opaque and not r.b1())
        desktop.place(ctl, opaque, 'probe-opaque', ox, oy)
        time.sleep(1.5)

        magenta, black, green = (255, 0, 255), (0, 0, 0), (0, 255, 0)
        check(near(desktop.pixel(tx + 600, ty + 500), magenta), 'transparent area shows the backdrop')
        check(near(desktop.pixel(tx + 70, ty + 70), black), 'opaque box stays opaque')
        check(near(desktop.pixel(tx + 190, ty + 70), (255, 128, 255), 20), '50% white blends with the backdrop')
        check(near(desktop.pixel(tx + 310, ty + 70), green), 'interactive box is drawn')
        check(not near(desktop.pixel(ox + 600, oy + 500), magenta, 40), 'opaque window does not show the backdrop')

        for window, name in ((transparent, 'transparent'), (opaque, 'opaque')):
            check(evaluate(ctl, window, 'typeof window.justcef') == 'undefined', 'nothing added to the %s page by default' % name)

        desktop.add_receiver(ctl, server)
        check(near(desktop.pixel(tx + 70, ty + 70), black), 'transparent window stays above whatever is behind it')

        def page_clicks():
            return evaluate(ctl, transparent, 'JSON.stringify(clicks.splice(0))')

        def expect_clicks(page, passed, message):
            seen_page, seen_passed = page_clicks(), desktop.passed_clicks(ctl)
            ok = seen_page == page and (passed is None or len(seen_passed) == passed)
            check(ok, message if ok else '%s (page %s, passed through %r)' % (message, seen_page, seen_passed))

        def set_mode(mode):
            request(ctl, C['SetClickThrough'], W().i32(transparent).u8(mode).b)
            time.sleep(desktop.settle)

        desktop.click(tx + 200, ty + 160)
        expect_clicks('["BODY"]', 0, 'Off: transparent area clicks reach the page')

        set_mode(1)
        desktop.click(tx + 310, ty + 70)
        expect_clicks('[]', 1, 'Window: clicks on content pass through')

        set_mode(2)
        check(evaluate(ctl, transparent, "!('justcef' in window)"), 'Content: no page API')
        desktop.click(tx + 200, ty + 160)
        expect_clicks('[]', 1, 'Content: transparent area passes through')
        desktop.click(tx + 310, ty + 160)
        expect_clicks('[]', 1, 'Content: pointer-events: none decoration passes through')
        desktop.click(tx + 310, ty + 70)
        expect_clicks('["button"]', 0, 'Content: interactive element takes the click')

        evaluate(ctl, transparent, "document.getElementById('button').style.pointerEvents = 'none'")
        time.sleep(desktop.settle)
        desktop.click(tx + 310, ty + 70)
        expect_clicks('[]', 1, 'Content: CSS can make an interactive element pass clicks through')

        request(ctl, C['LoadUrl'], W().i32(transparent).s(url + '?reload').b)
        ctl.wait_note('LoadingState', lambda r: r.i32() == transparent and not r.b1())
        time.sleep(desktop.settle)
        check(evaluate(ctl, transparent, "!('justcef' in window)"), 'Content: no page API after navigation')
        desktop.click(tx + 310, ty + 70)
        expect_clicks('["button"]', 0, 'Content: navigation uses the new page layout')

        if isinstance(desktop, WaylandDesktop):
            evaluate(ctl, transparent, '''(() => {
                const button = document.getElementById('button');
                const bounds = button.getBoundingClientRect.bind(button);
                window.scans = 0;
                button.getBoundingClientRect = () => { ++window.scans; return bounds(); };
            })()''')
            time.sleep(desktop.settle)
            check(evaluate(ctl, transparent, 'scans > 0'), 'Content: visible window scans input regions')
            request(ctl, C['WindowHide'], W().i32(transparent).b)
            time.sleep(desktop.settle)
            evaluate(ctl, transparent, 'scans = 0')
            time.sleep(desktop.settle)
            check(evaluate(ctl, transparent, 'scans === 0'), 'Content: hidden window stops scanning')
            request(ctl, C['WindowShow'], W().i32(transparent).b)
            desktop.place(ctl, transparent, 'probe-shown', tx, ty)
            time.sleep(desktop.settle)
            check(evaluate(ctl, transparent, 'scans > 0'), 'Content: shown window resumes scanning')

        set_mode(0)
        check(evaluate(ctl, transparent, 'typeof window.justcef') == 'undefined', 'Off again: no page API')
        desktop.click(tx + 200, ty + 160)
        expect_clicks('["BODY"]', 0, 'Off again: the window takes clicks')

        request(ctl, C['LoadUrl'], W().i32(transparent).s(server.origin + '/frameless.html').b)
        ctl.wait_note('LoadingState', lambda r: r.i32() == transparent and not r.b1())
        desktop.place(ctl, transparent, 'probe-caption', tx, ty)
        time.sleep(desktop.settle)
        x, y = evaluate(ctl, transparent, """(() => {
            const rect = document.querySelector('[data-justcef-caption="close"]').getBoundingClientRect();
            return [Math.round(rect.left + rect.width / 2), Math.round(rect.top + rect.height / 2)];
        })()""")
        desktop.click(tx + x, ty + y)
        ctl.wait_note('WindowClosed', lambda r: r.i32() == transparent, timeout=5)
        print('PASS native pointer click on a caption button inside a draggable header')

        ctl = desktop.finish(ctl)
    finally:
        stop(ctl)
        if server:
            server.close()
        if desktop:
            desktop.close()
        for process in reversed(processes):
            process.terminate()
            try:
                process.wait(10)
            except subprocess.TimeoutExpired:
                process.kill()
        shutil.rmtree(work, ignore_errors=True)

    if failures:
        print('%d check(s) failed' % len(failures))
        sys.exit(1)
    print('All transparency checks passed')


if __name__ == '__main__':
    main()
