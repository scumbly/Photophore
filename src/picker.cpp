// SPDX-License-Identifier: GPL-2.0-or-later
#include "picker.h"
#include "gdip.h"
#include <windowsx.h>
#include <math.h>

struct Cell { float x, y, r; COLORREF c, shown; };   // centre and radius, 96-dpi units; the color, and how it's drawn

static const int kHex = 127, kCells = kHex + 8 + 7 + 2;
static const int kRowLen[13] = { 7, 8, 9, 10, 11, 12, 13, 12, 11, 10, 9, 8, 7 };
static const DWORD kColors[kCells] = {
    // Rings around white: near-white tints, pastels, the pure hues, then a medium, a dark and a very
    // dark ring that each fade from vivid at the six main hues to muted between them. The dark ones
    // are evened out by eye response, so blues aren't lost and yellows don't glare.
    0x002C2C,0x08262C,0x102028,0x141B22,0x0F1625,0x080F2F,0x000040,
    0x082B25,0x006C6C,0x195A6A,0x385161,0x394A63,0x1D2F77,0x00008A,0x0F082F,
    0x102921,0x196757,0x00ADAD,0x278DB0,0x6386AA,0x294EBB,0x0000C7,0x2F1D78,0x140E22,
    0x172820,0x365E4E,0x26AC8A,0x00FFFF,0x00AAFF,0x0055FF,0x0000FF,0x4E29BC,0x4B3A64,0x18111E,
    0x112A19,0x375E46,0x5FA482,0x00FFAA,0x99FFFF,0x99CCFF,0x9999FF,0x5500FF,0x8864AD,0x533A63,0x1E0F26,
    0x082C0E,0x196728,0x26AC47,0x00FF55,0x99FFCC,0xE6FFFF,0xE6E6FF,0xCC99FF,0xAA00FF,0x9228B5,0x5F1B70,0x29082F,
    0x002D00,0x006E00,0x00AF00,0x00FF00,0x99FF99,0xE6FFE6,0xFFFFFF,0xFFE6FF,0xFF99FF,0xFF00FF,0xB600B6,0x770077,0x320032,
    0x0E2C08,0x286719,0x47AC26,0x55FF00,0xCCFF99,0xFFFFE6,0xFFE6E6,0xFF99CC,0xFF00AA,0xB32790,0x6E1A5D,0x2E0828,
    0x192910,0x465E36,0x81A45F,0xAAFF00,0xFFFF99,0xFFCC99,0xFF9999,0xFF0055,0xA96286,0x613851,0x281020,
    0x202817,0x4E5E36,0x89AB26,0xFFFF00,0xFFAA00,0xFF5500,0xFF0000,0xB4284B,0x623949,0x22141B,
    0x212910,0x566518,0xABAB00,0xAD8B26,0xA78461,0xB34A27,0xBB0000,0x701B2C,0x271017,
    0x242A08,0x6A6A00,0x675819,0x5F4F37,0x614838,0x6F2C1B,0x7B0000,0x2F080F,
    0x2A2A00,0x2B2508,0x292110,0x251D15,0x281810,0x300F09,0x350000,
    0xF8F8F8,0xDDDDDD,0xB2B2B2,0x808080,0x5F5F5F,0x333333,0x1C1C1C,0x080808,
    0xEAEAEA,0xC0C0C0,0x969696,0x777777,0x4D4D4D,0x292929,0x111111,
    0xFFFFFF,0x000000,                            // the two large swatches
};
static Cell g_cell[kCells];
static int g_sel = -1, g_hover = -1;
static bool g_picking;                            // our own pick: keep the clicked swatch marked
static COLORREF g_value, g_back;

// Screens show very dark colors darker than LEDs do, so the outer ring is drawn a little brighter and more
// saturated than it is. Only on screen: picking one still gives the color in the table.
static COLORREF Lifted(COLORREF c) {
    float v[3] = { (float)GetRValue(c), (float)GetGValue(c), (float)GetBValue(c) };
    float hi = max(v[0], max(v[1], v[2])), lo = min(v[0], min(v[1], v[2]));
    if (hi <= lo) return c;
    float sat = 1 - lo / hi, more = 1 - (1 - sat) * 0.75f, bright = min(255.0f, hi * 1.4f);
    for (float& x : v) x = bright * (1 - (1 - x / hi) * more / sat) + 0.5f;
    return RGB((BYTE)v[0], (BYTE)v[1], (BYTE)v[2]);
}

static void BuildCells() {
    const float w = 20, r = w / 1.7320508f, pitch = r * 1.5f, mid = PICKER_W / 2.0f;
    int k = 0;
    auto row = [&](int n, float y) { for (int i = 0; i < n; i++) g_cell[k++] = { mid + (i - (n - 1) / 2.0f) * w, y, r, 0, 0 }; };
    for (int i = 0; i < 13; i++) row(kRowLen[i], r + 4 + i * pitch);
    float grey = r + 4 + 13 * pitch + 14;
    row(8, grey);
    row(7, grey + pitch);
    g_cell[k++] = { 23, grey + pitch / 2, 19, 0, 0 };
    g_cell[k++] = { PICKER_W - 23.0f, grey + pitch / 2, 19, 0, 0 };
    for (int i = 0; i < kCells; i++) g_cell[i].shown = g_cell[i].c = RGB(kColors[i] >> 16, kColors[i] >> 8 & 0xFF, kColors[i] & 0xFF);
    for (int i = 0, k0 = 0; i < 13; k0 += kRowLen[i++])
        for (int j = 0; j < kRowLen[i]; j++)
            if (i == 0 || i == 12 || j == 0 || j == kRowLen[i] - 1) g_cell[k0 + j].shown = Lifted(g_cell[k0 + j].c);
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
        // A black outline around the honeycomb and the greys: larger cells behind the real ones.
        gp::SolidBrush black(gp::Color(255, 0, 0, 0));
        for (int i = 0; i < kCells - 2; i++) { Hexagon(p, g_cell[i], 3); g.FillPolygon(&black, p, 6); }
        for (const Cell& c : g_cell) {
            gp::SolidBrush b(color(c.shown));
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
COLORREF PickerShown(COLORREF c) {
    for (const Cell& cell : g_cell) if (cell.c == c) return cell.shown;
    return c;
}
COLORREF PickerValue() { return g_value; }
bool PickerHover(COLORREF& c) {
    if (g_hover < 0) return false;
    c = g_cell[g_hover].c;
    return true;
}
