#include "landscape.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace brume {
using namespace Gdiplus;

void mark(Graphics& g, float x, float y, float size, Color ink) {
    auto state = g.Save();
    g.TranslateTransform(x, y);
    g.ScaleTransform(size / 32, size / 32);
    SolidBrush fill(ink);
    g.FillPie(&fill, 6, 3, 20, 20, 180, 180);
    Pen stroke(ink, 2.8f);
    stroke.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    g.DrawBezier(&stroke, 2, 19, 12, 12, 20, 24, 30, 17);
    g.DrawBezier(&stroke, 5, 25, 14, 20, 20, 30, 27, 24);
    g.Restore(state);
}

void landscape(Graphics& g, RectF area) {
    auto handle = FindResource(nullptr, MAKEINTRESOURCE(2), RT_RCDATA);
    auto data = static_cast<BYTE*>(LockResource(LoadResource(nullptr,handle)));
    if (!data || SizeofResource(nullptr,handle)!=1536*1024*4) return;
    Bitmap image(1536,1024,1536*4,PixelFormat32bppPARGB,data);
    float ratio = std::max(area.Width/1536.f,area.Height/1024.f);
    float w = 1536*ratio, h = 1024*ratio;
    g.SetInterpolationMode(InterpolationModeBilinear);
    g.DrawImage(&image,area.X+(area.Width-w)*.56f,area.Y+(area.Height-h)*.41f,w,h);
    LinearGradientBrush tint(PointF(0,area.Y),PointF(0,area.GetBottom()),
                             Color(0x3614233b),Color(0x110e1b31));
    g.FillRectangle(&tint,area);
}

}
