#pragma once
#include "common.h"

struct CaptureResult
{
    HBITMAP bitmap = nullptr;
    RECT screenBounds{};
};

// Modal capture UI across all monitors. Returns true on success.
bool RunCaptureSession(HWND owner, CaptureResult& out);
void RegisterCaptureClass(HINSTANCE instance);
