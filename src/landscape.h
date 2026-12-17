#pragma once
#include <windows.h>
#include <gdiplus.h>

namespace brume {
void landscape(Gdiplus::Graphics& g, Gdiplus::RectF area);
void mark(Gdiplus::Graphics& g, float x, float y, float size, Gdiplus::Color color);
}
