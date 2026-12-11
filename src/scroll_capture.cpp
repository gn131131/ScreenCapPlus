#include "scroll_capture.h"
#include "capture.h"
#include <windowsx.h>

namespace
{
constexpr wchar_t kPickerClass[] = L"ScreenCapPlusScrollPicker";
constexpr wchar_t kStatusClass[] = L"ScreenCapPlusScrollStatus";
constexpr int kMaxResultHeight = 32000;
constexpr int kMaxPages = 160;
constexpr int kScrollSettleMs = 160;
constexpr int kStablePollMs = 70;
constexpr int kStableWaitMaxMs = 700;
constexpr int kUnchangedLimit = 4;
constexpr int kMatchFailRetry = 2;
constexpr int kDragThreshold = 6;
constexpr int kWheelSteps = 3; // moderate step; stitch uses full-tail skip

void PumpSleep(int ms);

struct OverlaySurface
{
    HWND hwnd = nullptr;
    RECT bounds{};
    HBITMAP snapshot = nullptr;
};

struct PickerState
{
    std::vector<OverlaySurface> overlays;
    HWND targetWnd = nullptr;
    RECT autoRect{};
    RECT lastPaintSel{};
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
    for (auto& overlay : g_picker->overlays)
    {
        LONG_PTR ex = GetWindowLongPtrW(overlay.hwnd, GWL_EXSTYLE);
        oldEx.push_back(ex);
        SetWindowLongPtrW(overlay.hwnd, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT);
    }

    HWND hit = WindowFromPoint(pt);

    for (size_t i = 0; i < g_picker->overlays.size(); ++i)
        SetWindowLongPtrW(g_picker->overlays[i].hwnd, GWL_EXSTYLE, oldEx[i]);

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

    // Invalidate old + new selection (plus tip padding) so borders never leave trails.
    RECT dirty = SelectionRect();
    if (!RectEmpty(g_picker->lastPaintSel))
    {
        if (RectEmpty(dirty))
            dirty = g_picker->lastPaintSel;
        else
            UnionRect(&dirty, &dirty, &g_picker->lastPaintSel);
    }
    InflateRect(&dirty, 8, 36);

    for (auto& overlay : g_picker->overlays)
    {
        if (!overlay.hwnd)
            continue;
        if (RectEmpty(dirty))
        {
            InvalidateRect(overlay.hwnd, nullptr, FALSE);
            continue;
        }
        RECT local = dirty;
        OffsetRect(&local, -overlay.bounds.left, -overlay.bounds.top);
        InvalidateRect(overlay.hwnd, &local, FALSE);
        // Also refresh full window occasionally via update region expansion.
        InvalidateRect(overlay.hwnd, nullptr, FALSE);
    }
}

void FinishPicker(bool ok)
{
    if (!g_picker || g_picker->finished)
        return;
    g_picker->finished = true;
    g_picker->success = ok;
    for (auto& overlay : g_picker->overlays)
    {
        if (overlay.hwnd)
            DestroyWindow(overlay.hwnd);
        if (overlay.snapshot)
            DeleteObject(overlay.snapshot);
        overlay.hwnd = nullptr;
        overlay.snapshot = nullptr;
    }
    g_picker->overlays.clear();
}

OverlaySurface* SurfaceFromHwnd(HWND hwnd)
{
    if (!g_picker)
        return nullptr;
    for (auto& overlay : g_picker->overlays)
    {
        if (overlay.hwnd == hwnd)
            return &overlay;
    }
    return nullptr;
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

double RowDifference(const DibBits& a, const DibBits& b, int y)
{
    if (a.width != b.width || y < 0 || y >= a.height || y >= b.height)
        return 1e9;

    const BYTE* pa = a.bytes.data() + static_cast<size_t>(y) * a.stride;
    const BYTE* pb = b.bytes.data() + static_cast<size_t>(y) * b.stride;
    double score = 0;
    int samples = 0;
    for (int x = 0; x < a.width; x += 2)
    {
        const int i = x * 3;
        const int dr = int(pa[i]) - int(pb[i]);
        const int dg = int(pa[i + 1]) - int(pb[i + 1]);
        const int db = int(pa[i + 2]) - int(pb[i + 2]);
        score += dr * dr + dg * dg + db * db;
        ++samples;
    }
    return samples ? score / samples : 1e9;
}

struct StickyMargins
{
    int top = 0;
    int bottom = 0;
};

// Rows that stay nearly identical at the same Y after a scroll are fixed chrome
// (title bar, sticky header/footer). Exclude them from repeated appends.
StickyMargins DetectStickyMargins(const DibBits& prev, const DibBits& next)
{
    if (prev.width != next.width || prev.height != next.height || prev.height < 48)
        return {};

    const int h = prev.height;
    constexpr double kStickyRow = 60.0;
    const int maxEdge = h * 42 / 100;

    int top = 0;
    while (top < maxEdge && RowDifference(prev, next, top) < kStickyRow)
        ++top;

    int bottom = 0;
    while (bottom < maxEdge && RowDifference(prev, next, h - 1 - bottom) < kStickyRow)
        ++bottom;

    if (h - top - bottom < 64)
        return {};

    return { top, bottom };
}

// Match inside the scrolling body only; skipTop/skipBottom describe the strip to append.
bool FindAppendRange(const DibBits& prev, const DibBits& next, int& skipTop, int& skipBottom)
{
    skipTop = -1;
    skipBottom = 0;
    if (prev.width != next.width || prev.height <= 0 || next.height <= 0)
        return false;
    if (prev.height != next.height)
        return false;

    const StickyMargins sticky = DetectStickyMargins(prev, next);
    const int w = prev.width;
    const int h = prev.height;
    const int bodyTop = sticky.top;
    const int bodyBottom = h - sticky.bottom; // exclusive
    const int bodyH = bodyBottom - bodyTop;
    if (bodyH < 64)
        return false;

    const int band = (std::clamp)(bodyH / 5, 32, 160);
    const int prevStart = bodyTop + (std::clamp)(bodyH * 65 / 100, 0, bodyH - band);
    const int x0 = w / 10;
    const int x1 = w - w / 10;

    int bestDelta = -1;
    double bestScore = 1e100;

    for (int delta = bodyTop; delta <= bodyBottom - band; ++delta)
    {
        double score = 0;
        int samples = 0;
        for (int y = 0; y < band; y += 2)
        {
            const BYTE* a = prev.bytes.data() + static_cast<size_t>(prevStart + y) * prev.stride;
            const BYTE* b = next.bytes.data() + static_cast<size_t>(delta + y) * next.stride;
            for (int x = x0; x < x1; x += 2)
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

    // Downward scroll moves the band up within the body ⇒ bestDelta < prevStart.
    if (bestDelta < bodyTop || bestDelta >= prevStart || bestScore > 2200.0)
        return false;

    // prev[prevStart .. bodyBottom) ↔ next[bestDelta ..); new body pixels start after that.
    int skip = bestDelta + (bodyBottom - prevStart);
    if (skip < bodyTop)
        skip = bodyTop;
    if (skip >= bodyBottom)
        return false;

    skipTop = skip;
    skipBottom = sticky.bottom;
    return true;
}

HBITMAP AppendBitmap(HBITMAP base, HBITMAP next, int skipTop, int skipBottom)
{
    BITMAP ab{}, bb{};
    if (!GetObjectW(base, sizeof(ab), &ab) || !GetObjectW(next, sizeof(bb), &bb))
        return nullptr;
    if (ab.bmWidth != bb.bmWidth)
        return nullptr;

    skipTop = (std::max)(0, (std::min)(skipTop, static_cast<int>(bb.bmHeight)));
    skipBottom = (std::max)(0, skipBottom);
    if (skipTop + skipBottom >= static_cast<int>(bb.bmHeight))
        return nullptr;

    const int addH = static_cast<int>(bb.bmHeight) - skipTop - skipBottom;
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

struct StatusTip
{
    HWND hwnd = nullptr;
    wchar_t text[160]{};
};

StatusTip* g_status = nullptr;

LRESULT CALLBACK StatusProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(20, 22, 28));
        FillRect(hdc, &rc, bg);
        DeleteObject(bg);
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(0, 174, 255));
        HGDIOBJ oldPen = SelectObject(hdc, pen);
        HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Rectangle(hdc, 0, 0, rc.right, rc.bottom);
        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);
        DeleteObject(pen);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(240, 244, 250));
        if (g_status)
        {
            RECT textRc = rc;
            InflateRect(&textRc, -12, -8);
            DrawTextW(hdc, g_status->text, -1, &textRc,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

HWND CreateStatusTip(const RECT& nearRect)
{
    if (!g_status)
        g_status = new StatusTip();

    const int width = 520;
    const int height = 40;
    int x = nearRect.left + (RectWidth(nearRect) - width) / 2;
    int y = nearRect.top - height - 12;
    if (y < GetSystemMetrics(SM_YVIRTUALSCREEN) + 8)
        y = nearRect.bottom + 12;

    if (!g_status->hwnd)
    {
        g_status->hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
            kStatusClass,
            L"",
            WS_POPUP,
            x, y, width, height,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        SetLayeredWindowAttributes(g_status->hwnd, 0, 235, LWA_ALPHA);
    }
    else
    {
        SetWindowPos(g_status->hwnd, HWND_TOPMOST, x, y, width, height,
                     SWP_NOACTIVATE);
    }
    ShowWindow(g_status->hwnd, SW_SHOWNOACTIVATE);
    return g_status->hwnd;
}

void SetStatusTip(const wchar_t* text)
{
    if (!g_status || !g_status->hwnd)
        return;
    wcsncpy_s(g_status->text, text, _TRUNCATE);
    InvalidateRect(g_status->hwnd, nullptr, FALSE);
    UpdateWindow(g_status->hwnd);
}

void DestroyStatusTip()
{
    if (!g_status)
        return;
    if (g_status->hwnd)
        DestroyWindow(g_status->hwnd);
    delete g_status;
    g_status = nullptr;
}

void ScrollTarget(HWND hwnd, const RECT& rect, bool upward)
{
    const int cx = (rect.left + rect.right) / 2;
    const int cy = (rect.top + rect.bottom) / 2;
    const short wheel = static_cast<short>(upward ? (WHEEL_DELTA * kWheelSteps) : (-WHEEL_DELTA * kWheelSteps));

    // Only one real wheel event. PAGE/LINE/duplicate PostMessage used to jump
    // entire viewports (or fling Chromium pages straight to the bottom).
    if (IsWindow(hwnd))
        SetForegroundWindow(hwnd);
    SetCursorPos(cx, cy);
    Sleep(20);

    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_WHEEL;
    input.mi.mouseData = static_cast<DWORD>(wheel);
    SendInput(1, &input, sizeof(INPUT));
}

void PumpSleep(int ms)
{
    const ULONGLONG start = GetTickCount64();
    while (GetTickCount64() - start < static_cast<ULONGLONG>(ms))
    {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }
}

HBITMAP WaitForStableCapture(const RECT& rect, const wchar_t* waitingTip)
{
    // Short settle after scroll, then poll until two frames look alike.
    PumpSleep(kScrollSettleMs);

    HBITMAP current = CaptureMonitorBitmap(rect);
    if (!current)
        return nullptr;

    const ULONGLONG start = GetTickCount64();
    while (GetTickCount64() - start < static_cast<ULONGLONG>(kStableWaitMaxMs))
    {
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8000)
            break;
        if (waitingTip)
            SetStatusTip(waitingTip);

        PumpSleep(kStablePollMs);
        HBITMAP next = CaptureMonitorBitmap(rect);
        if (!next)
            break;

        DibBits a{}, b{};
        const bool ok = GetDib(current, a) && GetDib(next, b);
        const double diff = ok ? FrameDifference(a, b) : 1e9;
        DeleteObject(current);
        current = next;

        if (diff < 28.0)
            break;
    }
    return current;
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

    // Start from the user's current scroll position (do not jump to top).
    CreateStatusTip(rect);
    SetStatusTip(L"正在滚动截屏… 请勿移动鼠标 · Esc 取消");

    HBITMAP result = CaptureMonitorBitmap(rect);
    if (!result)
    {
        DestroyStatusTip();
        return nullptr;
    }

    HBITMAP prevFrame = static_cast<HBITMAP>(CopyImage(result, IMAGE_BITMAP, 0, 0, 0));
    int unchanged = 0;
    int matchFails = 0;
    bool cancelled = false;

    for (int page = 0; page < kMaxPages; ++page)
    {
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8000)
        {
            cancelled = true;
            break;
        }

        BITMAP bmInfo{};
        int heightPx = 0;
        if (GetObjectW(result, sizeof(bmInfo), &bmInfo))
            heightPx = bmInfo.bmHeight;

        wchar_t tip[160];
        swprintf_s(tip, L"正在滚动截屏… 第 %d 屏 · %d px · 请勿移动鼠标 · Esc 取消",
                   page + 1, heightPx);
        SetStatusTip(tip);

        ScrollTarget(target, rect, false);

        wchar_t waitTip[160];
        swprintf_s(waitTip, L"等待加载稳定… 第 %d 屏 · 请勿移动鼠标 · Esc 取消", page + 1);
        HBITMAP frame = WaitForStableCapture(rect, waitTip);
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

        int skipTop = -1;
        int skipBottom = 0;
        bool matched = FindAppendRange(prevBits, nextBits, skipTop, skipBottom);
        if (!matched)
        {
            // Weak match: wait and recapture — do not scroll again.
            DeleteObject(frame);
            if (++matchFails > kMatchFailRetry)
                break;

            SetStatusTip(L"拼接未对齐，等待重试… 请勿移动鼠标 · Esc 取消");
            PumpSleep(kScrollSettleMs);
            frame = WaitForStableCapture(rect, waitTip);
            if (!frame)
                break;
            if (!GetDib(prevFrame, prevBits) || !GetDib(frame, nextBits))
            {
                DeleteObject(frame);
                break;
            }
            matched = FindAppendRange(prevBits, nextBits, skipTop, skipBottom);
            if (!matched)
            {
                DeleteObject(frame);
                continue;
            }
        }

        const int added = nextBits.height - skipTop - skipBottom;
        if (added <= 2)
        {
            ++unchanged;
            DeleteObject(frame);
            if (unchanged >= kUnchangedLimit)
                break;
            continue;
        }

        unchanged = 0;
        matchFails = 0;
        HBITMAP stitched = AppendBitmap(result, frame, skipTop, skipBottom);
        DeleteObject(prevFrame);
        prevFrame = static_cast<HBITMAP>(CopyImage(frame, IMAGE_BITMAP, 0, 0, 0));
        DeleteObject(frame);
        if (!stitched)
            break;

        DeleteObject(result);
        result = stitched;

        BITMAP bm{};
        if (GetObjectW(result, sizeof(bm), &bm) && bm.bmHeight >= kMaxResultHeight)
            break;
    }

    if (prevFrame)
        DeleteObject(prevFrame);

    if (cancelled)
    {
        SetStatusTip(L"已取消滚动截屏");
        PumpSleep(700);
        DestroyStatusTip();
        DeleteObject(result);
        return nullptr;
    }

    BITMAP doneBm{};
    int doneH = 0, doneW = 0;
    if (GetObjectW(result, sizeof(doneBm), &doneBm))
    {
        doneW = doneBm.bmWidth;
        doneH = doneBm.bmHeight;
    }
    wchar_t doneTip[160];
    swprintf_s(doneTip, L"滚动截屏完成  %d × %d", doneW, doneH);
    SetStatusTip(doneTip);
    PumpSleep(900);
    DestroyStatusTip();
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
        if (wParam == 1 && g_picker && !g_picker->finished)
        {
            // NOACTIVATE overlays often don't receive WM_KEYDOWN — poll Esc.
            if (GetAsyncKeyState(VK_ESCAPE) & 0x8000)
            {
                FinishPicker(false);
                return 0;
            }
            if (g_picker->dragging)
                return 0;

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
        auto* surface = SurfaceFromHwnd(hwnd);

        // Full double-buffer from frozen snapshot — never BitBlt the live screen
        // (that was reading our own previous frame and leaving border trails).
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP canvas = CreateCompatibleBitmap(hdc, client.right, client.bottom);
        HGDIOBJ oldCanvas = SelectObject(mem, canvas);

        if (surface && surface->snapshot)
        {
            HDC snapDc = CreateCompatibleDC(mem);
            HGDIOBJ oldSnap = SelectObject(snapDc, surface->snapshot);
            BitBlt(mem, 0, 0, client.right, client.bottom, snapDc, 0, 0, SRCCOPY);
            SelectObject(snapDc, oldSnap);
            DeleteDC(snapDc);
        }
        else
        {
            HBRUSH bg = CreateSolidBrush(RGB(30, 30, 30));
            FillRect(mem, &client, bg);
            DeleteObject(bg);
        }

        RECT sel = SelectionRect();
        RECT local{};
        bool hasSel = false;
        if (!RectEmpty(sel) && surface)
        {
            local = {
                sel.left - surface->bounds.left,
                sel.top - surface->bounds.top,
                sel.right - surface->bounds.left,
                sel.bottom - surface->bounds.top
            };
            hasSel = !RectEmpty(local);
        }

        HDC dimDc = CreateCompatibleDC(mem);
        HBITMAP dimBmp = CreateCompatibleBitmap(mem, client.right, client.bottom);
        HGDIOBJ oldDim = SelectObject(dimDc, dimBmp);
        HBRUSH brush = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(dimDc, &client, brush);
        DeleteObject(brush);
        if (hasSel)
            ExcludeClipRect(dimDc, local.left, local.top, local.right, local.bottom);
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 100, 0 };
        AlphaBlend(mem, 0, 0, client.right, client.bottom, dimDc, 0, 0, client.right, client.bottom, bf);
        SelectObject(dimDc, oldDim);
        DeleteObject(dimBmp);
        DeleteDC(dimDc);

        if (hasSel)
        {
            const COLORREF color = g_picker->manual ? RGB(80, 220, 120) : RGB(0, 174, 255);
            HPEN pen = CreatePen(PS_SOLID, 3, color);
            HGDIOBJ oldPen = SelectObject(mem, pen);
            HGDIOBJ oldBrush = SelectObject(mem, GetStockObject(NULL_BRUSH));
            Rectangle(mem, local.left, local.top, local.right, local.bottom);
            SelectObject(mem, oldBrush);
            SelectObject(mem, oldPen);
            DeleteObject(pen);

            const wchar_t* tip = g_picker->manual
                ? L"松开完成框选 · Esc / 右键取消"
                : L"单击用当前高亮 · 拖动可自选区域 · Esc / 右键取消";
            DrawTip(mem, local.left, (std::max)(0L, local.top - 28L), tip);
        }
        else
        {
            DrawTip(mem, 24, 24, L"移动指针自动高亮窗口 · 也可拖动框选 · Esc / 右键取消");
        }

        BitBlt(hdc, 0, 0, client.right, client.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, oldCanvas);
        DeleteObject(canvas);
        DeleteDC(mem);

        if (g_picker)
            g_picker->lastPaintSel = sel;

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
    WNDCLASSEXW picker{ sizeof(picker) };
    picker.lpfnWndProc = PickerProc;
    picker.hInstance = instance;
    picker.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    picker.lpszClassName = kPickerClass;
    picker.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassExW(&picker);

    WNDCLASSEXW status{ sizeof(status) };
    status.lpfnWndProc = StatusProc;
    status.hInstance = instance;
    status.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    status.lpszClassName = kStatusClass;
    status.hbrBackground = static_cast<HBRUSH>(GetStockObject(NULL_BRUSH));
    RegisterClassExW(&status);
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
            OverlaySurface surface{};
            surface.bounds = *lprc;
            surface.snapshot = CaptureMonitorBitmap(surface.bounds);
            surface.hwnd = CreateWindowExW(
                WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
                kPickerClass,
                L"ScreenCapPlus Scroll Picker",
                WS_POPUP,
                lprc->left, lprc->top,
                lprc->right - lprc->left, lprc->bottom - lprc->top,
                d->owner, nullptr, d->instance, nullptr);
            SetLayeredWindowAttributes(surface.hwnd, 0, 255, LWA_ALPHA);
            d->state->overlays.push_back(surface);
            ShowWindow(surface.hwnd, SW_SHOWNOACTIVATE);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&data));

    if (state.overlays.empty())
    {
        g_picker = nullptr;
        return false;
    }

    // Focus first overlay for mouse/keyboard without aggressive foreground fights.
    SetCapture(nullptr);
    SetTimer(state.overlays[0].hwnd, 1, 50, nullptr);
    SetFocus(state.overlays[0].hwnd);

    // Peek loop so Esc can be polled even when overlays are NOACTIVATE.
    while (!state.finished)
    {
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8000)
        {
            FinishPicker(false);
            break;
        }

        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                PostQuitMessage(static_cast<int>(msg.wParam));
                FinishPicker(false);
                break;
            }
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE)
            {
                FinishPicker(false);
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (state.finished)
            break;
        Sleep(10);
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
