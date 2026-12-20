#define _WIN32_WINNT 0x0A00
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <windowsx.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <cstdio>
#include <vector>
#include <thread>
#include <cstring>

using Microsoft::WRL::ComPtr;
static FILE* logFile;
static HWND backdrop;
static RECT work;
static bool opaque;
static const char* mode;

static void check(HRESULT hr) {
    if (FAILED(hr)) throw hr;
}

static void pump(int ms) {
    ULONGLONG until = GetTickCount64() + ms;
    MSG msg;
    do {
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        Sleep(5);
    } while (GetTickCount64() < until);
}

static LRESULT CALLBACK proc(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCALCSIZE) return 0;
    if (msg == WM_NCHITTEST) {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(window, &p);
        RECT r;
        GetClientRect(window, &r);
        if (!IsZoomed(window)) {
            int x = p.x < 7 ? -1 : p.x >= r.right - 7 ? 1 : 0;
            int y = p.y < 7 ? -1 : p.y >= r.bottom - 7 ? 1 : 0;
            if (y < 0) return x < 0 ? HTTOPLEFT : x ? HTTOPRIGHT : HTTOP;
            if (y > 0) return x < 0 ? HTBOTTOMLEFT : x ? HTBOTTOMRIGHT : HTBOTTOM;
            if (x) return x < 0 ? HTLEFT : HTRIGHT;
        }
        if (p.y < 46) return p.x >= r.right - 56 ? HTMAXBUTTON : HTCAPTION;
        return HTCLIENT;
    }
    if (msg == WM_ERASEBKGND) return TRUE;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(window, &ps);
        if (opaque) {
            RECT r;
            GetClientRect(window, &r);
            FillRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
            RECT button{r.right - 56, 0, r.right, 46};
            FillRect(dc, &button, (HBRUSH)GetStockObject(GRAY_BRUSH));
        }
        EndPaint(window, &ps);
        return 0;
    }
    return DefWindowProc(window, msg, w, l);
}

struct Composition {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<IDCompositionDevice> compositor;
    ComPtr<IDCompositionTarget> target;
    ComPtr<IDCompositionVisual> visual;
    void init(HWND window) {
        HRESULT hr = E_FAIL;
        for (auto type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
            hr = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
            fprintf(logFile, "D3D %s %08lx\n", type == D3D_DRIVER_TYPE_WARP ? "warp" : "hardware", hr);
            if (SUCCEEDED(hr)) break;
        }
        check(hr);
        ComPtr<IDXGIDevice> dxgi;
        check(device.As(&dxgi));
        ComPtr<IDXGIAdapter> adapter;
        check(dxgi->GetAdapter(&adapter));
        DXGI_ADAPTER_DESC desc{};
        check(adapter->GetDesc(&desc));
        fprintf(logFile, "adapter %ls\n", desc.Description);
        ComPtr<IDXGIFactory2> factory;
        check(adapter->GetParent(IID_PPV_ARGS(&factory)));
        DXGI_SWAP_CHAIN_DESC1 config{};
        config.Width = 480;
        config.Height = 300;
        config.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        config.SampleDesc.Count = 1;
        config.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        config.BufferCount = 2;
        config.Scaling = DXGI_SCALING_STRETCH;
        config.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        config.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        check(factory->CreateSwapChainForComposition(device.Get(), &config, nullptr, &chain));
        check(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&compositor)));
        check(compositor->CreateTargetForHwnd(window, TRUE, &target));
        check(compositor->CreateVisual(&visual));
        check(visual->SetContent(chain.Get()));
        check(target->SetRoot(visual.Get()));
        check(compositor->Commit());
    }
    void render(HWND window) {
        RECT r;
        GetClientRect(window, &r);
        int width = r.right, height = r.bottom;
        check(chain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0));
        ComPtr<ID3D11Texture2D> texture;
        check(chain->GetBuffer(0, IID_PPV_ARGS(&texture)));
        std::vector<unsigned> pixels(width * height);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                pixels[y * width + x] = y < 46 ? (x >= width - 56 ? 0xff3487df : 0xff223044)
                    : x < width / 3 ? 0 : x < width * 2 / 3 ? 0x80808080 : 0xffffffff;
        context->UpdateSubresource(texture.Get(), 0, nullptr, pixels.data(), width * 4, 0);
        check(chain->Present(1, 0));
    }
};

static void capture(HWND window, const char* stage) {
    RECT r;
    GetWindowRect(window, &r);
    using Arranged = BOOL(WINAPI*)(HWND);
    auto arranged = reinterpret_cast<Arranged>(GetProcAddress(GetModuleHandle(L"user32"), "IsWindowArranged"));
    HDC screen = GetDC(nullptr);
    int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    auto& h = info.bmiHeader;
    h.biSize = sizeof(h);
    h.biWidth = width;
    h.biHeight = -height;
    h.biPlanes = 1;
    h.biBitCount = 32;
    void* data = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &data, nullptr, 0);
    auto old = SelectObject(dc, bitmap);
    if (!data || !BitBlt(dc, 0, 0, width, height, screen, 0, 0, SRCCOPY | CAPTUREBLT))
        throw E_FAIL;
    fprintf(logFile, "%s %s foreground=%d arranged=%d zoom=%d rect=%ld,%ld,%ld,%ld RGB",
            mode, stage, GetForegroundWindow() == window, arranged ? arranged(window) : -1,
            IsZoomed(window), r.left, r.top, r.right, r.bottom);
    for (int i : {1, 3, 5}) {
        COLORREF c = GetPixel(dc, r.left + (r.right - r.left) * i / 6, (r.top + r.bottom) / 2);
        fprintf(logFile, " %02x%02x%02x", GetRValue(c), GetGValue(c), GetBValue(c));
    }
    fprintf(logFile, "\n");
    char name[100];
    snprintf(name, sizeof(name), "%s-%s.bmp", mode, stage);
    FILE* file = fopen(name, "wb");
    if (file) {
        BITMAPFILEHEADER header{};
        header.bfType = 0x4d42;
        header.bfOffBits = sizeof(header) + sizeof(h);
        header.bfSize = header.bfOffBits + width * height * 4;
        fwrite(&header, sizeof(header), 1, file);
        fwrite(&h, sizeof(h), 1, file);
        fwrite(data, 4, width * height, file);
        fclose(file);
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
}

static void movePointer(int x, int y) {
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
    input.mi.dx = (x * 65536 + 32768) / GetSystemMetrics(SM_CXSCREEN);
    input.mi.dy = (y * 65536 + 32768) / GetSystemMetrics(SM_CYSCREEN);
    if (!SendInput(1, &input, sizeof(input))) throw E_FAIL;
}

static void scenario(bool drag) {
    bool standard = mode[0] == 's';
    DWORD style = WS_OVERLAPPEDWINDOW;
    if (mode[0] == 'c') style &= ~WS_SYSMENU;
    int x = (work.right - 480) / 2, y = (work.bottom - 300) / 2;
    HWND window = CreateWindowEx(opaque ? 0 : WS_EX_NOREDIRECTIONBITMAP, standard ? L"Standard" : L"SnapProbe",
        L"JustCef Snap", style, x, y, 480, 300, nullptr, nullptr, GetModuleHandle(nullptr), nullptr);
    if (!window) throw HRESULT_FROM_WIN32(GetLastError());
    DWORD color = 0xfffffffe;
    if (!standard) DwmSetWindowAttribute(window, 34, &color, sizeof(color));
    try {
        Composition comp;
        if (!opaque) {
            comp.init(window);
            comp.render(window);
        }
        ShowWindow(window, SW_SHOW);
        SetForegroundWindow(window);
        SetCursorPos(x + 110, y + 23);
        pump(650);
        if (!drag) {
            capture(window, "initial");
            int button = x + (standard ? 405 : 452);
            int top = y + (standard ? 17 : 23);
            for (int i = 0; i < 12; ++i) {
                movePointer(button - 110 + 10 * i, top);
                pump(25);
            }
            POINT p;
            GetCursorPos(&p);
            fprintf(logFile, "hover hit=%lld\n", (long long)SendMessage(window, WM_NCHITTEST, 0, MAKELPARAM(p.x, p.y)));
            pump(2400);
            capture(window, "hover");
            movePointer(x + 110, y + 23);
            pump(900);
            if (standard && GetForegroundWindow() == window) {
                keybd_event(VK_LWIN, 0, KEYEVENTF_EXTENDEDKEY, 0);
                keybd_event('Z', 0, 0, 0);
                keybd_event('Z', 0, KEYEVENTF_KEYUP, 0);
                keybd_event(VK_LWIN, 0, KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP, 0);
                pump(1500);
                capture(window, "layouts");
                keybd_event(VK_ESCAPE, 0, 0, 0);
                keybd_event(VK_ESCAPE, 0, KEYEVENTF_KEYUP, 0);
                pump(700);
            }
        }
        if (GetForegroundWindow() != window) throw E_ACCESSDENIED;
        if (drag) {
            std::thread input([x, y] {
                mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
                for (int i = 1; i <= 30; ++i) {
                    Sleep(25);
                    SetCursorPos((x + 110) * (30 - i) / 30, y + 23 + i * 4);
                }
                Sleep(750);
                mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
            });
            pump(1800);
            input.join();
        } else {
            SetCursorPos(x + 110, y + 23);
            pump(800);
            keybd_event(VK_LWIN, 0, KEYEVENTF_EXTENDEDKEY, 0);
            keybd_event(VK_LEFT, 0, KEYEVENTF_EXTENDEDKEY, 0);
            keybd_event(VK_LEFT, 0, KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP, 0);
            keybd_event(VK_LWIN, 0, KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP, 0);
        }
        pump(1500);
        if (!opaque) comp.render(window);
        pump(300);
        capture(window, drag ? "drag" : "keyboard");
    } catch (HRESULT hr) {
        fprintf(logFile, "%s error %08lx\n", mode, hr);
    }
    DestroyWindow(window);
    pump(350);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR args, int) {
    SetProcessDPIAware();
    logFile = fopen("snap.txt", "w");
    if (!logFile) return 1;
    setbuf(logFile, nullptr);
    DEVMODE original{};
    original.dmSize = sizeof(original);
    bool changed = false;
    if (strcmp(args, "--large") == 0 && EnumDisplaySettings(nullptr, ENUM_CURRENT_SETTINGS, &original)) {
        DEVMODE candidate{};
        candidate.dmSize = sizeof(candidate);
        for (DWORD i = 0; EnumDisplaySettings(nullptr, i, &candidate); ++i) {
            if (candidate.dmBitsPerPel == 32 && candidate.dmPelsWidth >= 1280 &&
                candidate.dmPelsWidth <= 1920 && candidate.dmPelsHeight >= 768 &&
                ChangeDisplaySettings(&candidate, CDS_FULLSCREEN) == DISP_CHANGE_SUCCESSFUL) {
                changed = true;
                pump(2000);
                break;
            }
        }
    }
    SystemParametersInfo(SPI_GETWORKAREA, 0, &work, 0);
    fprintf(logFile, "work %ld,%ld,%ld,%ld\n", work.left, work.top, work.right, work.bottom);
    WNDCLASS wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = proc;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"SnapProbe";
    RegisterClass(&wc);
    wc.lpfnWndProc = DefWindowProc;
    wc.lpszClassName = L"Standard";
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    RegisterClass(&wc);
    wc.lpszClassName = L"Backdrop";
    wc.hbrBackground = CreateSolidBrush(RGB(32, 96, 160));
    RegisterClass(&wc);
    backdrop = CreateWindowEx(WS_EX_TOOLWINDOW, L"Backdrop", L"", WS_POPUP | WS_VISIBLE,
        0, 0, work.right, work.bottom, nullptr, nullptr, instance, nullptr);
    pump(500);
    for (auto name : {"standard", "opaque", "transparent", "cef"}) {
        mode = name;
        opaque = name[0] == 'o' || name[0] == 's';
        scenario(false);
        scenario(true);
    }
    DestroyWindow(backdrop);
    if (changed) ChangeDisplaySettings(&original, 0);
    fclose(logFile);
    return 0;
}
