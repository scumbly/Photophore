// SPDX-License-Identifier: GPL-2.0-or-later
#include "squid.h"
#include <math.h>

// Shapes are laid out in a 32-unit box.
struct Painter {
    gp::Graphics& g;
    const gp::Brush& fill;
    void operator()(const gp::PointF* p, int n) const {
        g.FillPolygon(&fill, p, n, gp::FillModeWinding);
    }
};

// Fills a tapering tentacle along chained cubic Beziers, plus its mirror image.
static void Tentacle(const Painter& paint, const float* q, int curves, float w0, float w1) {
    const int N = 14, MAX = 2 * N + 1;
    for (int side = 0; side < 2; side++) {
        gp::PointF edge[MAX * 2];
        int n = 0, total = curves * N + 1;
        for (int c = 0; c < curves; c++) {
            const float* p = q + c * 6;
            for (int i = c ? 1 : 0; i <= N; i++, n++) {
                float t = i / (float)N, u = 1 - t;
                float x = u*u*u*p[0] + 3*u*u*t*p[2] + 3*u*t*t*p[4] + t*t*t*p[6];
                float y = u*u*u*p[1] + 3*u*u*t*p[3] + 3*u*t*t*p[5] + t*t*t*p[7];
                float dx = u*u*(p[2]-p[0]) + 2*u*t*(p[4]-p[2]) + t*t*(p[6]-p[4]);
                float dy = u*u*(p[3]-p[1]) + 2*u*t*(p[5]-p[3]) + t*t*(p[7]-p[5]);
                float len = max(sqrtf(dx*dx + dy*dy), 1e-4f);
                float w = (w0 + (w1 - w0) * (c + t) / curves) / 2, nx = -dy / len * w, ny = dx / len * w;
                float ax = x + nx, bx = x - nx;
                edge[n] = gp::PointF(side ? 32 - ax : ax, y + ny);
                edge[2 * total - 1 - n] = gp::PointF(side ? 32 - bx : bx, y - ny);
            }
        }
        paint(edge, 2 * total);
    }
}

static void Shapes(const Painter& paint, bool simple) {
    if (simple) {                        // fine detail turns to mush below 24 px
        const gp::PointF body[] = { {16,-1}, {24,10}, {24,12}, {20,12}, {20,22}, {18,26},
                                    {14,26}, {12,22}, {12,12}, {8,12}, {8,10} };
        const float upper[] = { 14,21, 6,23, 2.6f,19.5f, 3,15, 3.2f,12, 5,11, 4.6f,7 };
        const float lower[] = { 14.5f,23.5f, 12,29, 7,30.5f, 1,27 };
        paint(body, ARRAYSIZE(body));
        Tentacle(paint, upper, 2, 3.4f, 1.8f);
        Tentacle(paint, lower, 1, 4.2f, 1.8f);
    } else {
        const gp::PointF body[] = { {16,0.3f}, {22.6f,11}, {22,13}, {19.8f,12.4f}, {20.2f,17.4f}, {19.4f,18.4f},
                                    {20,22}, {18,26}, {14,26}, {12,22}, {12.6f,18.4f}, {11.8f,17.4f},
                                    {12.2f,12.4f}, {10,13}, {9.4f,11} };
        const float upper[] = { 14,22.5f, 4.5f,24.5f, 0.8f,17.5f, 4.6f,10.5f, 6,7.8f, 4.6f,5.6f, 1.8f,6.4f };
        const float inner[] = { 13.5f,21, 6.2f,22, 6.8f,18.4f, 8.4f,16.4f, 9.6f,14.6f, 7.4f,13.2f, 6.6f,15.2f };
        const float lower[] = { 14.6f,24.5f, 12,30.6f, 6,29.8f, 3,28.4f, 0.8f,27.4f, 0.2f,29.6f, 1.8f,30.2f };
        paint(body, ARRAYSIZE(body));
        Tentacle(paint, upper, 2, 3.2f, 0.9f);
        Tentacle(paint, inner, 2, 2.6f, 0.9f);
        Tentacle(paint, lower, 2, 3.6f, 0.9f);
    }
}

void DrawSquid(gp::Graphics& g, float x, float y, float px, const gp::Brush& fill) {
    gp::GraphicsState st = g.Save();
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    g.TranslateTransform(x, y);
    g.ScaleTransform(px / 32, px / 32);
    Shapes({ g, fill }, px < 24);
    g.Restore(st);
}
