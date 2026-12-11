#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <windows.h>
#include <shellapi.h>
#include <commdlg.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "resource.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "msimg32.lib")

inline RECT NormalizeRect(POINT a, POINT b)
{
    RECT r{};
    r.left = (std::min)(a.x, b.x);
    r.top = (std::min)(a.y, b.y);
    r.right = (std::max)(a.x, b.x);
    r.bottom = (std::max)(a.y, b.y);
    return r;
}

inline int RectWidth(const RECT& r) { return r.right - r.left; }
inline int RectHeight(const RECT& r) { return r.bottom - r.top; }

inline bool RectEmpty(const RECT& r)
{
    return RectWidth(r) <= 0 || RectHeight(r) <= 0;
}

inline RECT IntersectRects(const RECT& a, const RECT& b)
{
    RECT out{};
    out.left = (std::max)(a.left, b.left);
    out.top = (std::max)(a.top, b.top);
    out.right = (std::min)(a.right, b.right);
    out.bottom = (std::min)(a.bottom, b.bottom);
    return out;
}

inline HBITMAP CaptureMonitorBitmap(const RECT& bounds)
{
    const int w = RectWidth(bounds);
    const int h = RectHeight(bounds);
    if (w <= 0 || h <= 0)
        return nullptr;

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    BitBlt(mem, 0, 0, w, h, screen, bounds.left, bounds.top, SRCCOPY | CAPTUREBLT);
    SelectObject(mem, old);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return bmp;
}

inline HBITMAP CropBitmap(HBITMAP source, int srcX, int srcY, int w, int h)
{
    HDC screen = GetDC(nullptr);
    HDC srcDc = CreateCompatibleDC(screen);
    HDC dstDc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ oldSrc = SelectObject(srcDc, source);
    HGDIOBJ oldDst = SelectObject(dstDc, bmp);
    BitBlt(dstDc, 0, 0, w, h, srcDc, srcX, srcY, SRCCOPY);
    SelectObject(srcDc, oldSrc);
    SelectObject(dstDc, oldDst);
    DeleteDC(srcDc);
    DeleteDC(dstDc);
    ReleaseDC(nullptr, screen);
    return bmp;
}

inline CLSID PngEncoderClsid()
{
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0)
        return {};

    std::vector<BYTE> buffer(size);
    auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
    Gdiplus::GetImageEncoders(num, size, codecs);
    for (UINT i = 0; i < num; ++i)
    {
        if (wcscmp(codecs[i].MimeType, L"image/png") == 0)
            return codecs[i].Clsid;
    }
    return {};
}
