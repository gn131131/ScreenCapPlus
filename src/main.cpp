#include "capture.h"
#include "floating.h"

namespace
{
NOTIFYICONDATAW g_tray{};
HWND g_trayWnd = nullptr;
bool g_capturing = false;
ULONG_PTR g_gdiplusToken = 0;

void ShowTrayMenu(HWND hwnd)
{
    POINT pt{};
    GetCursorPos(&pt);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IDM_CAPTURE, L"开始截图(&S)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_HIDE_ALL, L"隐藏全部(&H)");
    AppendMenuW(menu, MF_STRING, IDM_SHOW_ALL, L"显示全部(&U)");
    AppendMenuW(menu, MF_STRING, IDM_CLOSE_ALL, L"关闭全部(&C)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"退出(&X)");
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
}

void BeginCapture(HWND hwnd)
{
    if (g_capturing)
        return;
    g_capturing = true;

    CaptureResult result{};
    if (RunCaptureSession(hwnd, result) && result.bitmap)
    {
        CreateFloatingShot(
            result.bitmap,
            result.screenBounds.left,
            result.screenBounds.top,
            RectWidth(result.screenBounds),
            RectHeight(result.screenBounds));
    }

    g_capturing = false;
}

void ExitApp(HWND hwnd)
{
    CloseAllShots();
    Shell_NotifyIconW(NIM_DELETE, &g_tray);
    DestroyWindow(hwnd);
}

LRESULT CALLBACK TrayProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_TRAYICON:
        if (lParam == WM_LBUTTONUP)
            BeginCapture(hwnd);
        else if (lParam == WM_RBUTTONUP)
            ShowTrayMenu(hwnd);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDM_CAPTURE: BeginCapture(hwnd); break;
        case IDM_HIDE_ALL: HideAllShots(true); break;
        case IDM_SHOW_ALL: HideAllShots(false); break;
        case IDM_CLOSE_ALL: CloseAllShots(); break;
        case IDM_EXIT: ExitApp(hwnd); break;
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    Gdiplus::GdiplusStartupInput gdiplusInput;
    Gdiplus::GdiplusStartup(&g_gdiplusToken, &gdiplusInput, nullptr);

    RegisterCaptureClass(instance);
    RegisterFloatingClass(instance);

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = TrayProc;
    wc.hInstance = instance;
    wc.lpszClassName = L"ScreenCapPlusTray";
    RegisterClassExW(&wc);

    g_trayWnd = CreateWindowExW(
        0, L"ScreenCapPlusTray", L"ScreenCapPlus",
        WS_OVERLAPPED, 0, 0, 0, 0,
        nullptr, nullptr, instance, nullptr);

    g_tray = {};
    g_tray.cbSize = sizeof(g_tray);
    g_tray.hWnd = g_trayWnd;
    g_tray.uID = 1;
    g_tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_tray.uCallbackMessage = WM_TRAYICON;
    g_tray.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    if (!g_tray.hIcon)
        g_tray.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(g_tray.szTip, L"ScreenCapPlus — 点击开始截图");
    Shell_NotifyIconW(NIM_ADD, &g_tray);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Gdiplus::GdiplusShutdown(g_gdiplusToken);
    return static_cast<int>(msg.wParam);
}
