#include "canvas.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iterator>
#include <map>
#include <tuple>
#include <vector>

#include "glyphs.h"

namespace {

constexpr const wchar_t* kPersonalize = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

bool Light(const wchar_t* value) {
    DWORD on = 1, size = sizeof(on);
    RegGetValueW(HKEY_CURRENT_USER, kPersonalize, value, RRF_RT_REG_DWORD, nullptr, &on, &size);
    return on != 0;
}

// Windows accent colour in the shade the controls of each theme use.
Color Accent(bool dark) {
    BYTE palette[32];
    DWORD size = sizeof(palette);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"AccentPalette",
                     RRF_RT_REG_BINARY, nullptr, palette, &size) == ERROR_SUCCESS && size == sizeof(palette)) {
        const BYTE* p = palette + (dark ? 1 : 4) * 4;
        return { p[0], p[1], p[2] };
    }
    return dark ? Color{ 96, 205, 255 } : Color{ 0, 95, 184 };
}

bool Contrast() {
    HIGHCONTRASTW now{ sizeof(now) };
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(now), &now, 0) && (now.dwFlags & HCF_HIGHCONTRASTON);
}

Color System(int index) {
    const COLORREF c = GetSysColor(index);
    return { GetRValue(c), GetGValue(c), GetBValue(c) };
}

// The colours of WinUI, by their names there. `bar`: on the taskbar, where the light theme highlights with white.
Theme Make(bool dark, bool bar) {
    Theme t;
    if (Contrast()) {
        t.contrast = true;
        t.window = t.knob = t.lifted = System(COLOR_WINDOW);
        t.dark = t.window.r * 299 + t.window.g * 587 + t.window.b * 114 < 128000;
        t.text = t.secondary = t.divider = t.footerLine = t.key = System(COLOR_WINDOWTEXT), t.track = System(COLOR_BTNTEXT);
        t.disabled = System(COLOR_GRAYTEXT);
        t.accent = System(COLOR_HIGHLIGHT), t.onAccent = System(COLOR_HIGHLIGHTTEXT), t.hot = System(COLOR_HOTLIGHT);
        t.frame = t.tipLine = t.text, t.tip = t.window, t.off = t.trackOff = t.disabled, t.alt = t.altHover = t.window;
        t.body = t.footer = t.edge = t.edgeRest = t.subtleHover = t.subtlePressed = { 0, 0, 0, 0 };
        return t;
    }
    t.dark = dark;
    t.accent = Accent(dark);
    t.frame = { 117, 117, 117, 102 };
    if (dark) {
        t.text = { 255, 255, 255 }, t.secondary = { 255, 255, 255, 200 }, t.disabled = { 255, 255, 255, 135 };
        // Measured on the quick settings panel: background 2B2B2B, footer 222222, footer line 1F1F1F.
        t.body = { 255, 255, 255, 9 }, t.footer = { 0, 0, 0, 0 }, t.footerLine = { 0, 0, 0, 25 }, t.lifted = { 56, 56, 56 };
        t.edge = { 255, 255, 255, 24 }, t.edgeRest = { 255, 255, 255, 15 }, t.subtleHover = { 255, 255, 255, 15 }, t.subtlePressed = { 255, 255, 255, 10 }, t.divider = { 255, 255, 255, 21 };
        t.key = { 255, 255, 255, 24 }, t.tip = { 46, 46, 46 }, t.tipLine = { 0, 0, 0, 54 };
        t.onAccent = { 0, 0, 0 }, t.track = { 255, 255, 255, 139 }, t.knob = { 69, 69, 69 };
        t.alt = { 0, 0, 0, 25 }, t.altHover = { 255, 255, 255, 11 }, t.off = { 255, 255, 255, 40 }, t.trackOff = { 255, 255, 255, 63 };
    } else {
        t.text = { 0, 0, 0, 228 }, t.secondary = { 0, 0, 0, 158 }, t.disabled = { 0, 0, 0, 114 };
        t.body = { 255, 255, 255, 64 }, t.footer = { 0, 0, 0, 0 }, t.footerLine = { 0, 0, 0, 15 }, t.lifted = { 251, 251, 251 };
        t.edge = { 0, 0, 0, 13 }, t.edgeRest = { 0, 0, 0, 5 }, t.divider = { 0, 0, 0, 15 };
        t.subtleHover = bar ? Color{ 255, 255, 255, 128 } : Color{ 0, 0, 0, 9 }, t.subtlePressed = bar ? Color{ 255, 255, 255, 80 } : Color{ 0, 0, 0, 6 };
        t.key = { 0, 0, 0, 41 }, t.tip = { 249, 249, 249 }, t.tipLine = { 0, 0, 0, 18 };
        t.onAccent = { 255, 255, 255 }, t.track = { 0, 0, 0, 114 }, t.knob = { 255, 255, 255 };
        t.alt = { 0, 0, 0, 6 }, t.altHover = { 0, 0, 0, 15 }, t.off = { 0, 0, 0, 55 }, t.trackOff = { 0, 0, 0, 81 };
    }
    return t;
}

HBITMAP Dib(int w, int h, DWORD** bits) {
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    return CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, (void**)bits, nullptr, 0);
}

}  // namespace

Theme TaskbarTheme() { return Make(!Light(L"SystemUsesLightTheme"), true); }
Theme AppTheme() { return Make(!Light(L"AppsUseLightTheme"), false); }

wchar_t Glyph(DeviceKind kind, bool bluetooth) {
    switch (kind) {
        case DeviceKind::Mouse: return 0xE962;
        case DeviceKind::Headset: return 0xE95B;
        case DeviceKind::Keyboard: return 0xE92E;
        case DeviceKind::Gamepad: return 0xE7FC;
        case DeviceKind::Phone: return 0xE8EA;
        case DeviceKind::Microphone: return 0xE720;
        case DeviceKind::Speaker: return 0xE7F5;
        case DeviceKind::Touchpad: return 0xEFA5;
        default: return bluetooth ? 0xE702 : 0xE88E;
    }
}

Canvas::Canvas(int width, int height, int dpi) : width_(std::max(1, width)), height_(std::max(1, height)), dpi_(dpi), clip_{ 0, 0, width_, height_ } {
    dc_ = CreateCompatibleDC(nullptr);
    bitmap_ = Dib(width_, height_, &pixels_);
    oldBitmap_ = SelectObject(dc_, bitmap_);
}

Canvas::~Canvas() {
    SelectObject(dc_, oldBitmap_);
    DeleteObject(bitmap_);
    DeleteDC(dc_);
}

void Canvas::Clip(const RECT& r) {
    Unclip();
    clip_ = Within(r);
}

RECT Canvas::Within(const RECT& r) const {
    RECT both;
    IntersectRect(&both, &r, &clip_);  // empty if they do not touch
    return both;
}

void Canvas::Clear(Color c) {
    if (!pixels_) return;
    GdiFlush();
    for (int y = clip_.top; y < clip_.bottom; y++) {
        std::fill(pixels_ + y * width_ + clip_.left, pixels_ + y * width_ + clip_.right, 0);
        for (int x = clip_.left; c.a && x < clip_.right; x++) Blend(x, y, c, 255);
    }
}

void Canvas::Blend(int x, int y, Color c, int coverage) {
    const int a = c.a * coverage / 255;
    if (a <= 0) return;
    DWORD& d = pixels_[y * width_ + x];
    auto mix = [&](int source, int shift) { return (DWORD)std::min(255, (source * a + (int)((d >> shift) & 255) * (255 - a) + 127) / 255) << shift; };
    d = mix(255, 24) | mix(c.r, 16) | mix(c.g, 8) | mix(c.b, 0);
}

void Canvas::RoundRect(const RECT& r, float radius, Color fill) {
    if (!pixels_ || !fill.a) return;
    const RECT in = Within(r);
    const float hw = (r.right - r.left) / 2.0f, hh = (r.bottom - r.top) / 2.0f;
    const float cx = r.left + hw, cy = r.top + hh, rad = std::min({ radius * dpi_ / 96, hw, hh });
    const int corner = (int)std::ceil(rad);
    DWORD before = 0, after = 0;  // what is below is almost always the same as in the previous pixel
    bool known = false;
    for (int y = in.top; y < in.bottom; y++) {
        const bool straight = y >= r.top + corner && y < r.bottom - corner;
        for (int x = in.left; x < in.right; x++) {
            if (straight || (x >= r.left + corner && x < r.right - corner)) {
                DWORD& pixel = pixels_[y * width_ + x];
                if (known && pixel == before) {
                    pixel = after;
                    continue;
                }
                before = pixel, known = true;
                Blend(x, y, fill, 255);
                after = pixel;
                continue;
            }
            // Distance to the edge: it gives the smoothing of the corners.
            const float qx = std::fabs(x + 0.5f - cx) - (hw - rad), qy = std::fabs(y + 0.5f - cy) - (hh - rad);
            const float d = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - rad;
            Blend(x, y, fill, (int)(std::clamp(0.5f - d, 0.0f, 1.0f) * 255));
        }
    }
}

void Canvas::Disc(float cx, float cy, float radius, Color fill) {
    if (!pixels_) return;
    const RECT in = Within({ (LONG)std::floor(cx - radius), (LONG)std::floor(cy - radius), (LONG)std::ceil(cx + radius), (LONG)std::ceil(cy + radius) });
    for (int y = in.top; y < in.bottom; y++)
        for (int x = in.left; x < in.right; x++)
            Blend(x, y, fill, (int)(std::clamp(radius + 0.5f - std::hypot(x + 0.5f - cx, y + 0.5f - cy), 0.0f, 1.0f) * 255));
}

void Canvas::Stroke(const RECT& r, float radius, Color fill, Color stroke, float width) {
    if (!pixels_) return;
    RoundRect(r, radius, fill);
    const float hw = (r.right - r.left) / 2.0f, hh = (r.bottom - r.top) / 2.0f;
    const float cx = r.left + hw, cy = r.top + hh, rad = std::min({ radius * dpi_ / 96, hw, hh });
    const RECT in = Within(r);
    for (int y = in.top; y < in.bottom; y++)
        for (int x = in.left; x < in.right; x++) {
            const float qx = std::fabs(x + 0.5f - cx) - (hw - rad), qy = std::fabs(y + 0.5f - cy) - (hh - rad);
            const float d = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - rad;
            Blend(x, y, stroke, (int)(std::clamp(std::min(0.5f - d, d + width + 0.5f), 0.0f, 1.0f) * 255));
        }
}

void Canvas::Shadow(const RECT& r, float radius, float blur, Color c) {
    if (!pixels_) return;
    const float hw = (r.right - r.left) / 2.0f, hh = (r.bottom - r.top) / 2.0f, cx = r.left + hw, cy = r.top + hh;
    const float rad = radius * dpi_ / 96, sigma = blur * dpi_ / 96;
    const int deep = (int)(2 * sigma + rad);
    for (int y = 0; y < height_; y++)
        for (int x = 0; x < width_; x++) {
            if (x == r.left + deep && y > r.top + deep && y < r.bottom - deep) x = std::max<int>(x, r.right - deep);  // covered by the panel
            const float qx = std::fabs(x + 0.5f - cx) - (hw - rad), qy = std::fabs(y + 0.5f - cy) - (hh - rad);
            const float d = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - rad;
            Blend(x, y, c, (int)(127.5f * std::erfc(d / sigma)));
        }
}

std::vector<DWORD> Canvas::Straight() const {
    if (!pixels_) return {};
    GdiFlush();
    std::vector<DWORD> straight(pixels_, pixels_ + width_ * height_);
    for (DWORD& p : straight)
        if (const DWORD a = p >> 24) p = a << 24 | std::min<DWORD>(255, (p >> 16 & 255) * 255 / a) << 16 | std::min<DWORD>(255, (p >> 8 & 255) * 255 / a) << 8 | std::min<DWORD>(255, (p & 255) * 255 / a);
    return straight;
}

HICON Canvas::ToIcon() const {
    const std::vector<DWORD> straight = Straight();
    if (straight.empty()) return nullptr;
    ICONINFO info{ TRUE, 0, 0, CreateBitmap(width_, height_, 1, 1, nullptr), CreateBitmap(width_, height_, 1, 32, straight.data()) };
    HICON icon = CreateIconIndirect(&info);
    DeleteObject(info.hbmMask);
    DeleteObject(info.hbmColor);
    return icon;
}

void Canvas::Copy(const Canvas& from, int height) {
    if (!pixels_ || !from.pixels_ || width_ != from.width_ || height > height_ || height > from.height_) return;
    const int wide = clip_.right - clip_.left;
    for (int y = clip_.top; y < std::min<int>(clip_.bottom, height); y++)
        std::copy_n(from.pixels_ + (y < height / 2 ? y : from.height_ - height + y) * width_ + clip_.left, wide, pixels_ + y * width_ + clip_.left);
}

void Canvas::Panel(const Canvas& content, int left, int top, int height, int foot, const DWORD* back, int backHeight, int backTop,
                   float radius, Color border, int thick) {
    if (!pixels_ || !content.pixels_) return;
    GdiFlush();
    const int w = content.width_, corner = (int)std::ceil(radius * dpi_ / 96);
    const float hw = w / 2.0f, hh = height / 2.0f, rad = radius * dpi_ / 96;
    auto over = [](DWORD below, DWORD above) {  // premultiplied `above` over an opaque background
        const DWORD keep = 255 - (above >> 24);
        const DWORD rb = (below & 0xFF00FF) * keep + 0x800080, g = (below & 0x00FF00) * keep + 0x008000;
        return 0xFF000000 | ((above & 0xFFFFFF) + ((rb >> 8 & 0xFF00FF) | (g >> 8 & 0x00FF00)));
    };
    const float rim = border.a ? (float)thick : 0.0f;  // the border goes around the panel, over the shadow
    const RECT in = Within({ left, top, left + w, top + height });
    for (int y = in.top - top; y < in.bottom - top; y++) {
        // The footer always sticks to the bottom; the rest, to the top.
        const int row = y >= height - foot ? content.height_ - (height - y) : y < content.height_ - foot ? y : -1;
        const DWORD* source = row >= 0 ? content.pixels_ + row * w : nullptr;
        const DWORD* behind = back + std::clamp(backTop + y, 0, backHeight - 1) * w;
        DWORD* out = pixels_ + (top + y) * width_ + left;
        const bool curved = y < corner || y >= height - corner;
        for (int x = in.left - left; x < in.right - left; x++) {
            DWORD p = behind[x];
            if (source && source[x]) p = over(p, source[x]);
            if (!curved || (x >= corner && x < w - corner)) {
                if (x < rim || x >= w - rim || y < rim || y >= height - rim) Blend(left + x, top + y, border, 255);
                else out[x] = p;
                continue;
            }
            const float qx = std::fabs(x + 0.5f - hw) - (hw - rad), qy = std::fabs(y + 0.5f - hh) - (hh - rad);
            const float d = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - rad;
            Blend(left + x, top + y, { (BYTE)(p >> 16), (BYTE)(p >> 8), (BYTE)p }, (int)(std::clamp(0.5f - rim - d, 0.0f, 1.0f) * 255));
            Blend(left + x, top + y, border, (int)(std::clamp(std::min(0.5f - d, d + rim + 0.5f), 0.0f, 1.0f) * 255));
        }
    }
}

void Canvas::Edge(const RECT& r, float radius, Color tip, Color rest, bool below) {
    if (!pixels_) return;
    const float hw = (r.right - r.left) / 2.0f, hh = (r.bottom - r.top) / 2.0f, rad = radius * dpi_ / 96, cx = r.left + hw, cy = r.top + hh;
    const RECT in = Within(r);
    for (int y = in.top; y < in.bottom; y++)
        for (int x = in.left; x < in.right; x++) {
            const float qx = std::fabs(x + 0.5f - cx) - (hw - rad), qy = std::fabs(y + 0.5f - cy) - (hh - rad);
            const float d = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - rad;
            const float edge = std::clamp(1.0f - std::fabs(d + 0.5f), 0.0f, 1.0f);
            if (edge <= 0) continue;
            Color c = tip;  // from the colour of that side to the rest over the length of the corner
            c.a = (BYTE)(rest.a + (tip.a - rest.a) * std::clamp(1 - (below ? r.bottom - 1 - y : y - r.top) / rad, 0.0f, 1.0f));
            Blend(x, y, c, (int)(edge * 255));
        }
}

// Shaping the text is by far the slowest part of drawing the panel: what each one covers is kept, and during an animation
// it is the same in every frame.
using TextKey = std::tuple<std::wstring, int, int, int, int, UINT>;
std::map<TextKey, std::vector<BYTE>> g_texts;
std::map<std::tuple<std::wstring, int, int>, int> g_widths;

void Canvas::Text(const std::wstring& s, Font font, const RECT& r, Color c, UINT align) {
    const int w = r.right - r.left, h = r.bottom - r.top;
    const RECT in = Within(r);
    if (s.empty() || !pixels_ || IsRectEmpty(&in)) return;
    if (g_texts.size() > 200) g_texts.clear();
    const auto [text, fresh] = g_texts.try_emplace({ s, (int)font, dpi_, w, h, align });
    if (fresh) text->second = glyphs::Cover(s, font, dpi_, w, h, align);
    const std::array<BYTE, 256> curve = glyphs::Curve(c);
    for (int y = in.top; y < in.bottom; y++) {
        const BYTE* row = text->second.data() + (y - r.top) * w - r.left;
        for (int x = in.left; x < in.right; x++)
            if (row[x]) Blend(x, y, c, curve[row[x]]);
    }
}

void Canvas::Forget() { g_texts.clear(), g_widths.clear(); }

void Canvas::Icon(wchar_t glyph, const RECT& r, Color c, Font font) { Text(std::wstring(1, glyph), font, r, c, DT_CENTER); }

namespace {

struct Outline {
    std::vector<std::vector<std::pair<double, double>>> loops;  // in logical pixels, from the centre of the icon
};

const Outline& OutlineOf(wchar_t glyph) {
    static std::map<wchar_t, Outline> cache;
    auto [at, fresh] = cache.try_emplace(glyph);
    Outline& o = at->second;
    if (!fresh) return o;
    constexpr int kEm = 2048;
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = CreateFontW(-kEm, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe Fluent Icons");
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SIZE cell{};
    GetTextExtentPoint32W(dc, &glyph, 1, &cell);
    BeginPath(dc);
    TextOutW(dc, 0, 0, &glyph, 1);
    EndPath(dc);
    FlattenPath(dc);
    const int count = GetPath(dc, nullptr, nullptr, 0);
    std::vector<POINT> points(std::max(count, 0));
    std::vector<BYTE> types(points.size());
    if (count > 0) GetPath(dc, points.data(), types.data(), count);
    SelectObject(dc, old);
    DeleteObject(font);
    DeleteDC(dc);
    for (size_t i = 0; i < points.size(); i++) {
        if ((types[i] & ~PT_CLOSEFIGURE) == PT_MOVETO) o.loops.emplace_back();
        if (o.loops.empty()) break;
        o.loops.back().push_back({ (points[i].x - cell.cx / 2.0) * 16 / kEm, (points[i].y - cell.cy / 2.0) * 16 / kEm });
    }
    if (glyph != 0xE713) return o;
    // The animated Windows gear is not the one in the font: smaller, and with a tighter ring in the centre.
    // Reach of its four outlines, from the outside in, fitted to a capture of theirs.
    std::map<double, size_t, std::greater<double>> order;
    for (size_t i = 0; i < o.loops.size(); i++) {
        double reach = 0;
        for (auto& [x, y] : o.loops[i]) reach = std::max(reach, std::hypot(x, y));
        order[reach] = i;
    }
    const double wanted[] = { 7.31, 6.53, 2.07, 1.26 };
    size_t n = 0;
    for (auto& [reach, i] : order) {
        if (n == std::size(wanted) || reach <= 0) break;
        for (auto& [x, y] : o.loops[i]) x *= wanted[n] / reach, y *= wanted[n] / reach;
        n++;
    }
    return o;
}

}  // namespace

void Canvas::Spin(wchar_t glyph, const RECT& r, Color c, double degrees) {
    const int fine = dpi_ < 144 ? 16 : 8, side = Px(24), left = (r.left + r.right - side) / 2, top = (r.top + r.bottom - side) / 2;
    const RECT in = Within({ left, top, left + side, top + side });
    if (!pixels_ || IsRectEmpty(&in)) return;
    const Outline& outline = OutlineOf(glyph);
    static DWORD* bits;
    static int wide;
    static HDC dc;
    static HBITMAP bitmap;
    if (wide != side * fine) {  // once per display scale
        if (dc) DeleteDC(dc);
        if (bitmap) DeleteObject(bitmap);
        wide = side * fine;
        dc = CreateCompatibleDC(nullptr);
        bits = nullptr;
        bitmap = Dib(wide, wide, &bits);
        SelectObject(dc, bitmap);
        SelectObject(dc, GetStockObject(NULL_PEN));
        SetPolyFillMode(dc, WINDING);
    }
    if (!bits) return;
    GdiFlush();
    std::fill(bits, bits + wide * wide, 0);
    std::vector<POINT> points;
    std::vector<INT> counts;
    const double angle = degrees * 3.14159265358979 / 180, cosine = std::cos(angle), sine = std::sin(angle), zoom = dpi_ / 96.0 * fine;
    for (auto& loop : outline.loops) {
        for (auto [x, y] : loop)
            points.push_back({ std::lround((x * cosine - y * sine) * zoom + wide / 2.0), std::lround((x * sine + y * cosine) * zoom + wide / 2.0) });
        counts.push_back((INT)loop.size());
    }
    HGDIOBJ old = SelectObject(dc, GetStockObject(WHITE_BRUSH));
    if (!counts.empty()) PolyPolygon(dc, points.data(), counts.data(), (int)counts.size());
    SelectObject(dc, old);
    GdiFlush();
    for (int y = in.top - top; y < in.bottom - top; y++)
        for (int x = in.left - left; x < in.right - left; x++) {
            int inside = 0;
            for (int v = 0; v < fine; v++)
                for (int u = 0; u < fine; u++) inside += (bits[(y * fine + v) * wide + x * fine + u] & 1);
            if (inside) Blend(left + x, top + y, c, inside * 255 / (fine * fine));
        }
}

int Canvas::Measure(const std::wstring& s, Font font, int dpi) {
    if (g_widths.size() > 200) g_widths.clear();
    const auto [width, fresh] = g_widths.try_emplace({ s, (int)font, dpi });
    if (fresh) width->second = glyphs::Width(s, font, dpi);
    return width->second;
}
