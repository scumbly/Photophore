// SPDX-License-Identifier: GPL-2.0-or-later
// Build tool: renders the anglerfish into res/photophore.ico ("build.cmd icon").
#include "angler.h"
#include <stdio.h>
#include <vector>

static std::vector<BYTE> Png(int px) {
    gp::Bitmap bmp(px, px, PixelFormat32bppARGB);
    gp::Graphics g(&bmp);
    gp::LinearGradientBrush b(gp::PointF(16, -1), gp::PointF(16, 32), gp::Color(255, 255, 154, 77), gp::Color(255, 178, 34, 34));
    const gp::Color c[] = { { 255, 255, 154, 77 }, { 255, 226, 98, 66 }, { 255, 182, 40, 38 } };   // orange, terracotta, red
    const gp::REAL at[] = { 0, 0.5f, 1 };
    b.SetInterpolationColors(c, at, 3);
    DrawAngler(g, 0, 0, (float)px, b);
    const CLSID png = { 0x557CF406, 0x1A04, 0x11D3, { 0x9A, 0x73, 0x00, 0x00, 0xF8, 0x1E, 0xF3, 0x2E } };
    IStream* s = nullptr;
    CreateStreamOnHGlobal(nullptr, TRUE, &s);
    bmp.Save(s, &png);
    STATSTG st;
    s->Stat(&st, STATFLAG_NONAME);
    std::vector<BYTE> out(st.cbSize.LowPart);
    s->Seek({}, STREAM_SEEK_SET, nullptr);
    s->Read(out.data(), (ULONG)out.size(), nullptr);
    s->Release();
    return out;
}

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    GdiPlus gpInit;
    const int sizes[] = { 16, 20, 24, 32, 40, 48, 64, 128, 256 };
    std::vector<std::vector<BYTE>> img;
    for (int n : sizes) img.push_back(Png(n));
    FILE* f = nullptr;
    if (fopen_s(&f, argv[1], "wb")) return 1;
    const WORD head[] = { 0, 1, (WORD)img.size() };
    fwrite(head, sizeof head, 1, f);
    DWORD off = 6 + 16 * (DWORD)img.size();
    for (size_t i = 0; i < img.size(); i++) {
        const BYTE dim[4] = { (BYTE)sizes[i], (BYTE)sizes[i], 0, 0 };   // 256 is stored as 0
        const WORD fmt[2] = { 1, 32 };
        const DWORD loc[2] = { (DWORD)img[i].size(), off };
        fwrite(dim, 4, 1, f); fwrite(fmt, 4, 1, f); fwrite(loc, 8, 1, f);
        off += loc[0];
    }
    for (auto& p : img) fwrite(p.data(), p.size(), 1, f);
    fclose(f);
    return 0;
}
