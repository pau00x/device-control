#pragma once
// Premultiplied ARGB canvas drawn by hand: enough for text, font icons and rounded rectangles, and it avoids
// loading Direct2D and the graphics driver in a process that is almost always asleep.
#include <windows.h>

#include <string>
#include <vector>

#include "devices.h"

struct Color {
    BYTE r = 0, g = 0, b = 0, a = 255;
};

struct Theme {
    bool dark = true, contrast = false;  // `contrast`: one of the Windows contrast themes, with its colours and no transparencies
    Color text, secondary, disabled;
    Color subtleHover, subtlePressed, edge, edgeRest, divider, body, footer, footerLine, lifted, key;
    Color accent, onAccent, track, knob, window;
    Color alt, altHover, off, trackOff;  // inside of a switch that is off; what is on, and a track, when they cannot be touched
    Color frame, hot, tip, tipLine;
};

// The taskbar and the apps can have different themes.
Theme TaskbarTheme();
Theme AppTheme();

wchar_t Glyph(DeviceKind kind, bool bluetooth);

enum class Font { Caption, Body, BodyStrong, Subtitle, Icon, IconSmall, Key, Mark, IconTiny, Value };

class Canvas {
public:
    Canvas(int width, int height, int dpi);
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    // From here on only this part is touched, with the result of drawing everything; the canvas starts whole.
    void Clip(const RECT& r);
    void Unclip() { clip_ = { 0, 0, width_, height_ }; }
    RECT Narrow(const RECT& r) { const RECT before = clip_; clip_ = Within(r); return before; }  // `Clip` goes back to the returned one

    int Px(float dip) const { return MulDiv((int)(dip * 100), dpi_, 9600); }
    void Clear(Color c);
    void Disc(float cx, float cy, float radius, Color fill);  // in real pixels, so that it can grow little by little
    void RoundRect(const RECT& r, float radius, Color fill);
    void Stroke(const RECT& r, float radius, Color fill, Color stroke, float width = 1);
    void Shadow(const RECT& r, float radius, float blur, Color c);
    void Copy(const Canvas& from, int height);  // if it is shorter, removes rows from the middle
    // A rounded panel: `content` over the `back` background (same width, opaque). If `height` is not that of the
    // content, its last `foot` rows still stick to the bottom.
    void Panel(const Canvas& content, int left, int top, int height, int foot, const DWORD* back, int backHeight, int backTop,
               float radius, Color border, int thick = 1);
    // The edge of the taskbar buttons: `tip` on one side, the upper one or the one `below`, and `rest` around.
    void Edge(const RECT& r, float radius, Color tip, Color rest, bool below);
    // Single-line text, vertically centred; `align` is DT_LEFT, DT_CENTER or DT_RIGHT.
    void Text(const std::wstring& s, Font font, const RECT& r, Color c, UINT align = DT_LEFT);
    void Icon(wchar_t glyph, const RECT& r, Color c, Font font = Font::Icon);
    // The gear and the refresh arrow, rotatable: the outline is filled, without the pixel snapping of the font, so that
    // they look the same at rest and in motion.
    void Spin(wchar_t glyph, const RECT& r, Color c, double degrees);
    static void Forget();  // frees the cached texts
    static int Measure(const std::wstring& s, Font font, int dpi);

    std::vector<DWORD> Straight() const;  // the pixels with non-premultiplied alpha
    HICON ToIcon() const;  // destroyed by the caller

    HDC dc() const { return dc_; }
    int width() const { return width_; }
    int height() const { return height_; }

private:
    void Blend(int x, int y, Color c, int coverage);
    RECT Within(const RECT& r) const;  // the part of `r` that can be touched
    int width_, height_, dpi_;
    RECT clip_;
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr;
    DWORD* pixels_ = nullptr;
};
