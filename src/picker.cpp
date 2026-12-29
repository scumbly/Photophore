// SPDX-License-Identifier: GPL-2.0-or-later
#include "picker.h"
#include "gdip.h"
#include <windowsx.h>
#include <math.h>

struct Cell { float x, y, r; COLORREF c; };       // centre and radius, 96-dpi units

static const int kHex = 127, kCells = kHex + 8 + 7 + 2;
static const int kRowLen[13] = { 7, 8, 9, 10, 11, 12, 13, 12, 11, 10, 9, 8, 7 };
static const DWORD kColors[kCells] = {
    0x003366,0x336699,0x3366CC,0x003399,0x000099,0x0000CC,0x000066,
    0x006666,0x006699,0x0099CC,0x0066CC,0x0033CC,0x0000FF,0x3333FF,0x333399,
    0x008080,0x009999,0x33CCCC,0x00CCFF,0x0099FF,0x0066FF,0x3366FF,0x3333CC,0x666699,
    0x339966,0x00CC99,0x00FFCC,0x00FFFF,0x33CCFF,0x3399FF,0x6699FF,0x6666FF,0x6600FF,0x6600CC,
    0x339933,0x00CC66,0x00FF99,0x66FFCC,0x66FFFF,0x66CCFF,0x99CCFF,0x9999FF,0x9966FF,0x9933FF,0x9900FF,
    0x006600,0x00CC00,0x00FF00,0x66FF99,0x99FFCC,0xCCFFFF,0xCCECFF,0xCCCCFF,0xCC99FF,0xCC66FF,0xCC00FF,0x9900CC,
    0x003300,0x008000,0x33CC33,0x66FF66,0x99FF99,0xCCFFCC,0xFFFFFF,0xFFCCFF,0xFF99FF,0xFF66FF,0xFF00FF,0xCC00CC,0x660066,
    0x336600,0x009900,0x66FF33,0x99FF66,0xCCFF99,0xFFFFCC,0xFFCCCC,0xFF99CC,0xFF66CC,0xFF33CC,0xCC0099,0x800080,
    0x333300,0x669900,0x99FF33,0xCCFF66,0xFFFF99,0xFFCC99,0xFF9999,0xFF6699,0xFF3399,0xCC3399,0x990099,
    0x666633,0x99CC00,0xCCFF33,0xFFFF66,0xFFCC66,0xFF9966,0xFF7C80,0xFF0066,0xD60093,0x993366,
    0x808000,0xCCCC00,0xFFFF00,0xFFCC00,0xFF9933,0xFF6600,0xFF5050,0xCC0066,0x660033,
    0x996633,0xCC9900,0xFF9900,0xCC6600,0xFF3300,0xFF0000,0xCC0000,0x990033,
    0x663300,0x996600,0xCC3300,0x993300,0x990000,0x800000,0xA50021,
    0xF8F8F8,0xDDDDDD,0xB2B2B2,0x808080,0x5F5F5F,0x333333,0x1C1C1C,0x080808,
    0xEAEAEA,0xC0C0C0,0x969696,0x777777,0x4D4D4D,0x292929,0x111111,
    0xFFFFFF,0x000000,                            // the two large swatches
};
static Cell g_cell[kCells];
static int g_sel = -1, g_hover = -1;
static bool g_picking;                            // our own pick: keep the clicked swatch marked
static COLORREF g_value, g_back;

static void BuildCells() {
    const float w = 20, r = w / 1.7320508f, pitch = r * 1.5f, mid = PICKER_W / 2.0f;
    int k = 0;
    auto row = [&](int n, float y) { for (int i = 0; i < n; i++) g_cell[k++] = { mid + (i - (n - 1) / 2.0f) * w, y, r, 0 }; };
    for (int i = 0; i < 13; i++) row(kRowLen[i], r + 2 + i * pitch);
    float grey = r + 2 + 13 * pitch + 14;
    row(8, grey);
    row(7, grey + pitch);
    g_cell[k++] = { 23, grey + pitch / 2, 19, 0 };
    g_cell[k++] = { PICKER_W - 23.0f, grey + pitch / 2, 19, 0 };
    for (int i = 0; i < kCells; i++) g_cell[i].c = RGB(kColors[i] >> 16, kColors[i] >> 8 & 0xFF, kColors[i] & 0xFF);
}

static float Scale(HWND h) { return GetDpiForWindow(h) / 96.0f; }

static int HitTest(HWND h, LPARAM l) {
    float s = Scale(h), x = GET_X_LPARAM(l) / s, y = GET_Y_LPARAM(l) / s;
    for (int i = 0; i < kCells; i++) {
        const Cell& c = g_cell[i];
        float dx = fabsf(x - c.x), dy = fabsf(y - c.y), half = c.r * 0.8660254f;
        if (dx <= half && dy <= c.r - dx * 0.57735f) return i;      // point-up hexagon
    }
    return -1;
}

static void Hexagon(gp::PointF (&p)[6], const Cell& c, float grow) {
    float r = c.r + grow, w = r * 0.8660254f;
    p[0] = { c.x, c.y - r };       p[1] = { c.x + w, c.y - r / 2 }; p[2] = { c.x + w, c.y + r / 2 };
    p[3] = { c.x, c.y + r };       p[4] = { c.x - w, c.y + r / 2 }; p[5] = { c.x - w, c.y - r / 2 };
}

static void Paint(HWND h, HDC dst) {
    RECT rc;
    GetClientRect(h, &rc);
    HDC dc = CreateCompatibleDC(dst);
    HBITMAP bm = CreateCompatibleBitmap(dst, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(dc, bm);
    HBRUSH bg = CreateSolidBrush(g_back);
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    {
        GdiPlus gpInit;
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        g.ScaleTransform(Scale(h), Scale(h));
        gp::PointF p[6];
        auto color = [](COLORREF c) { return gp::Color(255, GetRValue(c), GetGValue(c), GetBValue(c)); };
        for (const Cell& c : g_cell) {
            gp::SolidBrush b(color(c.c));
            Hexagon(p, c, -0.4f);
            g.FillPolygon(&b, p, 6);
        }
        // Near-black swatches need an edge to be visible on the dark popup.
        gp::Pen faint(gp::Color(255, 52, 68, 88), 1);
        Hexagon(p, g_cell[kCells - 1], -0.8f);
        g.DrawPolygon(&faint, p, 6);
        auto mark = [&](int i, float white, float black) {
            Hexagon(p, g_cell[i], 0.4f);
            gp::Pen out(gp::Color(255, 0, 0, 0), black), in(gp::Color(255, 255, 255, 255), white);
            out.SetLineJoin(gp::LineJoinRound);
            g.DrawPolygon(&out, p, 6);
            g.DrawPolygon(&in, p, 6);
        };
        if (g_hover >= 0 && g_hover != g_sel) mark(g_hover, 1.2f, 2.8f);
        if (g_sel >= 0) mark(g_sel, GetFocus() == h ? 2.8f : 2.0f, 5.0f);
    }
    BitBlt(dst, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bm);
    DeleteDC(dc);
}

static void Notify(HWND h, int code) {
    SendMessageW(GetParent(h), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(h), code), (LPARAM)h);
}
static void SetHover(HWND h, int i) {
    if (i == g_hover) return;
    g_hover = i;
    InvalidateRect(h, nullptr, FALSE);
    Notify(h, PN_HOVER);
}
static void Pick(HWND h, int i) {
    g_sel = i;
    g_value = g_cell[i].c;
    InvalidateRect(h, nullptr, FALSE);
    g_picking = true;
    Notify(h, PN_PICKED);
    g_picking = false;
}

// Nearest swatch in the arrow's direction, favoring straight lines.
static int Step(int from, int dx, int dy) {
    if (from < 0) return kHex / 2;
    int best = from;
    float score = 1e9f;
    for (int i = 0; i < kCells; i++) {
        float x = g_cell[i].x - g_cell[from].x, y = g_cell[i].y - g_cell[from].y;
        float along = x * dx + y * dy, off = fabsf(x * dy) + fabsf(y * dx);
        if (along < 4) continue;
        float s = along + off * (dy ? 1.01f : 3.0f) - (off > 0 && x > 0 ? 0.01f : 0);
        if (s < score) { score = s; best = i; }
    }
    return best;
}

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; Paint(h, BeginPaint(h, &ps)); EndPaint(h, &ps); return 0; }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 };
        TrackMouseEvent(&t);
        SetHover(h, HitTest(h, l));
        return 0;
    }
    case WM_MOUSELEAVE: SetHover(h, -1); return 0;
    case WM_SHOWWINDOW: if (!w) g_hover = -1; return 0;
    case WM_LBUTTONDOWN: {
        int i = HitTest(h, l);
        SetFocus(h);
        if (i >= 0) Pick(h, i);
        return 0;
    }
    case WM_SETCURSOR: {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(h, &p);
        SetCursor(LoadCursorW(nullptr, HitTest(h, MAKELPARAM(p.x, p.y)) >= 0 ? IDC_HAND : IDC_ARROW));
        return TRUE;
    }
    case WM_SETFOCUS: case WM_KILLFOCUS:
        if (m == WM_KILLFOCUS) SetHover(h, -1);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_GETDLGCODE:
        // Take arrows always, and Enter so it picks instead of applying the text field.
        return DLGC_WANTARROWS | (l && ((MSG*)l)->wParam == VK_RETURN ? DLGC_WANTMESSAGE : 0);
    case WM_KEYDOWN: {
        int from = g_hover >= 0 ? g_hover : g_sel;
        switch (w) {
        case VK_LEFT:  SetHover(h, Step(from, -1, 0)); return 0;
        case VK_RIGHT: SetHover(h, Step(from, 1, 0)); return 0;
        case VK_UP:    SetHover(h, Step(from, 0, -1)); return 0;
        case VK_DOWN:  SetHover(h, Step(from, 0, 1)); return 0;
        case VK_SPACE: case VK_RETURN: if (from >= 0) Pick(h, from); return 0;
        }
        break;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

void RegisterPicker(HINSTANCE inst, COLORREF background) {
    g_back = background;
    BuildCells();
    WNDCLASSW wc = {};
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.lpszClassName = PICKER_CLASS;
    RegisterClassW(&wc);
}
void PickerSelect(HWND h, COLORREF c) {
    if (g_picking && c == g_value) return;
    g_sel = -1;
    for (int i = 0; i < kCells && g_sel < 0; i++) if (g_cell[i].c == c) g_sel = i;
    InvalidateRect(h, nullptr, FALSE);
}
COLORREF PickerValue() { return g_value; }
bool PickerHover(COLORREF& c) {
    if (g_hover < 0) return false;
    c = g_cell[g_hover].c;
    return true;
}
