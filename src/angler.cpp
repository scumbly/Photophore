// SPDX-License-Identifier: GPL-2.0-or-later
#include "angler.h"
#include <math.h>

typedef gp::PointF Pt;
struct Painter { gp::Graphics& g; const gp::Brush& fill; };

// Adds a tapering, slightly curved spike from a to b.
static void AddSpike(gp::GraphicsPath& p, Pt a, Pt b, float width, float bend) {
    float dx = b.X - a.X, dy = b.Y - a.Y, len = sqrtf(dx * dx + dy * dy), nx = -dy / len, ny = dx / len, w = width / 2;
    Pt mid((a.X + b.X) / 2 + nx * bend * len, (a.Y + b.Y) / 2 + ny * bend * len);
    auto off = [&](Pt q, float d) { return Pt(q.X + nx * d, q.Y + ny * d); };
    const Pt there[] = { off(a, w), off(mid, w * 0.64f), b }, back[] = { b, off(mid, -w * 0.64f), off(a, -w) };
    p.StartFigure();
    p.AddCurve(there, 3);
    p.AddCurve(back, 3);
    p.CloseFigure();
}
static void Spike(const Painter& o, Pt a, Pt b, float width, float bend) {
    gp::GraphicsPath p;
    AddSpike(p, a, b, width, bend);
    o.g.FillPath(&o.fill, &p);
}

// Rays from the base a-b to the tips c-d, webbed for part of their length. `bulge` lengthens the middle ones.
static void Fin(const Painter& o, int rays, float web, Pt a, Pt b, Pt c, Pt d, float bulge, float width) {
    Pt skin[12];
    int n = 0;
    skin[n++] = a;
    for (int i = 0; i < rays; i++) {
        float t = i / (float)(rays - 1), k = 1 + bulge * sinf(3.14159f * t);
        Pt from(a.X + (b.X - a.X) * t, a.Y + (b.Y - a.Y) * t);
        Pt by((c.X + (d.X - c.X) * t - from.X) * k, (c.Y + (d.Y - c.Y) * t - from.Y) * k);
        Spike(o, from, from + by, width, 0.03f);
        skin[n++] = Pt(from.X + by.X * web, from.Y + by.Y * web);
    }
    skin[n++] = b;
    o.g.FillPolygon(&o.fill, skin, n);
}

// The lure: a stalk along one Bezier curve and the light at its end.
static void Lure(const Painter& o, const Pt (&stalk)[4], float width, Pt light, float r) {
    gp::Pen pen(&o.fill, width);
    pen.SetStartCap(gp::LineCapRound);
    pen.SetEndCap(gp::LineCapRound);
    o.g.DrawBezier(&pen, stalk[0], stalk[1], stalk[2], stalk[3]);
    o.g.FillEllipse(&o.fill, light.X - r, light.Y - r, 2 * r, 2 * r);
}

template <int A, int B, int C, int D>
static void AddBody(gp::GraphicsPath& p, const Pt (&back)[A], const Pt (&belly)[B], const Pt (&jaw)[C], const Pt (&palate)[D]) {
    p.AddCurve(back, A);
    p.AddCurve(belly, B);
    p.AddCurve(jaw, C);
    p.AddCurve(palate, D);
    p.CloseFigure();
}

// Both are laid out in a 32-unit box, facing left.
static void Small(const Painter& o) {            // for the tray: one bold tooth, plain fins
    const Pt back[] = { {6.6f,11.4f}, {9.6f,8.2f}, {14,6.8f}, {19,7.8f}, {23.6f,11.6f}, {26,15.4f} };
    const Pt belly[] = { {26,20.4f}, {23.6f,25}, {19.4f,29}, {14,31}, {8,30.4f}, {3,27}, {0.4f,22}, {0,16} };
    const Pt jaw[] = { {2,16}, {3.2f,20}, {5.8f,22.6f}, {11.6f,23} };
    const Pt palate[] = { {11.6f,23}, {10.4f,16.4f}, {6.6f,11.4f} };
    const Pt tail[] = { {24.6f,16}, {32,11.4f}, {30.8f,18}, {32,24.6f}, {24.6f,20} };
    const Pt dorsal[] = { {18,7.2f}, {24,6}, {28.4f,9}, {25.4f,14} }, anal[] = { {25,22}, {28.4f,27}, {24,29.6f}, {18,29.6f} };
    const Pt tooth[] = { {7.2f,12}, {10.4f,16}, {6.2f,20.6f} };
    gp::GraphicsPath body;
    AddBody(body, back, belly, jaw, palate);
    o.g.FillPath(&o.fill, &body);
    o.g.FillPolygon(&o.fill, tail, ARRAYSIZE(tail));
    o.g.FillPolygon(&o.fill, dorsal, ARRAYSIZE(dorsal));
    o.g.FillPolygon(&o.fill, anal, ARRAYSIZE(anal));
    o.g.FillPolygon(&o.fill, tooth, ARRAYSIZE(tooth));
    Lure(o, { {13,8}, {13,3}, {10.6f,1}, {5,1.4f} }, 2, {3,4}, 3);
}

static void Large(const Painter& o, bool fine) {
    o.g.ScaleTransform(0.91f, 0.91f);
    o.g.TranslateTransform(-0.6f, 1.4f);
    const Pt back[] = { {7,10.2f}, {9,8.4f}, {13,6.4f}, {18,6.5f}, {22.6f,9.4f}, {25.8f,13.8f}, {28.6f,16.4f} };
    const Pt belly[] = { {28.6f,20}, {25.8f,22.2f}, {22.6f,26.4f}, {17.5f,29.9f}, {12,30.8f}, {6.6f,29}, {3.2f,24.8f}, {1.8f,19.6f}, {2.5f,17.2f} };
    const Pt jaw[] = { {2.5f,17.2f}, {4,20.4f}, {7.4f,23}, {12.6f,22.8f} };
    const Pt palate[] = { {12.6f,22.8f}, {12,18}, {9.6f,13.8f}, {7,10.2f} };
    gp::GraphicsPath body(gp::FillModeAlternate);
    AddBody(body, back, belly, jaw, palate);
    // The side fin's rays are holes in the body.
    for (int i = 0; fine && i < 4; i++) AddSpike(body, Pt(18.6f, 19.4f + i * 0.9f), Pt(22.6f - 0.25f * i * i, 18 + i * 2.1f), 0.55f, 0.04f);
    o.g.FillPath(&o.fill, &body);
    static const struct { Pt gum, tip; float w; } teeth[] = {           // straight needles of uneven length
        { {7.4f,10.8f}, {5.2f,15.4f}, 1 }, { {8.7f,12.4f}, {6.2f,18.8f}, 1.2f }, { {9.9f,14.2f}, {8.4f,18}, 0.9f },
        { {10.9f,15.8f}, {8.8f,21.2f}, 1.1f }, { {11.8f,17.8f}, {10.8f,20.4f}, 0.9f },
        { {2.7f,18}, {3.7f,12.8f}, 1 }, { {3.9f,20.2f}, {4.6f,16.8f}, 0.9f }, { {5.6f,22}, {7,17.2f}, 1 }, { {8,23}, {8.8f,20.8f}, 0.9f },
    };
    for (int i = 0; i < ARRAYSIZE(teeth); i++)
        if (fine || i == 1 || i == 3 || i == 5) Spike(o, teeth[i].gum, teeth[i].tip, teeth[i].w * (fine ? 1 : 1.7f), 0);
    Fin(o, 8, 0.62f, {28,16.2f}, {28,20.2f}, {34.6f,11.6f}, {34.4f,25}, 0.08f, 0.75f);              // tail
    Fin(o, 8, 0.6f, {19.6f,8}, {26.8f,15.6f}, {23.4f,4.8f}, {32,9.8f}, 0.22f, 0.8f);                // back
    Fin(o, 6, 0.6f, {26.8f,20.8f}, {22,25.8f}, {31.8f,25.6f}, {25.2f,29.4f}, 0.18f, 0.8f);          // belly
    Lure(o, { {9.8f,8.8f}, {10.4f,3.4f}, {8,0.4f}, {4.4f,2.2f} }, 0.95f, {3.6f,3.4f}, 1.9f);
    Spike(o, {2.6f,4.4f}, {0.9f,7}, 0.8f, -0.15f);
    Spike(o, {3.8f,4.8f}, {3.4f,7.6f}, 0.7f, 0.12f);
}

void DrawAngler(gp::Graphics& g, float x, float y, float px, const gp::Brush& fill) {
    gp::GraphicsState st = g.Save();
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(gp::PixelOffsetModeHalf);
    g.TranslateTransform(x, y);
    g.ScaleTransform(px / 32, px / 32);
    if (px < 24) Small({ g, fill }); else Large({ g, fill }, px >= 40);
    g.Restore(st);
}
