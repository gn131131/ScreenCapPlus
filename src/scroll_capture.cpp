#include "scroll_capture.h"
#include "capture.h"

namespace
{
constexpr wchar_t kFrameClass[] = L"ScreenCapPlusScrollFrame";
constexpr int kMaxResultHeight = 32000;
constexpr int kMaxPages = 100;
constexpr int kScrollSettleMs = 280;
constexpr int kUnchangedLimit = 3;

struct PickerState
{
    HWND frame = nullptr;
    HWND targetWnd = nullptr;
    RECT targetRect{};
    bool finished = false;
    bool success = false;
    bool wasDown = false;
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

HWND PickTargetAtCursor(POINT pt)
{
    HWND hit = WindowFromPoint(pt);
    if (!hit)
        return nullptr;

    // Skip our highlight frame (also marked WS_EX_TRANSPARENT / HTTRANSPARENT).
    wchar_t cls[64]{};
    if (GetClassNameW(hit, cls, 64) && wcscmp(cls, kFrameClass) == 0)
        return g_picker ? g_picker->targetWnd : nullptr;

    // Deepest visible child under the point.
    HWND root = GetAncestor(hit, GA_ROOT);
    POINT client = pt;
    ScreenToClient(root, &client);
    HWND deep = RealChildWindowFromPoint(root, client);
    if (deep)
        hit = deep;

    // Climb to a usable sized window (avoid tiny chrome pieces).
    HWND cur = hit;
    HWND best = hit;
    for (int i = 0; i < 10 && cur; ++i)
    {
        RECT r = ScreenRectOfWindow(cur);
        const int w = RectWidth(r);
        const int h = RectHeight(r);
        if (w >= 120 && h >= 120 && w < GetSystemMetrics(SM_CXVIRTUALSCREEN) + 20)
            best = cur;

        DWORD style = static_cast<DWORD>(GetWindowLongPtrW(cur, GWL_STYLE));
        if ((style & WS_VSCROLL) || (style & WS_HSCROLL))
        {
            best = cur;
            break;
        }

        HWND parent = GetParent(cur);
        if (!parent)
            break;
        cur = parent;
    }
    return best;
}

void ApplyFrameRegion(HWND frame, const RECT& screenRect)
{
    if (!frame || RectEmpty(screenRect))
    {
        SetWindowRgn(frame, nullptr, TRUE);
        return;
    }

    const int border = 3;
    RECT outer = screenRect;
    InflateRect(&outer, border, border);

    // Move frame window to cover outer bounds.
    SetWindowPos(frame, HWND_TOPMOST,
                 outer.left, outer.top,
                 RectWidth(outer), RectHeight(outer),
                 SWP_NOACTIVATE);

    // Region = outer border ring only (hole in the middle = click-through to target).
    HRGN rgnOuter = CreateRectRgn(0, 0, RectWidth(outer), RectHeight(outer));
    HRGN rgnInner = CreateRectRgn(border, border,
                                  RectWidth(outer) - border,
                                  RectHeight(outer) - border);
    CombineRgn(rgnOuter, rgnOuter, rgnInner, RGN_DIFF);
    DeleteObject(rgnInner);
    SetWindowRgn(frame, rgnOuter, TRUE); // takes ownership of rgnOuter
}

void UpdateHighlight(HWND target)
{
    if (!g_picker || !g_picker->frame)
        return;

    g_picker->targetWnd = target;
    g_picker->targetRect = ScreenRectOfWindow(target);
    if (!target || RectEmpty(g_picker->targetRect))
    {
        ShowWindow(g_picker->frame, SW_HIDE);
        return;
    }

    ApplyFrameRegion(g_picker->frame, g_picker->targetRect);
    ShowWindow(g_picker->frame, SW_SHOWNA);
    InvalidateRect(g_picker->frame, nullptr, TRUE);
}

void FinishPicker(bool ok)
{
    if (!g_picker || g_picker->finished)
        return;
    g_picker->finished = true;
    g_picker->success = ok;
    if (g_picker->frame)
    {
        DestroyWindow(g_picker->frame);
        g_picker->frame = nullptr;
    }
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

// How many top rows of `next` overlap the bottom of `prev` and should be skipped when appending.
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
        return -1; // failed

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

    // Focus the target so wheel/scroll messages apply.
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    SetCursorPos(cx, cy);
    Sleep(40);

    INPUT inputs[1]{};
    inputs[0].type = INPUT_MOUSE;
    inputs[0].mi.dwFlags = MOUSEEVENTF_WHEEL;
    inputs[0].mi.mouseData = static_cast<DWORD>(-WHEEL_DELTA * 4);
    SendInput(1, inputs, sizeof(INPUT));

    PostMessageW(hwnd, WM_MOUSEWHEEL,
                 MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA * 4)),
                 MAKELPARAM(static_cast<WORD>(cx), static_cast<WORD>(cy)));
    PostMessageW(hwnd, WM_VSCROLL, MAKEWPARAM(SB_PAGEDOWN, 0), 0);
    PostMessageW(hwnd, WM_VSCROLL, MAKEWPARAM(SB_LINEDOWN, 0), 0);
}

HBITMAP RunScrollEngine(HWND target, RECT rect)
{
    if (!IsWindow(target) || RectWidth(rect) < 40 || RectHeight(rect) < 40)
        return nullptr;

    // Shrink a bit to avoid window chrome shadows affecting stitch.
    InflateRect(&rect, -2, -2);
    if (RectWidth(rect) < 40 || RectHeight(rect) < 40)
        return nullptr;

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

        // Pump messages so target UI can update.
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
            // Visually unchanged — likely bottom.
            ++unchanged;
            DeleteObject(frame);
            if (unchanged >= kUnchangedLimit)
                break;
            continue;
        }

        int skip = FindAppendSkip(prevBits, nextBits);
        if (skip < 0)
        {
            // Correlation failed but frames differ: append lower half as fallback.
            skip = nextBits.height / 2;
        }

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

LRESULT CALLBACK FrameProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_PAINT:
    {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HBRUSH brush = CreateSolidBrush(RGB(0, 174, 255));
        FillRect(hdc, &rc, brush);
        DeleteObject(brush);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_NCHITTEST:
        // Never take mouse — clicks go to the window underneath.
        return HTTRANSPARENT;
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool PickerTick()
{
    if (!g_picker || g_picker->finished)
        return false;

    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000)
    {
        FinishPicker(false);
        return false;
    }

    POINT pt{};
    GetCursorPos(&pt);
    HWND target = PickTargetAtCursor(pt);
    RECT rect = ScreenRectOfWindow(target);
    if (target != g_picker->targetWnd || !SameRect(rect, g_picker->targetRect))
        UpdateHighlight(target);

    const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    if (down && !g_picker->wasDown)
    {
        // Click edge: confirm current highlight.
        if (g_picker->targetWnd && !RectEmpty(g_picker->targetRect))
        {
            // Ignore clicks on taskbar / tray.
            HWND root = GetAncestor(g_picker->targetWnd, GA_ROOT);
            wchar_t cls[64]{};
            GetClassNameW(root ? root : g_picker->targetWnd, cls, 64);
            if (wcscmp(cls, L"Shell_TrayWnd") != 0 &&
                wcscmp(cls, L"Shell_SecondaryTrayWnd") != 0)
            {
                FinishPicker(true);
                return false;
            }
        }
    }
    g_picker->wasDown = down;
    return true;
}
} // namespace

void RegisterScrollCaptureClass(HINSTANCE instance)
{
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = FrameProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kFrameClass;
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(NULL_BRUSH));
    RegisterClassExW(&wc);
}

bool RunScrollCaptureSession(HWND owner, CaptureResult& out)
{
    PickerState state{};
    g_picker = &state;

    HINSTANCE instance = GetModuleHandleW(nullptr);
    state.frame = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
        kFrameClass,
        L"",
        WS_POPUP,
        0, 0, 0, 0,
        owner, nullptr, instance, nullptr);
    SetLayeredWindowAttributes(state.frame, 0, 220, LWA_ALPHA);
    ShowWindow(state.frame, SW_HIDE);

    // Do NOT steal foreground — avoids taskbar flashing.
    SetCursor(LoadCursorW(nullptr, IDC_CROSS));

    while (!state.finished)
    {
        if (!PickerTick())
            break;

        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
            {
                PostQuitMessage(static_cast<int>(msg.wParam));
                FinishPicker(false);
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(16);
    }

    const bool okPick = state.success && state.targetWnd && !RectEmpty(state.targetRect);
    HWND target = state.targetWnd;
    RECT rect = state.targetRect;
    g_picker = nullptr;

    if (!okPick)
        return false;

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
