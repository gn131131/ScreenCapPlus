#include "capture.h"
#include "floating.h"
#include "scroll_capture.h"

namespace
{
constexpr wchar_t kMutexName[] = L"Local\\ScreenCapPlus.SingleInstance.Pumpking";

NOTIFYICONDATAW g_tray{};
HWND g_trayWnd = nullptr;
bool g_capturing = false;
ULONG_PTR g_gdiplusToken = 0;
HANDLE g_mutex = nullptr;
HICON g_iconLarge = nullptr;
HICON g_iconSmall = nullptr;

void ShowTrayMenu(HWND hwnd)
{
    POINT pt{};
    GetCursorPos(&pt);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IDM_CAPTURE, L"开始截图(&S)");
    AppendMenuW(menu, MF_STRING, IDM_SCROLL_CAPTURE, L"滚动截屏(&R)");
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

void ShowCaptureResult(const CaptureResult& result)
{
    if (!result.bitmap)
        return;
    CreateFloatingShot(
        result.bitmap,
        result.screenBounds.left,
        result.screenBounds.top,
        RectWidth(result.screenBounds),
        RectHeight(result.screenBounds));
}

void BeginCapture(HWND hwnd)
{
    if (g_capturing)
        return;
    g_capturing = true;

    CaptureResult result{};
    if (RunCaptureSession(hwnd, result))
        ShowCaptureResult(result);

    g_capturing = false;
}

void BeginScrollCapture(HWND hwnd)
{
    if (g_capturing)
        return;
    g_capturing = true;

    CaptureResult result{};
    if (RunScrollCaptureSession(hwnd, result))
        ShowCaptureResult(result);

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
        if (lParam == WM_LBUTTONDBLCLK)
        {
            KillTimer(hwnd, 1);
            BeginScrollCapture(hwnd);
        }
        else if (lParam == WM_LBUTTONUP)
        {
            // Delay single-click so double-click can cancel it.
            SetTimer(hwnd, 1, GetDoubleClickTime(), nullptr);
        }
        else if (lParam == WM_RBUTTONUP)
        {
            KillTimer(hwnd, 1);
            ShowTrayMenu(hwnd);
        }
        return 0;
    case WM_TIMER:
        if (wParam == 1)
        {
            KillTimer(hwnd, 1);
            BeginCapture(hwnd);
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDM_CAPTURE: BeginCapture(hwnd); break;
        case IDM_SCROLL_CAPTURE: BeginScrollCapture(hwnd); break;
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

BOOL CALLBACK FocusExistingEnum(HWND hwnd, LPARAM)
{
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, 64) && wcscmp(cls, L"ScreenCapPlusTray") == 0)
    {
        // Wake the existing instance: flash tray by posting capture start is too aggressive;
        // just bring any owned top-level attention via tray balloon-less foreground attempt.
        SetForegroundWindow(hwnd);
        return FALSE;
    }
    return TRUE;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    g_mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (g_mutex == nullptr)
        return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        EnumWindows(FocusExistingEnum, 0);
        CloseHandle(g_mutex);
        return 0;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    Gdiplus::GdiplusStartupInput gdiplusInput;
    Gdiplus::GdiplusStartup(&g_gdiplusToken, &gdiplusInput, nullptr);

    RegisterCaptureClass(instance);
    RegisterScrollCaptureClass(instance);
    RegisterFloatingClass(instance);

    const int cx = GetSystemMetrics(SM_CXICON);
    const int cy = GetSystemMetrics(SM_CYICON);
    const int cxSm = GetSystemMetrics(SM_CXSMICON);
    const int cySm = GetSystemMetrics(SM_CYSMICON);
    g_iconLarge = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, cx, cy, LR_DEFAULTCOLOR));
    g_iconSmall = static_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, cxSm, cySm, LR_DEFAULTCOLOR));
    if (!g_iconLarge)
        g_iconLarge = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    if (!g_iconSmall)
        g_iconSmall = g_iconLarge;

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = TrayProc;
    wc.hInstance = instance;
    wc.hIcon = g_iconLarge;
    wc.hIconSm = g_iconSmall;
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
    g_tray.hIcon = g_iconSmall ? g_iconSmall : g_iconLarge;
    wcscpy_s(g_tray.szTip, L"ScreenCapPlus — 单击截图，双击滚动截屏");
    Shell_NotifyIconW(NIM_ADD, &g_tray);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Shell_NotifyIconW(NIM_DELETE, &g_tray);
    if (g_iconSmall && g_iconSmall != g_iconLarge)
        DestroyIcon(g_iconSmall);
    if (g_iconLarge)
        DestroyIcon(g_iconLarge);
    Gdiplus::GdiplusShutdown(g_gdiplusToken);
    if (g_mutex)
    {
        ReleaseMutex(g_mutex);
        CloseHandle(g_mutex);
    }
    return static_cast<int>(msg.wParam);
}
