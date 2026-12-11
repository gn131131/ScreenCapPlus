#pragma once
#include "common.h"

struct CaptureResult;

void RegisterScrollCaptureClass(HINSTANCE instance);

// Hover-highlight a window, click to scroll-capture it. Esc cancels.
// On success, out.bitmap is owned by the caller.
bool RunScrollCaptureSession(HWND owner, CaptureResult& out);
