#include "theme.h"

#include <algorithm>
#include <cmath>
namespace Gdiplus {
using std::max;
using std::min;
} // gdiplus.h uses unqualified min/max, which NOMINMAX removes
#include <gdiplus.h>

using namespace Gdiplus;

namespace theme {
namespace {

ULONG_PTR gToken = 0;

Color C(unsigned rgbv, BYTE a = 255) { return Color(a, (rgbv >> 16) & 0xff, (rgbv >> 8) & 0xff, rgbv & 0xff); }
Color C(COLORREF c, BYTE a, int) { return Color(a, GetRValue(c), GetGValue(c), GetBValue(c)); }

const unsigned kFace[4] = {0x2a69b8, 0x1a4c92, 0x10346b, 0x0a2350};
const unsigned kEdge = 0x061a3d, kPlaqueTop = 0x4f86c8, kPlaqueBottom = 0x1d4580, kRowTop = 0x1a3e74, kRowBottom = 0x0d244a,
               kButtonTop = 0x2c4d7c, kButtonBottom = 0x142a4c, kBrassV = 0xe3b46c, kBrassHiV = 0xffe7b8, kBrassLoV = 0x8a5a2a;

float sc(float v, int dpi) { return v * dpi / 96.0f; }

void roundRect(GraphicsPath &p, RectF r, float rad) {
    float d = std::min(rad * 2, std::min(r.Width, r.Height));
    if (d <= 0) { p.AddRectangle(r); return; }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}

RectF F(const RECT &r) { return RectF((REAL)r.left, (REAL)r.top, (REAL)(r.right - r.left), (REAL)(r.bottom - r.top)); }

struct G {
    Graphics g;
    explicit G(HDC dc) : g(dc) {
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(PixelOffsetModeHalf);
    }
};

/// Raised hardware surface: vertical gradient, dark edge, a faint highlight along the top edge.
void raised(Graphics &g, RectF r, float rad, Color top, Color bottom, Color edge, BYTE hilite, float edgeW = 1) {
    GraphicsPath p;
    roundRect(p, r, rad);
    LinearGradientBrush b(PointF(0, r.Y - 1), PointF(0, r.Y + r.Height + 1), top, bottom);
    g.FillPath(&b, &p);
    if (hilite) {
        GraphicsPath hp;
        RectF hr(r.X + 1, r.Y + 1, r.Width - 2, r.Height - 2);
        roundRect(hp, hr, std::max(0.f, rad - 1));
        LinearGradientBrush hb(PointF(0, hr.Y), PointF(0, hr.Y + hr.Height / 2 + 1), Color(hilite, 255, 255, 255), Color(0, 255, 255, 255));
        Pen hpen(&hb, 1);
        g.DrawPath(&hpen, &hp);
    }
    Pen pen(edge, edgeW);
    g.DrawPath(&pen, &p);
}

void text(HDC dc, const std::wstring &s, RECT r, HFONT f, COLORREF c, UINT fmt) {
    HGDIOBJ old = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    DrawTextW(dc, s.c_str(), -1, &r, fmt | DT_NOPREFIX);
    SelectObject(dc, old);
}

int textWidth(HDC dc, const std::wstring &s, HFONT f) {
    HGDIOBJ old = SelectObject(dc, f);
    SIZE sz{};
    GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &sz);
    SelectObject(dc, old);
    return sz.cx;
}

void screw(Graphics &g, float cx, float cy, float d) {
    RectF r(cx - d / 2, cy - d / 2, d, d);
    GraphicsPath p;
    p.AddEllipse(r);
    PathGradientBrush b(&p);
    b.SetCenterPoint(PointF(cx - d * 0.15f, cy - d * 0.15f));
    b.SetCenterColor(C(0xdfe9f7));
    Color surround[] = {C(0x2b3a55)};
    int n = 1;
    b.SetSurroundColors(surround, &n);
    SolidBrush shadow(Color(150, 0, 0, 0));
    g.FillEllipse(&shadow, r.X, r.Y + 1, r.Width, r.Height);
    g.FillPath(&b, &p);
}

void module(Graphics &g, const RECT &rc, int dpi) {
    RectF r = F(rc);
    GraphicsPath p;
    roundRect(p, r, sc(10, dpi));
    SolidBrush fill(C(0x061634, 140));
    g.FillPath(&fill, &p);
    Pen inner(Color(60, 0, 0, 0), 1);
    g.DrawPath(&inner, &p);
    Pen edge(C(0x8cbeff, 72), 1);
    g.DrawPath(&edge, &p);
    float d = sc(9, dpi), o = sc(13, dpi);
    screw(g, r.X + o, r.Y + o, d);
    screw(g, r.X + r.Width - o, r.Y + o, d);
}

RECT plaqueRect(const RECT &mod, int dpi, int h) {
    int inset = (int)sc(30, dpi), top = (int)sc(12, dpi);
    return RECT{mod.left + inset, mod.top + top, mod.right - inset, mod.top + top + h};
}

} // namespace

void startup() {
    GdiplusStartupInput in;
    GdiplusStartup(&gToken, &in, nullptr);
}

void shutdown() {
    if (gToken) GdiplusShutdown(gToken);
    gToken = 0;
}

void paintFace(HDC dc, int w, int h, FaceLayout &l, HFONT plaqueFont, HFONT smallFont, HFONT logoFont, HFONT bodyFont) {
    int dpi = l.scale96;
    {
        G gg(dc);
        Graphics &g = gg.g;
        // anodised face: diagonal gradient
        // corner to corner, so every pixel projects inside the gradient (GDI+ tiles it beyond the end points)
        LinearGradientBrush face(PointF(-1, -1), PointF((REAL)w + 1, (REAL)h + 1), C(kFace[0]), C(kFace[3]));
        Color cols[] = {C(kFace[0]), C(kFace[1]), C(kFace[2]), C(kFace[3])};
        REAL pos[] = {0, 0.3f, 0.68f, 1};
        face.SetInterpolationColors(cols, pos, 4);
        g.FillRectangle(&face, 0, 0, w, h);
        // brushing
        g.SetSmoothingMode(SmoothingModeNone);
        SolidBrush light(Color(6, 255, 255, 255)), dark(Color(8, 0, 0, 0));
        for (int x = 0; x < w; x += 3) {
            g.FillRectangle(&light, x, 0, 1, h);
            g.FillRectangle(&dark, x + 1, 0, 2, h);
        }
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        // sheen from the top left
        GraphicsPath sheen;
        float rw = w * 1.2f, rh = h * 1.4f;
        sheen.AddEllipse(w * 0.2f - rw / 2, -rh / 2, rw, rh);
        PathGradientBrush sb(&sheen);
        sb.SetCenterColor(Color(40, 255, 255, 255));
        Color clear[] = {Color(0, 255, 255, 255)};
        int n = 1;
        sb.SetSurroundColors(clear, &n);
        g.FillPath(&sb, &sheen);
        // dividers under the top band and over the footer
        Pen shadow(Color(90, 0, 0, 0), 1), hi(Color(30, 255, 255, 255), 1);
        g.DrawLine(&shadow, 0.f, (REAL)l.top.bottom, (REAL)w, (REAL)l.top.bottom);
        g.DrawLine(&hi, 0.f, (REAL)l.top.bottom + 1, (REAL)w, (REAL)l.top.bottom + 1);
        g.DrawLine(&shadow, 0.f, (REAL)l.footer.top, (REAL)w, (REAL)l.footer.top);
        g.DrawLine(&hi, 0.f, (REAL)l.footer.top + 1, (REAL)w, (REAL)l.footer.top + 1);
        // modules + plaques
        for (const RECT *m : {&l.chain, &l.output}) {
            if (m->right <= m->left) continue;
            module(g, *m, dpi);
            RECT pr = plaqueRect(*m, dpi, l.plaqueH);
            raised(g, F(pr), sc(6, dpi), C(kPlaqueTop), C(kPlaqueBottom), C(kEdge), 85);
        }
        // YouTube button in the footer (position depends on the wordmark width, computed below)
    }
    // wordmark, credit and plaque titles (GDI text)
    int m = (int)sc(22, dpi);
    RECT pr = plaqueRect(l.chain, dpi, l.plaqueH);
    RECT tr = pr;
    tr.left += (int)sc(12, dpi);
    tr.right -= (int)sc(12, dpi);
    text(dc, L"Plug-in Chain", tr, plaqueFont, kBrassHi, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    if (!l.chainHint.empty() && tr.right - tr.left > textWidth(dc, L"Plug-in Chain", plaqueFont) + textWidth(dc, l.chainHint, smallFont) + 20)
        text(dc, l.chainHint, tr, smallFont, kInkDim, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
    RECT op = plaqueRect(l.output, dpi, l.plaqueH);
    text(dc, L"Output", op, plaqueFont, kBrassHi, DT_SINGLELINE | DT_VCENTER | DT_CENTER);

    int dkW = textWidth(dc, L"dk ", logoFont), prW = textWidth(dc, L"PLUG-IN-RACK", logoFont);
    RECT f = l.footer;
    RECT a{m, f.top, m + dkW + 2, f.bottom};
    text(dc, L"dk ", a, logoFont, kInk, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    RECT b{m + dkW, f.top, m + dkW + prW + 4, f.bottom};
    text(dc, L"PLUG-IN-RACK", b, logoFont, kLogoBlue, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    l.brand = RECT{m, f.top + (int)sc(8, dpi), m + dkW + prW, f.bottom - (int)sc(8, dpi)};
    int yw = (int)sc(26, dpi), yh = (int)sc(18, dpi);
    int yx = m + dkW + prW + (int)sc(14, dpi), yy = (f.top + f.bottom - yh) / 2;
    l.youtube = RECT{yx, yy, yx + yw, yy + yh};
    {
        G gg(dc);
        GraphicsPath p;
        roundRect(p, F(l.youtube), sc(4, dpi));
        SolidBrush red(C(0xff2a2a));
        gg.g.FillPath(&red, &p);
        PointF tri[3] = {PointF(yx + yw * 0.40f, yy + yh * 0.28f), PointF(yx + yw * 0.40f, yy + yh * 0.72f),
                         PointF(yx + yw * 0.68f, yy + yh * 0.5f)};
        SolidBrush white(Color(255, 255, 255, 255));
        gg.g.FillPolygon(&white, tri, 3);
        // Instagram: warm gradient tile with the camera outline
        int is = (int)sc(19, dpi), ix = l.youtube.right + (int)sc(10, dpi), iy = (f.top + f.bottom - is) / 2;
        l.instagram = RECT{ix, iy, ix + is, iy + is};
        RectF ir = F(l.instagram);
        GraphicsPath ip;
        roundRect(ip, ir, sc(5, dpi));
        LinearGradientBrush ib(PointF(ir.X, ir.Y + ir.Height + 1), PointF(ir.X + ir.Width + 1, ir.Y), C(0xfeda75), C(0x4f5bd5));
        Color icols[] = {C(0xfeda75), C(0xfa7e1e), C(0xd62976), C(0x962fbf), C(0x4f5bd5)};
        REAL ipos[] = {0, 0.25f, 0.5f, 0.75f, 1};
        ib.SetInterpolationColors(icols, ipos, 5);
        gg.g.FillPath(&ib, &ip);
        Pen wp(Color(255, 255, 255, 255), sc(1.5f, dpi));
        float cx = ir.X + ir.Width / 2, cy = ir.Y + ir.Height / 2, body = sc(12, dpi), lens = sc(5.5f, dpi);
        GraphicsPath cam;
        roundRect(cam, RectF(cx - body / 2, cy - body / 2, body, body), sc(3.5f, dpi));
        gg.g.DrawPath(&wp, &cam);
        gg.g.DrawEllipse(&wp, cx - lens / 2, cy - lens / 2, lens, lens);
        float dot = sc(1.8f, dpi);
        gg.g.FillEllipse(&white, cx + sc(3.4f, dpi) - dot / 2, cy - sc(3.4f, dpi) - dot / 2, dot, dot);
    }
    // version, then the update pill
    l.update = RECT{};
    int vx = l.instagram.right + (int)sc(14, dpi);
    if (!l.version.empty()) {
        RECT vr{vx, f.top, vx + textWidth(dc, l.version, smallFont) + 2, f.bottom};
        text(dc, l.version, vr, smallFont, kInkDim, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        vx = vr.right + (int)sc(10, dpi);
    }
    if (!l.updateText.empty()) {
        int uw = textWidth(dc, l.updateText, smallFont) + (int)sc(20, dpi), uh = (int)sc(20, dpi);
        l.update = RECT{vx, (f.top + f.bottom - uh) / 2, vx + uw, (f.top + f.bottom - uh) / 2 + uh};
        {
            G gg(dc);
            GraphicsPath p;
            RectF ur = F(l.update);
            ur.Inflate(-0.5f, -0.5f);
            roundRect(p, ur, ur.Height / 2);
            LinearGradientBrush fill(PointF(ur.X, ur.Y), PointF(ur.X, ur.Y + ur.Height + 1), C(0xffe7b8), C(0xc58a43));
            gg.g.FillPath(&fill, &p);
            Pen edge(C(0x8a5a2a), 1);
            gg.g.DrawPath(&edge, &p);
        }
        text(dc, l.updateText, l.update, smallFont, rgb(0x2a1a08), DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    }
    int cw = textWidth(dc, L"Producer dk", plaqueFont);
    RECT c1{f.left, f.top, f.right - m - cw - (int)sc(4, dpi), f.bottom};
    text(dc, L"Produced by", c1, bodyFont, kInkDim, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
    RECT c2{f.left, f.top, f.right - m, f.bottom};
    text(dc, L"Producer dk", c2, plaqueFont, kBrassHi, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);
}

void drawButton(HDC dc, const RECT &r, const wchar_t *label, HFONT font, bool lit, bool filled, bool pressed, int dpi) {
    {
        G gg(dc);
        RectF rf = F(r);
        rf.Inflate(-0.5f, -0.5f);
        SolidBrush shadow(Color(110, 0, 0, 0));
        GraphicsPath sp;
        roundRect(sp, RectF(rf.X, rf.Y + 1, rf.Width, rf.Height), sc(7, dpi));
        gg.g.FillPath(&shadow, &sp);
        Color top = filled ? C(kBrassHiV) : C(kButtonTop), bottom = filled ? C(kBrassV) : C(kButtonBottom);
        if (pressed) { top = filled ? C(kBrassV) : C(0x223f68); bottom = filled ? C(0xc89850) : C(0x10233f); }
        raised(gg.g, rf, sc(7, dpi), top, bottom, lit && !filled ? C(kBrassV) : C(kEdge), 46, lit && !filled ? 1.2f : 1);
    }
    COLORREF c = filled ? rgb(0x2a1a06) : (lit ? kBrassHi : kInk);
    text(dc, label, r, font, c, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
}

void drawAddButton(HDC dc, const RECT &r, const wchar_t *label, HFONT font, bool hot, int dpi) {
    {
        G gg(dc);
        RectF rf = F(r);
        rf.Inflate(-1, -1);
        GraphicsPath p;
        roundRect(p, rf, sc(8, dpi));
        if (hot) { SolidBrush h(Color(30, 255, 255, 255)); gg.g.FillPath(&h, &p); }
        Pen pen(C(0xb9c9e2, 100), 1);
        REAL dash[] = {4, 3};
        pen.SetDashPattern(dash, 2);
        gg.g.DrawPath(&pen, &p);
    }
    int plusW = (int)sc(22, dpi);
    int tw = textWidth(dc, label, font);
    int x = (r.left + r.right - (plusW + tw)) / 2;
    RECT pr{x, r.top, x + plusW, r.bottom};
    text(dc, L"+", pr, font, kBrass, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    RECT tr{x + plusW, r.top, r.right, r.bottom};
    text(dc, label, tr, font, kInkDim, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
}

void drawRowCard(HDC dc, const RECT &r, bool selected, bool dropMarker, int dpi) {
    G gg(dc);
    RectF rf = F(r);
    rf.Inflate(-0.5f, -0.5f);
    SolidBrush shadow(Color(110, 0, 0, 0));
    GraphicsPath sp;
    roundRect(sp, RectF(rf.X, rf.Y + 1, rf.Width, rf.Height), sc(8, dpi));
    gg.g.FillPath(&shadow, &sp);
    raised(gg.g, rf, sc(8, dpi), C(kRowTop, 235), C(kRowBottom, 235), selected ? C(0x8cbeff, 200) : C(kEdge), 36);
    if (dropMarker) {
        SolidBrush b(C(kBrassV));
        gg.g.FillRectangle(&b, rf.X + sc(6, dpi), rf.Y - sc(5, dpi), rf.Width - sc(12, dpi), sc(3, dpi));
    }
}

void drawBrassBadge(HDC dc, const RECT &r, const wchar_t *label, HFONT font, bool dim) {
    {
        G gg(dc);
        RectF rf = F(r);
        SolidBrush shadow(Color(150, 0, 0, 0));
        gg.g.FillEllipse(&shadow, rf.X, rf.Y + 1, rf.Width, rf.Height);
        GraphicsPath p;
        p.AddEllipse(rf);
        PathGradientBrush b(&p);
        b.SetCenterPoint(PointF(rf.X + rf.Width * 0.35f, rf.Y + rf.Height * 0.3f));
        b.SetCenterColor(dim ? C(0xd9d2c4) : C(kBrassHiV));
        Color s[] = {dim ? C(0x6f6a62) : C(kBrassLoV)};
        int n = 1;
        b.SetSurroundColors(s, &n);
        gg.g.FillPath(&b, &p);
    }
    text(dc, label, r, font, rgb(0x2a1a06), DT_SINGLELINE | DT_VCENTER | DT_CENTER);
}

void drawLed(HDC dc, int cx, int cy, int d, COLORREF c, bool lit) {
    G gg(dc);
    if (lit) {
        SolidBrush glow(C(c, 70, 0));
        gg.g.FillEllipse(&glow, cx - d * 0.9f, cy - d * 0.9f, d * 1.8f, d * 1.8f);
    }
    SolidBrush b(C(c, 255, 0));
    gg.g.FillEllipse(&b, cx - d / 2.f, cy - d / 2.f, (REAL)d, (REAL)d);
}

void drawTag(HDC dc, const RECT &r, const wchar_t *label, HFONT font, bool dim, int dpi) {
    COLORREF c = dim ? rgb(0x8a7a5e) : kBrass;
    {
        G gg(dc);
        RectF rf = F(r);
        rf.Inflate(-0.5f, -0.5f);
        GraphicsPath p;
        roundRect(p, rf, sc(3, dpi));
        Pen pen(C(c, 255, 0), 1);
        gg.g.DrawPath(&pen, &p);
    }
    text(dc, label, r, font, c, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
}

void drawWell(HDC dc, const RECT &r, int dpi) {
    G gg(dc);
    RectF rf = F(r);
    GraphicsPath p;
    roundRect(p, rf, sc(7, dpi));
    SolidBrush b(C(0x071630));
    gg.g.FillPath(&b, &p);
    Pen in(Color(130, 0, 0, 0), 1);
    gg.g.DrawPath(&in, &p);
    Pen hi(Color(26, 255, 255, 255), 1);
    gg.g.DrawLine(&hi, rf.X + sc(6, dpi), rf.Y + rf.Height + 0.5f, rf.X + rf.Width - sc(6, dpi), rf.Y + rf.Height + 0.5f);
}

void drawKnob(HDC dc, const RECT &r, float db, float lo, float hi, bool focused) {
    G gg(dc);
    Graphics &g = gg.g;
    float d = (float)std::min(r.right - r.left, r.bottom - r.top) - 8;
    float cx = (r.left + r.right) / 2.f, cy = (r.top + r.bottom) / 2.f;
    RectF outer(cx - d / 2, cy - d / 2, d, d);
    SolidBrush shadow(Color(150, 0, 0, 0));
    g.FillEllipse(&shadow, outer.X, outer.Y + 3, outer.Width, outer.Height);
    Pen ring(Color(150, 4, 14, 34), 4);
    g.DrawEllipse(&ring, outer.X - 2, outer.Y - 2, outer.Width + 4, outer.Height + 4);
    // brass skirt: light from the top left
    LinearGradientBrush brass(PointF(outer.X, outer.Y), PointF(outer.X + outer.Width, outer.Y + outer.Height), C(kBrassHiV), C(kBrassLoV));
    Color cols[] = {C(kBrassHiV), C(kBrassV), C(kBrassLoV), C(kBrassV)};
    REAL pos[] = {0, 0.35f, 0.75f, 1};
    brass.SetInterpolationColors(cols, pos, 4);
    g.FillEllipse(&brass, outer);
    if (focused) { Pen f(C(kBrassHiV, 200), 1.5f); g.DrawEllipse(&f, outer.X - 5, outer.Y - 5, outer.Width + 10, outer.Height + 10); }
    float inset = d * 0.115f;
    RectF cap(outer.X + inset, outer.Y + inset, outer.Width - 2 * inset, outer.Height - 2 * inset);
    GraphicsPath cp;
    cp.AddEllipse(cap);
    PathGradientBrush cb(&cp);
    cb.SetCenterPoint(PointF(cap.X + cap.Width * 0.35f, cap.Y + cap.Height * 0.3f));
    cb.SetCenterColor(C(0x5a6b86));
    Color s[] = {C(0x1b2436)};
    int n = 1;
    cb.SetSurroundColors(s, &n);
    g.FillPath(&cb, &cp);
    float a;
    if (db >= 0) a = hi > 0 ? 135 * db / hi : 0;
    else a = lo < 0 ? -135 * db / lo : 0;
    float rad = (a - 90) * 3.14159265f / 180;
    float r0 = d * 0.16f, r1 = d * 0.38f;
    Pen ptr(C(0xf4ead6), std::max(2.5f, d * 0.04f));
    ptr.SetStartCap(LineCapRound);
    ptr.SetEndCap(LineCapRound);
    g.DrawLine(&ptr, cx + r0 * std::cos(rad), cy + r0 * std::sin(rad), cx + r1 * std::cos(rad), cy + r1 * std::sin(rad));
}

void drawMeters(HDC dc, const RECT &r, const float peaks[4], HFONT font, int dpi) {
    drawWell(dc, r, dpi);
    const float floorDb = -48;
    int padX = (int)sc(14, dpi), padT = (int)sc(14, dpi), labelH = (int)sc(18, dpi), barW = (int)sc(8, dpi), gap = (int)sc(4, dpi),
        pairGap = (int)sc(12, dpi);
    RECT bars{r.left + padX, r.top + padT, 0, r.bottom - padT - labelH};
    int barH = bars.bottom - bars.top;
    if (barH <= 0) return;
    const wchar_t *labels[2] = {L"IN", L"OUT"};
    int x = bars.left;
    {
        G gg(dc);
        for (int pair = 0; pair < 2; ++pair) {
            for (int ch = 0; ch < 2; ++ch) {
                RectF tr((REAL)x, (REAL)bars.top, (REAL)barW, (REAL)barH);
                GraphicsPath tp;
                roundRect(tp, tr, 2.5f);
                SolidBrush track(C(0x0c1e3d));
                gg.g.FillPath(&track, &tp);
                float v = peaks[pair * 2 + ch];
                float db = v > 0 ? 20 * std::log10(v) : -120;
                float frac = std::clamp((db - floorDb) / -floorDb, 0.f, 1.f);
                if (frac > 0) {
                    LinearGradientBrush fill(PointF(0, (REAL)bars.bottom + 1), PointF(0, (REAL)bars.top - 1), C(0x3fd0ff), C(0xff7a6a));
                    Color cols[] = {C(0x3fd0ff), C(0x7fe3ff), C(kBrassHiV), C(0xff7a6a)};
                    REAL pos[] = {0, 0.7f, 0.88f, 1};
                    fill.SetInterpolationColors(cols, pos, 4);
                    Region clip(&tp);
                    gg.g.SetClip(&clip);
                    gg.g.FillRectangle(&fill, tr.X, tr.Y + tr.Height * (1 - frac), tr.Width, tr.Height * frac);
                    gg.g.ResetClip();
                }
                x += barW + (ch == 0 ? gap : 0);
            }
            x += pairGap;
        }
    }
    // labels under each pair, scale on the right
    x = bars.left;
    for (int pair = 0; pair < 2; ++pair) {
        int pw = barW * 2 + gap;
        RECT lr{x - (int)sc(8, dpi), bars.bottom + (int)sc(4, dpi), x + pw + (int)sc(8, dpi), r.bottom - (int)sc(6, dpi)};
        text(dc, labels[pair], lr, font, kInkDim, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        x += pw + pairGap;
    }
    int sx = x - pairGap + (int)sc(10, dpi);
    for (int i = 0; i <= 4; ++i) {
        int db = -12 * i;
        int y = bars.top + barH * i / 4;
        RECT lr{sx, y - (int)sc(8, dpi), r.right - (int)sc(4, dpi), y + (int)sc(8, dpi)};
        wchar_t b[8];
        if (db == 0) wcscpy(b, L"0");
        else swprintf(b, 8, L"\x2212%d", -db);
        text(dc, b, lr, font, kInkDim, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    }
}

void drawGlyph(HDC dc, const RECT &r, Glyph gl, COLORREF c, int dpi) {
    G gg(dc);
    float cx = (r.left + r.right) / 2.f, cy = (r.top + r.bottom) / 2.f, s = sc(5, dpi);
    Pen p(C(c, 255, 0), sc(2, dpi) * 0.9f);
    p.SetStartCap(LineCapRound);
    p.SetEndCap(LineCapRound);
    p.SetLineJoin(LineJoinRound);
    if (gl == Glyph::Close) {
        gg.g.DrawLine(&p, cx - s, cy - s, cx + s, cy + s);
        gg.g.DrawLine(&p, cx - s, cy + s, cx + s, cy - s);
        return;
    }
    float dir = gl == Glyph::Up ? -1.f : 1.f;
    PointF pts[3] = {PointF(cx - s, cy - dir * s * 0.5f), PointF(cx, cy + dir * s * 0.5f), PointF(cx + s, cy - dir * s * 0.5f)};
    gg.g.DrawLines(&p, pts, 3);
}

} // namespace theme
