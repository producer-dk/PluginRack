// dk hardware look for the main window (same family as dk MASTER and the macOS app's RackTheme.swift):
// brushed blue anodised face, darker modules with screws, raised name plaques, brass accents.
// Shapes are drawn with GDI+ (anti-aliased); text with GDI so Korean gets font linking.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>

namespace theme {

constexpr COLORREF rgb(unsigned v) { return RGB((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff); }
constexpr COLORREF kInk = rgb(0xf4ead6), kInkDim = rgb(0xb9c9e2), kBrass = rgb(0xe3b46c), kBrassHi = rgb(0xffe7b8),
                   kLogoBlue = rgb(0x7cc8f8), kWell = rgb(0x071630), kLedOn = rgb(0x6dff9b), kLedWarn = rgb(0xffb347),
                   kLedError = rgb(0xff5a4f), kLedIdle = rgb(0x6b7d99), kListBg = rgb(0x0b2147);

void startup();
void shutdown();

/// Areas the background paints (client coordinates, pixels).
struct FaceLayout {
    RECT top{};        // control band at the top (divider under it)
    RECT chain{};      // "Plug-in Chain" module
    RECT output{};     // "Output" module
    RECT footer{};     // wordmark band
    int plaqueH = 32;  // scaled
    int scale96 = 96;  // DPI
    std::wstring chainHint;
    std::wstring version;    // small "v1.1.3" after the social icons
    std::wstring updateText; // brass pill after the version ("Update 1.1.4", "Downloading 40%"); empty = none
    RECT youtube{};    // filled in by paintFace: hit areas
    RECT instagram{};
    RECT brand{};
    RECT update{};     // the update pill (empty when none)
};

/// Renders the whole static face (gradient, brushing, modules, plaques, screws, footer) into `dc`.
void paintFace(HDC dc, int w, int h, FaceLayout &l, HFONT plaqueFont, HFONT smallFont, HFONT logoFont, HFONT bodyFont);

/// Hardware push button. lit: brass outline (active toggle). filled: brass face (BYPASS engaged).
void drawButton(HDC dc, const RECT &r, const wchar_t *text, HFONT font, bool lit, bool filled, bool pressed, int dpi);
/// Dashed "+ 플러그인 추가" area.
void drawAddButton(HDC dc, const RECT &r, const wchar_t *text, HFONT font, bool hot, int dpi);
/// Plugin row card (without its text).
void drawRowCard(HDC dc, const RECT &r, bool selected, bool dropMarker, int dpi);
void drawBrassBadge(HDC dc, const RECT &r, const wchar_t *text, HFONT font, bool dim);
void drawLed(HDC dc, int cx, int cy, int d, COLORREF c, bool lit);
/// Outlined format tag (VST3).
void drawTag(HDC dc, const RECT &r, const wchar_t *text, HFONT font, bool dim, int dpi);
/// Recessed dark field.
void drawWell(HDC dc, const RECT &r, int dpi);
/// Master gain knob; db in [lo, hi], 0 dB points straight up.
void drawKnob(HDC dc, const RECT &r, float db, float lo, float hi, bool focused);
/// Vertical IN/OUT meters (peaks: in L, in R, out L, out R, linear) with a dBFS scale, inside a well.
void drawMeters(HDC dc, const RECT &r, const float peaks[4], HFONT font, int dpi);
/// Small up / down / remove glyphs.
enum class Glyph { Up, Down, Close };
void drawGlyph(HDC dc, const RECT &r, Glyph g, COLORREF c, int dpi);

} // namespace theme
