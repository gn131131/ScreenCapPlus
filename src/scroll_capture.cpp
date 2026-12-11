#include "scroll_capture.h"
#include "capture.h"
#include <windowsx.h>

namespace
{
constexpr wchar_t kPickerClass[] = L"ScreenCapPlusScrollPicker";
constexpr int kMaxResultHeight = 32000;
constexpr int kMaxPages = 100;
constexpr int kScrollSettleMs = 280;
constexpr int kUnchangedLimit = 3;
constexpr int kDragThreshold = 6;

struct PickerState
{
    std::vector<HWND> overlays; // one per monitor, or one virtual
    HWND targetWnd = nullptr;
    RECT autoRect{};
    POINT startScreen{};
    POINT currentScreen{};
    bool dragging = false;
    bool manual = false;
    bool finished = false;
    bool success = false;
};

PickerState* g_picker = nullptr;

RECT ScreenRectOfWindow(HWND hwnd)
{
    RECT r{};
    if (IsWindow(hwnd))
        GetWindowRect(hwnd, &r);
    return r;
}

bool SameRect(const RECT& a, const RECT& b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

RECT SelectionRect()
{
    if (!g_picker)
        return {};
    if (g_picker->manual || g_picker->dragging)
        return NormalizeRect(g_picker->startScreen, g_picker->currentScreen);
    return g_picker->autoRect;
}

HWND HitTestWindow(POINT pt)
{
    // Temporarily make overlays ignore hit-testing without hide/show.
    std::vector<LONG_PTR> oldEx;
    oldEx.reserve(g_picker->overlays.size());
    for (HWND overlay : g_picker->overlays)
    {
        LONG_PTR ex = GetWindowLongPtrW(overlay, GWL_EXSTYLE);
        oldEx.push_back(ex);
        SetWindowLongPtrW(overlay, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT);
    }

    HWND hit = WindowFromPoint(pt);

    for (size_t i = 0; i < g_picker->overlays.size(); ++i)
        SetWindowLongPtrW(g_picker->overlays[i], GWL_EXSTYLE, oldEx[i]);

    if (!hit)
        return nullptr;

    wchar_t cls[64]{};
    if (GetClassNameW(hit, cls, 64) && wcscmp(cls, kPickerClass) == 0)
        return nullptr;

    HWND root = GetAncestor(hit, GA_ROOT);
    POINT client = pt;
    if (root)
    {
        ScreenToClient(root, &client);
        HWND deep = RealChildWindowFromPoint(root, client);
        if (deep)
            hit = deep;
    }

    HWND cur = hit;
    HWND best = hit;
    for (int i = 0; i < 10 && cur; ++i)
    {
        RECT r = ScreenRectOfWindow(cur);
        const int w = RectWidth(r);
        const int h = RectHeight(r);
        if (w >= 100 && h >= 100)
            best = cur;

        const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(cur, GWL_STYLE));
        if (style & (WS_VSCROLL | WS_HSCROLL))
        {
            best = cur;
            break;
        }

        HWND parent = GetParent(cur);
        if (!parent)
            break;
        cur = parent;
    }

    // Skip taskbar.
    HWND top = GetAncestor(best, GA_ROOT);
    if (top)
    {
        GetClassNameW(top, cls, 64);
        if (wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0)
            return nullptr;
    }
    return best;
}

void InvalidatePicker()
{
    if (!g_picker)
        return;
    for (HWND hwnd : g_picker->overlays)
    {
        if (hwnd)
            InvalidateRect(hwnd, nullptr, FALSE);
    }
}

void FinishPicker(bool ok)
{
    if (!g_picker || g_picker->finished)
        return;
    g_picker->finished = true;
    g_picker->success = ok;
    for (HWND hwnd : g_picker->overlays)
    {
        if (hwnd)
            DestroyWindow(hwnd);
    }
    g_picker->overlays.clear();
}

struct DibBits
{
    int width = 0;
    int height = 0;
    int stride = 0;
    std::vector<BYTE> bytes;
};

bool GetDib(HBITMAP bmp, DibBits& out)
{
    BITMAP bm{};
    if (!GetObjectW(bmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0)
        return false;

    out.width = bm.bmWidth;
    out.height = bm.bmHeight;
    out.stride = ((bm.bmWidth * 3 + 3) / 4) * 4;
    out.bytes.assign(static_cast<size_t>(out.stride) * out.height, 0);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = out.width;
    bmi.bmiHeader.biHeight = -out.height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 24;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC hdc = GetDC(nullptr);
    const int got = GetDIBits(hdc, bmp, 0, out.height, out.bytes.data(), &bmi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);
    return got == out.height;
}

double FrameDifference(const DibBits& a, const DibBits& b)
{
    if (a.width != b.width || a.height != b.height || a.height <= 0)
        return 1e9;

    double score = 0;
    int samples = 0;
    for (int y = 0; y < a.height; y += 3)
    {
        const BYTE* pa = a.bytes.data() + static_cast<size_t>(y) * a.stride;
        const BYTE* pb = b.bytes.data() + static_cast<size_t>(y) * b.stride;
        for (int x = 0; x < a.width; x += 3)
        {
            const int i = x * 3;
            const int dr = int(pa[i]) - int(pb[i]);
            const int dg = int(pa[i + 1]) - int(pb[i + 1]);
            const int db = int(pa[i + 2]) - int(pb[i + 2]);
            score += dr * dr + dg * dg + db * db;
            ++samples;
        }
    }
    return samples ? score / samples : 1e9;
}

int FindAppendSkip(const DibBits& prev, const DibBits& next)
{
    if (prev.width != next.width || prev.height <= 0 || next.height <= 0)
        return next.height;

    const int w = prev.width;
    const int h = prev.height;
    const int band = (std::clamp)(h / 4, 24, 200);
    const int prevStart = h - band;

    int bestDelta = -1;
    double bestScore = 1e100;

    for (int delta = 0; delta <= h - band; ++delta)
    {
        double score = 0;
        int samples = 0;
        for (int y = 0; y < band; y += 2)
        {
            const BYTE* a = prev.bytes.data() + static_cast<size_t>(prevStart + y) * prev.stride;
            const BYTE* b = next.bytes.data() + static_cast<size_t>(delta + y) * next.stride;
            for (int x = 0; x < w; x += 3)
            {
                const int i = x * 3;
                const int dr = int(a[i]) - int(b[i]);
                const int dg = int(a[i + 1]) - int(b[i + 1]);
                const int db = int(a[i + 2]) - int(b[i + 2]);
                score += dr * dr + dg * dg + db * db;
                ++samples;
            }
        }
        if (samples)
            score /= samples;
        if (score < bestScore)
        {
            bestScore = score;
            bestDelta = delta;
        }
    }

    if (bestDelta < 0 || bestScore > 3500.0)
        return -1;
    return bestDelta + band;
}

HBITMAP AppendBitmap(HBITMAP base, HBITMAP next, int skipTop)
{
    BITMAP ab{}, bb{};
    if (!GetObjectW(base, sizeof(ab), &ab) || !GetObjectW(next, sizeof(bb), &bb))
        return nullptr;
    if (ab.bmWidth != bb.bmWidth)
        return nullptr;

    skipTop = (std::max)(0, (std::min)(skipTop, static_cast<int>(bb.bmHeight)));
    const int addH = static_cast<int>(bb.bmHeight) - skipTop;
    if (addH <= 0)
        return nullptr;

    const int outH = static_cast<int>(ab.bmHeight) + addH;
    if (outH > kMaxResultHeight)
        return nullptr;

    HDC screen = GetDC(nullptr);
    HDC dstDc = CreateCompatibleDC(screen);
    HBITMAP out = CreateCompatibleBitmap(screen, ab.bmWidth, outH);
    HGDIOBJ oldDst = SelectObject(dstDc, out);

    HDC srcDc = CreateCompatibleDC(screen);
    HGDIOBJ oldSrc = SelectObject(srcDc, base);
    BitBlt(dstDc, 0, 0, ab.bmWidth, ab.bmHeight, srcDc, 0, 0, SRCCOPY);
    SelectObject(srcDc, next);
    BitBlt(dstDc, 0, ab.bmHeight, ab.bmWidth, addH, srcDc, 0, skipTop, SRCCOPY);

    SelectObject(srcDc, oldSrc);
    SelectObject(dstDc, oldDst);
    DeleteDC(srcDc);
    DeleteDC(dstDc);
    ReleaseDC(nullptr, screen);
    return out;
}

void ScrollTarget(HWND hwnd, const RECT& rect)
{
    const int cx = (rect.left + rect.right) / 2;
    const int cy = (rect.top + rect.bottom) / 2;

    if (IsWindow(hwnd))
    {
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
    }
    SetCursorPos(cx, cy);
    Sleep(40);

    INPUT inputs[1]{};
    inputs[0].type = INPUT_MOUSE;
    inputs[0].mi.dwFlags = MOUSEEVENTF_WHEEL;
    inputs[0].mi.mouseData = static_cast<DWORD>(-WHEEL_DELTA * 4);
    SendInput(1, inputs, sizeof(INPUT));

    if (IsWindow(hwnd))
    {
        PostMessageW(hwnd, WM_MOUSEWHEEL,
                     MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA * 4)),
                     MAKELPARAM(static_cast<WORD>(cx), static_cast<WORD>(cy)));
        PostMessageW(hwnd, WM_VSCROLL, MAKEWPARAM(SB_PAGEDOWN, 0), 0);
        PostMessageW(hwnd, WM_VSCROLL, MAKEWPARAM(SB_LINEDOWN, 0), 0);
    }
}

HBITMAP RunScrollEngine(HWND target, RECT rect)
{
    if (RectWidth(rect) < 40 || RectHeight(rect) < 40)
        return nullptr;

    InflateRect(&rect, -1, -1);
    if (RectWidth(rect) < 40 || RectHeight(rect) < 40)
        return nullptr;

    if (!IsWindow(target))
    {
        POINT c{ (rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2 };
        target = WindowFromPoint(c);
    }

    HBITMAP result = CaptureMonitorBitmap(rect);
    if (!result)
        return nullptr;

    HBITMAP prevFrame = static_cast<HBITMAP>(CopyImage(result, IMAGE_BITMAP, 0, 0, 0));
    int unchanged = 0;

    for (int page = 0; page < kMaxPages; ++page)
    {
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8000)
            break;

        ScrollTarget(target, rect);
        Sleep(kScrollSettleMs);

        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(60);

        HBITMAP frame = CaptureMonitorBitmap(rect);
        if (!frame)
            break;

        DibBits prevBits{}, nextBits{};
        if (!GetDib(prevFrame, prevBits) || !GetDib(frame, nextBits))
        {
            DeleteObject(frame);
            break;
        }

        const double diff = FrameDifference(prevBits, nextBits);
        if (diff < 25.0)
        {
            ++unchanged;
            DeleteObject(frame);
            if (unchanged >= kUnchangedLimit)
                break;
            continue;
        }

        int skip = FindAppendSkip(prevBits, nextBits);
        if (skip < 0)
            skip = nextBits.height / 2;

        const int added = nextBits.height - skip;
        if (added <= 2)
        {
            ++unchanged;
            DeleteObject(frame);
            if (unchanged >= kUnchangedLimit)
                break;
            continue;
        }

        unchanged = 0;
        HBITMAP stitched = AppendBitmap(result, frame, skip);
        DeleteObject(frame);
        if (!stitched)
            break;

        DeleteObject(result);
        result = stitched;

        DeleteObject(prevFrame);
        prevFrame = CaptureMonitorBitmap(rect);
        if (!prevFrame)
            break;

        BITMAP bm{};
        if (GetObjectW(result, sizeof(bm), &bm) && bm.bmHeight >= kMaxResultHeight)
            break;
    }

    if (prevFrame)
        DeleteObject(prevFrame);
    return result;
}

void DrawTip(HDC hdc, int x, int y, const wchar_t* text)
{
    SIZE sz{};
    GetTextExtentPoint32W(hdc, text, static_cast<int>(wcslen(text)), &sz);
    RECT bg{ x, y, x + sz.cx + 10, y + sz.cy + 6 };
    HBRUSH brush = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(hdc, &bg, brush);
    DeleteObject(brush);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    TextOutW(hdc, x + 5, y + 3, text, static_cast<int>(wcslen(text)));
}

LRESULT CALLBACK PickerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_TIMER:
        if (wParam == 1 && g_picker && !g_picker->finished && !g_picker->dragging)
        {
            POINT pt{};
            GetCursorPos(&pt);
            HWND target = HitTestWindow(pt);
            RECT rect = ScreenRectOfWindow(target);
            if (target != g_picker->targetWnd || !SameRect(rect, g_picker->autoRect))
            {
                g_picker->targetWnd = target;
                g_picker->autoRect = rect;
                InvalidatePicker();
            }
        }
        return 0;

    case WM_LBUTTONDOWN:
    {
        if (!g_picker || g_picker->finished)
            return 0;
        POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ClientToScreen(hwnd, &pt);
        g_picker->startScreen = pt;
        g_picker->currentScreen = pt;
        g_picker->dragging = true;
        g_picker->manual = false;
        SetCapture(hwnd);
        InvalidatePicker();
        return 0;
    }

    case WM_MOUSEMOVE:
        if (g_picker && g_picker->dragging)
        {
            POINT pt{};
            GetCursorPos(&pt);
            g_picker->currentScreen = pt;
            const int dx = std::abs(pt.x - g_picker->startScreen.x);
            const int dy = std::abs(pt.y - g_picker->startScreen.y);
            if (dx >= kDragThreshold || dy >= kDragThreshold)
                g_picker->manual = true;
            InvalidatePicker();
        }
        return 0;

    case WM_LBUTTONUP:
    {
        if (!g_picker || !g_picker->dragging)
            return 0;
        ReleaseCapture();
        g_picker->dragging = false;

        POINT pt{};
        GetCursorPos(&pt);
        g_picker->currentScreen = pt;

        if (g_picker->manual)
        {
            RECT sel = NormalizeRect(g_picker->startScreen, g_picker->currentScreen);
            if (RectWidth(sel) < 40 || RectHeight(sel) < 40)
            {
                g_picker->manual = false;
                InvalidatePicker();
                return 0;
            }
            g_picker->autoRect = sel;
            POINT center{ (sel.left + sel.right) / 2, (sel.top + sel.bottom) / 2 };
            g_picker->targetWnd = HitTestWindow(center);
            FinishPicker(true);
        }
        else
        {
            // Click without drag: use auto-highlighted window.
            if (g_picker->targetWnd && !RectEmpty(g_picker->autoRect))
                FinishPicker(true);
        }
        return 0;
    }

    case WM_RBUTTONUP:
    case WM_KEYDOWN:
        if (msg == WM_KEYDOWN && wParam != VK_ESCAPE)
            return 0;
        FinishPicker(false);
        return 0;

    case WM_PAINT:
    {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT client{};
        GetClientRect(hwnd, &client);

        // Dim background.
        HDC dimDc = CreateCompatibleDC(hdc);
        HBITMAP dimBmp = CreateCompatibleBitmap(hdc, client.right, client.bottom);
        HGDIOBJ old = SelectObject(dimDc, dimBmp);
        HBRUSH brush = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(dimDc, &client, brush);
        DeleteObject(brush);

        RECT sel = SelectionRect();
        POINT origin{ 0, 0 };
        ClientToScreen(hwnd, &origin);
        RECT local{};
        bool hasSel = !RectEmpty(sel);
        if (hasSel)
        {
            local = {
                sel.left - origin.x,
                sel.top - origin.y,
                sel.right - origin.x,
                sel.bottom - origin.y
            };
            ExcludeClipRect(dimDc, local.left, local.top, local.right, local.bottom);
        }

        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 100, 0 };
        AlphaBlend(hdc, 0, 0, client.right, client.bottom, dimDc, 0, 0, client.right, client.bottom, bf);
        SelectObject(dimDc, old);
        DeleteObject(dimBmp);
        DeleteDC(dimDc);

        if (hasSel)
        {
            // Show live content in selection.
            HDC screenDc = GetDC(nullptr);
            BitBlt(hdc, local.left, local.top, RectWidth(local), RectHeight(local),
                   screenDc, sel.left, sel.top, SRCCOPY);
            ReleaseDC(nullptr, screenDc);

            const COLORREF color = g_picker->manual ? RGB(80, 220, 120) : RGB(0, 174, 255);
            HPEN pen = CreatePen(PS_SOLID, 3, color);
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Rectangle(hdc, local.left, local.top, local.right, local.bottom);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);

            const wchar_t* tip = g_picker->manual
                ? L"松开完成框选 · Esc 取消"
                : L"单击用当前高亮 · 拖动可自选区域 · Esc 取消";
            DrawTip(hdc, local.left, (std::max)(0L, local.top - 28L), tip);
        }
        else
        {
            DrawTip(hdc, 24, 24, L"移动指针自动高亮窗口 · 也可拖动框选滚动区域 · Esc 取消");
        }

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_CROSS));
        return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
} // namespace

void RegisterScrollCaptureClass(HINSTANCE instance)
{
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = PickerProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    wc.lpszClassName = kPickerClass;
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassExW(&wc);
}

bool RunScrollCaptureSession(HWND owner, CaptureResult& out)
{
    PickerState state{};
    g_picker = &state;

    HINSTANCE instance = GetModuleHandleW(nullptr);

    struct EnumData { PickerState* state; HINSTANCE instance; HWND owner; };
    EnumData data{ &state, instance, owner };
    EnumDisplayMonitors(nullptr, nullptr,
        [](HMONITOR, HDC, LPRECT lprc, LPARAM lp) -> BOOL {
            auto* d = reinterpret_cast<EnumData*>(lp);
            HWND hwnd = CreateWindowExW(
                WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
                kPickerClass,
                L"ScreenCapPlus Scroll Picker",
                WS_POPUP,
                lprc->left, lprc->top,
                lprc->right - lprc->left, lprc->bottom - lprc->top,
                d->owner, nullptr, d->instance, nullptr);
            SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
            d->state->overlays.push_back(hwnd);
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&data));

    if (state.overlays.empty())
    {
        g_picker = nullptr;
        return false;
    }

    // Focus first overlay for mouse/keyboard without aggressive foreground fights.
    SetCapture(nullptr);
    SetTimer(state.overlays[0], 1, 50, nullptr);
    SetFocus(state.overlays[0]);

    MSG msg{};
    while (!state.finished && GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE)
        {
            FinishPicker(false);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    const bool okPick = state.success && !RectEmpty(state.autoRect);
    HWND target = state.targetWnd;
    RECT rect = state.autoRect;
    g_picker = nullptr;

    if (!okPick)
        return false;

    if (!IsWindow(target))
    {
        POINT c{ (rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2 };
        target = WindowFromPoint(c);
    }

    Sleep(120);
    HBITMAP bmp = RunScrollEngine(target, rect);
    if (!bmp)
        return false;

    out.bitmap = bmp;
    out.screenBounds = rect;
    BITMAP bm{};
    if (GetObjectW(bmp, sizeof(bm), &bm))
    {
        out.screenBounds.right = out.screenBounds.left + bm.bmWidth;
        out.screenBounds.bottom = out.screenBounds.top + bm.bmHeight;
    }
    return true;
}
