#include "floating.h"
#include <windowsx.h>

namespace
{
constexpr wchar_t kClassName[] = L"ScreenCapPlusFloating";

FloatingShot* FromHwnd(HWND hwnd)
{
    return reinterpret_cast<FloatingShot*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

void CopyShot(FloatingShot* shot)
{
    if (!shot || !shot->bitmap)
        return;

    if (!OpenClipboard(shot->hwnd))
        return;
    EmptyClipboard();

    HBITMAP copy = static_cast<HBITMAP>(CopyImage(shot->bitmap, IMAGE_BITMAP, 0, 0, LR_DEFAULTSIZE));
    if (copy)
        SetClipboardData(CF_BITMAP, copy);
    CloseClipboard();
}

void SaveShot(FloatingShot* shot)
{
    if (!shot || !shot->bitmap)
        return;

    wchar_t file[MAX_PATH]{};
    SYSTEMTIME st{};
    GetLocalTime(&st);
    swprintf_s(file, L"ScreenCapPlus_%04u%02u%02u_%02u%02u%02u.png",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = shot->hwnd;
    ofn.lpstrFilter = L"PNG 图片 (*.png)\0*.png\0JPEG 图片 (*.jpg)\0*.jpg\0BMP 图片 (*.bmp)\0*.bmp\0\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"png";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn))
        return;

    Gdiplus::Bitmap image(shot->bitmap, nullptr);
    const wchar_t* ext = wcsrchr(file, L'.');
    CLSID clsid{};
    if (ext && (_wcsicmp(ext, L".jpg") == 0 || _wcsicmp(ext, L".jpeg") == 0))
    {
        UINT num = 0, size = 0;
        Gdiplus::GetImageEncodersSize(&num, &size);
        std::vector<BYTE> buffer(size);
        auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
        Gdiplus::GetImageEncoders(num, size, codecs);
        for (UINT i = 0; i < num; ++i)
        {
            if (wcscmp(codecs[i].MimeType, L"image/jpeg") == 0)
            {
                clsid = codecs[i].Clsid;
                break;
            }
        }
        image.Save(file, &clsid, nullptr);
    }
    else if (ext && _wcsicmp(ext, L".bmp") == 0)
    {
        UINT num = 0, size = 0;
        Gdiplus::GetImageEncodersSize(&num, &size);
        std::vector<BYTE> buffer(size);
        auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
        Gdiplus::GetImageEncoders(num, size, codecs);
        for (UINT i = 0; i < num; ++i)
        {
            if (wcscmp(codecs[i].MimeType, L"image/bmp") == 0)
            {
                clsid = codecs[i].Clsid;
                break;
            }
        }
        image.Save(file, &clsid, nullptr);
    }
    else
    {
        clsid = PngEncoderClsid();
        image.Save(file, &clsid, nullptr);
    }
}

LRESULT CALLBACK FloatingProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    FloatingShot* shot = FromHwnd(hwnd);

    switch (msg)
    {
    case WM_NCCREATE:
    {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_LBUTTONDOWN:
        if (shot)
        {
            shot->dragging = true;
            shot->dragOffset = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            SetCapture(hwnd);
            SetFocus(hwnd);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (shot && shot->dragging && (wParam & MK_LBUTTON))
        {
            POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ClientToScreen(hwnd, &pt);
            SetWindowPos(hwnd, nullptr,
                         pt.x - shot->dragOffset.x,
                         pt.y - shot->dragOffset.y,
                         0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (shot)
        {
            shot->dragging = false;
            ReleaseCapture();
        }
        return 0;
    case WM_LBUTTONDBLCLK:
        if (shot)
            shot->dragging = false;
        ReleaseCapture();
        DestroyWindow(hwnd);
        return 0;
    case WM_RBUTTONUP:
    {
        POINT pt{ LOWORD(lParam), HIWORD(lParam) };
        ClientToScreen(hwnd, &pt);
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, IDM_SAVE, L"保存图片(&S)...");
        AppendMenuW(menu, MF_STRING, IDM_COPY, L"复制(&C)");
        AppendMenuW(menu, MF_STRING, IDM_HIDE, L"隐藏(&H)");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IDM_CLOSE, L"关闭(&X)");
        SetForegroundWindow(hwnd);
        TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
        DestroyMenu(menu);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wParam))
        {
        case IDM_SAVE: SaveShot(shot); break;
        case IDM_COPY: CopyShot(shot); break;
        case IDM_HIDE: ShowWindow(hwnd, SW_HIDE); break;
        case IDM_CLOSE: DestroyWindow(hwnd); break;
        }
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE)
            DestroyWindow(hwnd);
        else if (wParam == 'C' && (GetKeyState(VK_CONTROL) & 0x8000))
            CopyShot(shot);
        else if (wParam == 'S' && (GetKeyState(VK_CONTROL) & 0x8000))
            SaveShot(shot);
        return 0;
    case WM_PAINT:
    {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        if (shot && shot->bitmap)
        {
            HDC mem = CreateCompatibleDC(hdc);
            HGDIOBJ old = SelectObject(mem, shot->bitmap);
            BitBlt(hdc, 0, 0, shot->width, shot->height, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteDC(mem);
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
            HGDIOBJ oldPen = SelectObject(hdc, pen);
            HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
            Rectangle(hdc, 0, 0, shot->width, shot->height);
            SelectObject(hdc, oldBrush);
            SelectObject(hdc, oldPen);
            DeleteObject(pen);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DESTROY:
        DestroyFloatingShot(shot);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
} // namespace

std::vector<FloatingShot*> g_shots;

void RegisterFloatingClass(HINSTANCE instance)
{
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_DBLCLKS; // required for WM_LBUTTONDBLCLK
    wc.lpfnWndProc = FloatingProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_SIZEALL);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);
}

bool CreateFloatingShot(HBITMAP bitmap, int screenX, int screenY, int width, int height)
{
    auto* shot = new FloatingShot();
    shot->bitmap = bitmap;
    shot->width = width;
    shot->height = height;

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kClassName,
        L"ScreenCapPlus Shot",
        WS_POPUP,
        screenX, screenY, width, height,
        nullptr, nullptr, GetModuleHandleW(nullptr), shot);

    if (!hwnd)
    {
        DeleteObject(bitmap);
        delete shot;
        return false;
    }

    shot->hwnd = hwnd;
    g_shots.push_back(shot);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    return true;
}

void DestroyFloatingShot(FloatingShot* shot)
{
    if (!shot)
        return;

    auto it = std::find(g_shots.begin(), g_shots.end(), shot);
    if (it != g_shots.end())
        g_shots.erase(it);

    if (shot->bitmap)
        DeleteObject(shot->bitmap);
    delete shot;
}

void HideAllShots(bool hide)
{
    for (auto* shot : g_shots)
    {
        if (!shot || !shot->hwnd)
            continue;
        ShowWindow(shot->hwnd, hide ? SW_HIDE : SW_SHOW);
        if (!hide)
        {
            SetWindowPos(shot->hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
}

void CloseAllShots()
{
    auto copy = g_shots;
    for (auto* shot : copy)
    {
        if (shot && shot->hwnd)
            DestroyWindow(shot->hwnd);
    }
}
