#include "capture.h"

namespace
{
constexpr wchar_t kOverlayClass[] = L"ScreenCapPlusOverlay";

struct MonitorSurface
{
    HMONITOR monitor = nullptr;
    RECT bounds{};
    HBITMAP snapshot = nullptr;
    HWND hwnd = nullptr;
};

struct CaptureState
{
    std::vector<MonitorSurface> monitors;
    bool selecting = false;
    bool finished = false;
    bool success = false;
    POINT startScreen{};
    POINT currentScreen{};
    CaptureResult result{};
};

CaptureState* g_capture = nullptr;

void InvalidateAll()
{
    if (!g_capture)
        return;
    for (auto& m : g_capture->monitors)
    {
        if (m.hwnd)
            InvalidateRect(m.hwnd, nullptr, FALSE);
    }
}

void FinishCapture(bool ok)
{
    if (!g_capture || g_capture->finished)
        return;
    g_capture->finished = true;
    g_capture->success = ok;
    g_capture->selecting = false;

    for (auto& m : g_capture->monitors)
    {
        if (m.hwnd)
            DestroyWindow(m.hwnd);
        m.hwnd = nullptr;
    }
}

HBITMAP BuildCroppedResult(const RECT& screenRect)
{
    const int w = RectWidth(screenRect);
    const int h = RectHeight(screenRect);
    HDC screen = GetDC(nullptr);
    HDC dstDc = CreateCompatibleDC(screen);
    HBITMAP result = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ oldDst = SelectObject(dstDc, result);
    HBRUSH black = CreateSolidBrush(RGB(0, 0, 0));
    RECT fill{ 0, 0, w, h };
    FillRect(dstDc, &fill, black);
    DeleteObject(black);

    for (auto& m : g_capture->monitors)
    {
        RECT inter = IntersectRects(m.bounds, screenRect);
        if (RectEmpty(inter))
            continue;

        HDC srcDc = CreateCompatibleDC(screen);
        HGDIOBJ oldSrc = SelectObject(srcDc, m.snapshot);
        BitBlt(dstDc,
               inter.left - screenRect.left,
               inter.top - screenRect.top,
               RectWidth(inter),
               RectHeight(inter),
               srcDc,
               inter.left - m.bounds.left,
               inter.top - m.bounds.top,
               SRCCOPY);
        SelectObject(srcDc, oldSrc);
        DeleteDC(srcDc);
    }

    SelectObject(dstDc, oldDst);
    DeleteDC(dstDc);
    ReleaseDC(nullptr, screen);
    return result;
}

void DrawDimExcept(HDC hdc, const RECT& client, const RECT& localKeep)
{
    HDC dimDc = CreateCompatibleDC(hdc);
    HBITMAP dimBmp = CreateCompatibleBitmap(hdc, client.right, client.bottom);
    HGDIOBJ old = SelectObject(dimDc, dimBmp);
    HBRUSH brush = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(dimDc, &client, brush);
    DeleteObject(brush);

    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 110;
    bf.AlphaFormat = 0;

    if (!RectEmpty(localKeep))
    {
        ExcludeClipRect(hdc, localKeep.left, localKeep.top, localKeep.right, localKeep.bottom);
        AlphaBlend(hdc, 0, 0, client.right, client.bottom, dimDc, 0, 0, client.right, client.bottom, bf);
        SelectClipRgn(hdc, nullptr);
    }
    else
    {
        AlphaBlend(hdc, 0, 0, client.right, client.bottom, dimDc, 0, 0, client.right, client.bottom, bf);
    }

    SelectObject(dimDc, old);
    DeleteObject(dimBmp);
    DeleteDC(dimDc);
}

MonitorSurface* SurfaceFromHwnd(HWND hwnd)
{
    if (!g_capture)
        return nullptr;
    for (auto& m : g_capture->monitors)
    {
        if (m.hwnd == hwnd)
            return &m;
    }
    return nullptr;
}

LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_CROSS));
        return TRUE;
    case WM_LBUTTONDOWN:
    {
        if (!g_capture || g_capture->finished)
            return 0;
        POINT pt{ LOWORD(lParam), HIWORD(lParam) };
        ClientToScreen(hwnd, &pt);
        g_capture->startScreen = pt;
        g_capture->currentScreen = pt;
        g_capture->selecting = true;
        SetCapture(hwnd);
        InvalidateAll();
        return 0;
    }
    case WM_MOUSEMOVE:
    {
        if (!g_capture || !g_capture->selecting)
            return 0;
        POINT pt{};
        GetCursorPos(&pt);
        g_capture->currentScreen = pt;
        InvalidateAll();
        return 0;
    }
    case WM_LBUTTONUP:
    {
        if (!g_capture || !g_capture->selecting)
            return 0;
        ReleaseCapture();
        POINT pt{};
        GetCursorPos(&pt);
        g_capture->currentScreen = pt;
        g_capture->selecting = false;

        RECT sel = NormalizeRect(g_capture->startScreen, g_capture->currentScreen);
        if (RectWidth(sel) < 2 || RectHeight(sel) < 2)
        {
            FinishCapture(false);
            return 0;
        }

        g_capture->result.bitmap = BuildCroppedResult(sel);
        g_capture->result.screenBounds = sel;
        FinishCapture(g_capture->result.bitmap != nullptr);
        return 0;
    }
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
        if (g_capture && g_capture->selecting)
        {
            ReleaseCapture();
            g_capture->selecting = false;
        }
        FinishCapture(false);
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE)
        {
            if (g_capture && g_capture->selecting)
            {
                ReleaseCapture();
                g_capture->selecting = false;
            }
            FinishCapture(false);
        }
        return 0;
    case WM_PAINT:
    {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        auto* surface = SurfaceFromHwnd(hwnd);
        if (surface && surface->snapshot)
        {
            const int w = RectWidth(surface->bounds);
            const int h = RectHeight(surface->bounds);
            HDC mem = CreateCompatibleDC(hdc);
            HGDIOBJ old = SelectObject(mem, surface->snapshot);
            BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteDC(mem);

            RECT client{ 0, 0, w, h };
            RECT localKeep{};
            bool drawSel = false;
            if (g_capture && (g_capture->selecting ||
                              (g_capture->startScreen.x != g_capture->currentScreen.x ||
                               g_capture->startScreen.y != g_capture->currentScreen.y)))
            {
                RECT sel = NormalizeRect(g_capture->startScreen, g_capture->currentScreen);
                RECT inter = IntersectRects(sel, surface->bounds);
                if (!RectEmpty(inter))
                {
                    localKeep.left = inter.left - surface->bounds.left;
                    localKeep.top = inter.top - surface->bounds.top;
                    localKeep.right = inter.right - surface->bounds.left;
                    localKeep.bottom = inter.bottom - surface->bounds.top;
                    drawSel = true;
                }
            }

            DrawDimExcept(hdc, client, drawSel ? localKeep : RECT{});

            if (drawSel)
            {
                HPEN pen = CreatePen(PS_SOLID, 2, RGB(0, 174, 255));
                HGDIOBJ oldPen = SelectObject(hdc, pen);
                HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
                Rectangle(hdc, localKeep.left, localKeep.top, localKeep.right, localKeep.bottom);
                SelectObject(hdc, oldBrush);
                SelectObject(hdc, oldPen);
                DeleteObject(pen);

                RECT sel = NormalizeRect(g_capture->startScreen, g_capture->currentScreen);
                wchar_t tip[64];
                swprintf_s(tip, L"%d × %d", RectWidth(sel), RectHeight(sel));
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, RGB(255, 255, 255));
                RECT tipBg{
                    localKeep.left,
                    (std::max)(0L, localKeep.top - 22L),
                    localKeep.left + 90,
                    (std::max)(0L, localKeep.top - 2L)
                };
                HBRUSH tipBrush = CreateSolidBrush(RGB(0, 0, 0));
                FillRect(hdc, &tipBg, tipBrush);
                DeleteObject(tipBrush);
                TextOutW(hdc, tipBg.left + 4, tipBg.top + 2, tip, static_cast<int>(wcslen(tip)));
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

BOOL CALLBACK MonitorEnumProc(HMONITOR monitor, HDC, LPRECT, LPARAM lParam)
{
    auto* state = reinterpret_cast<CaptureState*>(lParam);
    MONITORINFO mi{ sizeof(mi) };
    if (!GetMonitorInfoW(monitor, &mi))
        return TRUE;

    MonitorSurface surface{};
    surface.monitor = monitor;
    surface.bounds = mi.rcMonitor;
    surface.snapshot = CaptureMonitorBitmap(surface.bounds);
    if (surface.snapshot)
        state->monitors.push_back(surface);
    return TRUE;
}
} // namespace

void RegisterCaptureClass(HINSTANCE instance)
{
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = OverlayProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    wc.lpszClassName = kOverlayClass;
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassExW(&wc);
}

bool RunCaptureSession(HWND owner, CaptureResult& out)
{
    CaptureState state{};
    g_capture = &state;

    EnumDisplayMonitors(nullptr, nullptr, MonitorEnumProc, reinterpret_cast<LPARAM>(&state));
    if (state.monitors.empty())
    {
        g_capture = nullptr;
        return false;
    }

    HINSTANCE instance = GetModuleHandleW(nullptr);
    for (auto& m : state.monitors)
    {
        m.hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
            kOverlayClass,
            L"ScreenCapPlus Capture",
            WS_POPUP,
            m.bounds.left, m.bounds.top,
            RectWidth(m.bounds), RectHeight(m.bounds),
            owner, nullptr, instance, nullptr);
        ShowWindow(m.hwnd, SW_SHOW);
        UpdateWindow(m.hwnd);
    }

    // Focus the overlay under the cursor.
    POINT cursor{};
    GetCursorPos(&cursor);
    for (auto& m : state.monitors)
    {
        if (PtInRect(&m.bounds, cursor))
        {
            SetForegroundWindow(m.hwnd);
            SetFocus(m.hwnd);
            break;
        }
    }

    MSG msg{};
    while (!state.finished && GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE)
        {
            FinishCapture(false);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    bool ok = state.success && state.result.bitmap;
    if (ok)
        out = state.result;
    else if (state.result.bitmap)
        DeleteObject(state.result.bitmap);

    for (auto& m : state.monitors)
    {
        if (m.snapshot)
            DeleteObject(m.snapshot);
    }

    g_capture = nullptr;
    return ok;
}
