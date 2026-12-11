#include "scroll_capture.h"
#include "capture.h"

namespace
{
constexpr wchar_t kPickerClass[] = L"ScreenCapPlusScrollPicker";
constexpr int kMaxResultHeight = 32000;
constexpr int kMaxPages = 80;
constexpr int kScrollSettleMs = 240;
constexpr int kUnchangedLimit = 3;

struct PickerState
{
    std::vector<HWND> overlays;
    RECT targetRect{};
    HWND targetWnd = nullptr;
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

HWND PickTargetAtCursor(POINT pt)
{
    for (HWND overlay : g_picker->overlays)
        SetWindowPos(overlay, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_HIDEWINDOW | SWP_NOACTIVATE);

    HWND hit = WindowFromPoint(pt);

    for (HWND overlay : g_picker->overlays)
        SetWindowPos(overlay, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE);

    if (!hit)
        return nullptr;

    HWND cur = hit;
    HWND best = hit;
    for (int i = 0; i < 8 && cur; ++i)
    {
        RECT r = ScreenRectOfWindow(cur);
        if (RectWidth(r) >= 80 && RectHeight(r) >= 80)
            best = cur;
        HWND parent = GetParent(cur);
        if (!parent || parent == GetDesktopWindow())
            break;
        cur = parent;
    }

    HWND root = GetAncestor(best, GA_ROOT);
    if (root && root != best)
    {
        RECT rb = ScreenRectOfWindow(best);
        RECT rr = ScreenRectOfWindow(root);
        const double areaB = double(RectWidth(rb)) * RectHeight(rb);
        const double areaR = double(RectWidth(rr)) * RectHeight(rr);
        if (areaR > 0 && areaB / areaR > 0.85)
            best = root;
    }
    return best;
}

void UpdateHighlight(HWND target)
{
    if (!g_picker)
        return;
    g_picker->targetWnd = target;
    g_picker->targetRect = ScreenRectOfWindow(target);
    for (HWND overlay : g_picker->overlays)
    {
        if (overlay)
            InvalidateRect(overlay, nullptr, FALSE);
    }
}

void FinishPicker(bool ok)
{
    if (!g_picker || g_picker->finished)
        return;
    g_picker->finished = true;
    g_picker->success = ok;
    for (HWND overlay : g_picker->overlays)
    {
        if (overlay)
            DestroyWindow(overlay);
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

// Returns how many top rows of `next` already exist at the bottom of `prev` (skip when appending).
int FindAppendSkip(const DibBits& prev, const DibBits& next)
{
    if (prev.width != next.width || prev.height <= 0 || next.height <= 0)
        return next.height;

    const int w = prev.width;
    const int h = prev.height;
    const int band = (std::min)(h / 3, 160);
    if (band < 8)
        return next.height;

    const int prevStart = h - band;
    int bestDelta = h - band;
    double bestScore = 1e100;

    for (int delta = 0; delta <= h - band; ++delta)
    {
        double score = 0;
        int samples = 0;
        for (int y = 0; y < band; y += 2)
        {
            const BYTE* a = prev.bytes.data() + static_cast<size_t>(prevStart + y) * prev.stride;
            const BYTE* b = next.bytes.data() + static_cast<size_t>(delta + y) * next.stride;
            for (int x = 0; x < w; x += 4)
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

    if (bestScore > 2800.0)
        return next.height; // unreliable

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
    const int addH = bb.bmHeight - skipTop;
    if (addH <= 0)
        return static_cast<HBITMAP>(CopyImage(base, IMAGE_BITMAP, 0, 0, 0));

    const int outH = ab.bmHeight + addH;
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
    SetCursorPos(cx, cy);
    Sleep(20);

    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_WHEEL;
    in.mi.mouseData = static_cast<DWORD>(-WHEEL_DELTA * 3);
    SendInput(1, &in, sizeof(INPUT));

    PostMessageW(hwnd, WM_VSCROLL, MAKEWPARAM(SB_PAGEDOWN, 0), 0);
    PostMessageW(hwnd, WM_MOUSEWHEEL,
                 MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA * 3)),
                 MAKELPARAM(static_cast<WORD>(cx), static_cast<WORD>(cy)));
}

HBITMAP RunScrollEngine(HWND target, RECT rect)
{
    if (RectWidth(rect) < 20 || RectHeight(rect) < 20)
        return nullptr;

    rect.left += 1;
    rect.top += 1;
    rect.right -= 1;
    rect.bottom -= 1;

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

        HBITMAP frame = CaptureMonitorBitmap(rect);
        if (!frame)
            break;

        DibBits prevBits{}, nextBits{};
        if (!GetDib(prevFrame, prevBits) || !GetDib(frame, nextBits))
        {
            DeleteObject(frame);
            break;
        }

        const int skip = FindAppendSkip(prevBits, nextBits);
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

LRESULT CALLBACK PickerProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_TIMER:
        if (wParam == 1 && g_picker && !g_picker->finished)
        {
            POINT pt{};
            GetCursorPos(&pt);
            HWND target = PickTargetAtCursor(pt);
            if (target != g_picker->targetWnd)
                UpdateHighlight(target);
        }
        return 0;
    case WM_LBUTTONUP:
        if (g_picker && !g_picker->finished && g_picker->targetWnd && !RectEmpty(g_picker->targetRect))
            FinishPicker(true);
        return 0;
    case WM_RBUTTONUP:
        FinishPicker(false);
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE)
            FinishPicker(false);
        return 0;
    case WM_PAINT:
    {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT client{};
        GetClientRect(hwnd, &client);

        HDC dimDc = CreateCompatibleDC(hdc);
        HBITMAP dimBmp = CreateCompatibleBitmap(hdc, client.right, client.bottom);
        HGDIOBJ old = SelectObject(dimDc, dimBmp);
        HBRUSH brush = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(dimDc, &client, brush);
        DeleteObject(brush);
        BLENDFUNCTION bf{ AC_SRC_OVER, 0, 90, 0 };
        AlphaBlend(hdc, 0, 0, client.right, client.bottom, dimDc, 0, 0, client.right, client.bottom, bf);
        SelectObject(dimDc, old);
        DeleteObject(dimBmp);
        DeleteDC(dimDc);

        if (g_picker && !RectEmpty(g_picker->targetRect))
        {
            RECT screen = g_picker->targetRect;
            POINT origin{ 0, 0 };
            ClientToScreen(hwnd, &origin);
            RECT local{
                screen.left - origin.x,
                screen.top - origin.y,
                screen.right - origin.x,
                screen.bottom - origin.y
            };

            // Clear the highlighted region so the target stays visible.
            HDC screenDc = GetDC(nullptr);
            BitBlt(hdc, local.left, local.top, RectWidth(local), RectHeight(local),
                   screenDc, screen.left, screen.top, SRCCOPY);
            ReleaseDC(nullptr, screenDc);

            HPEN pen = CreatePen(PS_SOLID, 3, RGB(0, 174, 255));
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Rectangle(hdc, local.left, local.top, local.right, local.bottom);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);

            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(255, 255, 255));
            const wchar_t* tip = L"点击开始滚动截屏 · Esc 取消";
            TextOutW(hdc, local.left, (std::max)(0L, local.top - 22L), tip, static_cast<int>(wcslen(tip)));
        }
        else
        {
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(255, 255, 255));
            const wchar_t* tip = L"将指针移到要滚动截取的区域 · Esc 取消";
            TextOutW(hdc, 24, 24, tip, static_cast<int>(wcslen(tip)));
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
    RECT vs{};
    vs.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    vs.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    vs.right = vs.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    vs.bottom = vs.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);

    HWND overlay = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        kPickerClass,
        L"ScreenCapPlus Scroll Picker",
        WS_POPUP,
        vs.left, vs.top, RectWidth(vs), RectHeight(vs),
        owner, nullptr, instance, nullptr);
    SetLayeredWindowAttributes(overlay, 0, 255, LWA_ALPHA);
    state.overlays.push_back(overlay);
    ShowWindow(overlay, SW_SHOW);
    SetForegroundWindow(overlay);
    SetFocus(overlay);
    SetTimer(overlay, 1, 50, nullptr);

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

    const bool okPick = state.success && state.targetWnd && !RectEmpty(state.targetRect);
    HWND target = state.targetWnd;
    RECT rect = state.targetRect;
    g_picker = nullptr;

    if (!okPick)
        return false;

    Sleep(150);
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
