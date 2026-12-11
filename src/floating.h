#pragma once
#include "common.h"

struct FloatingShot
{
    HWND hwnd = nullptr;
    HBITMAP bitmap = nullptr;
    int width = 0;
    int height = 0;
    bool dragging = false;
    POINT dragOffset{};
};

extern std::vector<FloatingShot*> g_shots;

bool CreateFloatingShot(HBITMAP bitmap, int screenX, int screenY, int width, int height);
void DestroyFloatingShot(FloatingShot* shot);
void HideAllShots(bool hide);
void CloseAllShots();
void RegisterFloatingClass(HINSTANCE instance);
