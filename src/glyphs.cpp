#include "glyphs.h"

#include <dwrite_3.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>

#include "canvas.h"

namespace {

struct Spec {
    const wchar_t* face;
    int size;
    DWRITE_FONT_WEIGHT weight;
    const wchar_t* other;  // before Windows 11
};
constexpr Spec kSpecs[] = {
    { L"Segoe UI Variable Small", 12, DWRITE_FONT_WEIGHT_NORMAL, L"Segoe UI" },
    { L"Segoe UI Variable Text", 14, DWRITE_FONT_WEIGHT_NORMAL, L"Segoe UI" },
    { L"Segoe UI Variable Text", 14, DWRITE_FONT_WEIGHT_SEMI_BOLD, L"Segoe UI" },
    { L"Segoe UI Variable Display", 16, DWRITE_FONT_WEIGHT_SEMI_BOLD, L"Segoe UI" },
    { L"Segoe Fluent Icons", 16, DWRITE_FONT_WEIGHT_NORMAL, L"Segoe MDL2 Assets" },
    { L"Segoe Fluent Icons", 12, DWRITE_FONT_WEIGHT_NORMAL, L"Segoe MDL2 Assets" },
    { L"Segoe UI Variable Small", 11, DWRITE_FONT_WEIGHT_NORMAL, L"Segoe UI" },
    { L"Segoe UI Variable Small", 9, DWRITE_FONT_WEIGHT_NORMAL, L"Segoe UI" },
    { L"Segoe Fluent Icons", 8, DWRITE_FONT_WEIGHT_NORMAL, L"Segoe MDL2 Assets" },
    { L"Segoe UI Variable Text", 15, DWRITE_FONT_WEIGHT_NORMAL, L"Segoe UI" },
};

IDWriteFactory2* Factory() {
    static IDWriteFactory2* const factory = [] {
        IUnknown* made = nullptr;
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2), &made);
        return static_cast<IDWriteFactory2*>(made);
    }();
    return factory;
}

struct Format {
    IDWriteTextFormat* format = nullptr;
    int ascent = 0, height = 0;  // of a line, in whole pixels
};

const Format& Of(Font font, int dpi) {
    static std::map<std::pair<int, int>, Format> cache;
    const auto [at, fresh] = cache.try_emplace({ (int)font, dpi });
    Format& f = at->second;
    IDWriteFontCollection* fonts = nullptr;
    if (!fresh || !Factory() || FAILED(Factory()->GetSystemFontCollection(&fonts, FALSE))) return f;
    const Spec& s = kSpecs[(int)font];
    const float size = (float)s.size * dpi / 96;
    UINT32 index = 0;
    BOOL exists = FALSE;
    const wchar_t* face = SUCCEEDED(fonts->FindFamilyName(s.face, &index, &exists)) && exists ? s.face : s.other;
    if (!exists) fonts->FindFamilyName(face, &index, &exists);
    IDWriteFontFamily* family = nullptr;
    IDWriteFont* match = nullptr;
    if (exists && SUCCEEDED(fonts->GetFontFamily(index, &family)) &&
        SUCCEEDED(family->GetFirstMatchingFont(s.weight, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &match))) {
        DWRITE_FONT_METRICS m;
        match->GetMetrics(&m);
        f.ascent = (int)std::lround(m.ascent * size / m.designUnitsPerEm);
        f.height = f.ascent + (int)std::lround(m.descent * size / m.designUnitsPerEm);
    }
    if (match) match->Release();
    if (family) family->Release();
    fonts->Release();
    // The strokes and the spacing of Segoe UI Variable depend on the size in points, also between its named variants.
    IDWriteFactory6* newer = nullptr;
    if (!wcsncmp(face, L"Segoe UI Variable", 17) && SUCCEEDED(Factory()->QueryInterface(__uuidof(IDWriteFactory6), (void**)&newer))) {
        const DWRITE_FONT_AXIS_VALUE axes[] = { { DWRITE_FONT_AXIS_TAG_WEIGHT, (FLOAT)s.weight }, { DWRITE_FONT_AXIS_TAG_OPTICAL_SIZE, s.size * 0.75f } };
        IDWriteTextFormat3* exact = nullptr;
        if (SUCCEEDED(newer->CreateTextFormat(L"Segoe UI Variable", nullptr, axes, 2, size, L"", &exact))) f.format = exact;
        newer->Release();
    }
    if (!f.format) Factory()->CreateTextFormat(face, nullptr, s.weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &f.format);
    if (!f.format) return f;
    f.format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    IDWriteInlineObject* dots = nullptr;
    const DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
    if (SUCCEEDED(Factory()->CreateEllipsisTrimmingSign(f.format, &dots))) f.format->SetTrimming(&trimming, dots), dots->Release();
    return f;
}

IDWriteTextLayout* Layout(const std::wstring& s, const Format& f, float width) {
    IDWriteTextLayout* layout = nullptr;
    if (f.format) Factory()->CreateTextLayout(s.c_str(), (UINT32)s.size(), f.format, width, 1000, &layout);
    return layout;
}

// Receives the glyphs of a layout, with whatever fonts they need, and notes what they cover. It lives on the stack.
class Printer final : public IDWriteTextRenderer {
public:
    Printer(std::vector<BYTE>& cover, int w, int h, int left, int baseline) : cover_(cover), w_(w), h_(h), left_(left), baseline_(baseline) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        const bool mine = id == __uuidof(IUnknown) || id == __uuidof(IDWritePixelSnapping) || id == __uuidof(IDWriteTextRenderer);
        *out = mine ? this : nullptr;
        return mine ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* off) override { return *off = FALSE, S_OK; }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* m) override { return *m = { 1, 0, 0, 1, 0, 0 }, S_OK; }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* scale) override { return *scale = 1, S_OK; }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT x, FLOAT y, IDWriteInlineObject* object, BOOL side, BOOL rtl, IUnknown*) override {
        return object->Draw(nullptr, this, x, y, side, rtl, nullptr);
    }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT x, FLOAT, DWRITE_MEASURING_MODE measuring, const DWRITE_GLYPH_RUN* run,
                                           const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override {
        IDWriteGlyphRunAnalysis* shape = nullptr;
        RECT r{};
        if (FAILED(Factory()->CreateGlyphRunAnalysis(run, nullptr, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, measuring, DWRITE_GRID_FIT_MODE_DEFAULT,
                                                     DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, left_ + x, (FLOAT)baseline_, &shape))) return S_OK;
        if (SUCCEEDED(shape->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1, &r)) && r.right > r.left && r.bottom > r.top) {
            const int wide = r.right - r.left;
            std::vector<BYTE> bits(wide * (r.bottom - r.top));
            if (SUCCEEDED(shape->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1, &r, bits.data(), (UINT32)bits.size())))
                for (int y = std::max(0L, r.top); y < std::min((LONG)h_, r.bottom); y++)
                    for (int at = std::max(0L, r.left); at < std::min((LONG)w_, r.right); at++) {
                        BYTE& to = cover_[y * w_ + at];
                        to = std::max(to, bits[(y - r.top) * wide + at - r.left]);
                    }
        }
        shape->Release();
        return S_OK;
    }

private:
    std::vector<BYTE>& cover_;
    int w_, h_, left_, baseline_;
};

}  // namespace

int glyphs::Width(const std::wstring& s, Font font, int dpi) {
    IDWriteTextLayout* const layout = Layout(s, Of(font, dpi), 100000);
    DWRITE_TEXT_METRICS m{};
    if (!layout) return 0;
    layout->GetMetrics(&m);
    layout->Release();
    return (int)std::ceil(m.widthIncludingTrailingWhitespace - 0.01f);
}

std::vector<BYTE> glyphs::Cover(const std::wstring& s, Font font, int dpi, int w, int h, UINT align) {
    std::vector<BYTE> cover(w * h);
    const Format& f = Of(font, dpi);
    IDWriteTextLayout* const layout = Layout(s, f, (float)w + 0.5f);
    DWRITE_TEXT_METRICS m{};
    if (!layout) return cover;
    layout->GetMetrics(&m);
    const float spare = std::max(0.0f, w - m.width);
    Printer to(cover, w, h, align & DT_CENTER ? (int)std::lround(spare / 2) : align & DT_RIGHT ? (int)std::lround(spare) : 0,
               (int)std::floor((h - f.height) / 2.0) + f.ascent);
    layout->Draw(nullptr, &to, 0, 0);
    layout->Release();
    return cover;
}

// As published by Microsoft in the Windows Terminal (dwrite_helpers.hlsl), for the values every Windows has: gamma 1.8 and contrast 1.
std::array<BYTE, 256> glyphs::Curve(Color c) {
    static const std::pair<float, float> values = [] {
        float gamma = 1.8f, contrast = 1;
        IDWriteRenderingParams* params = nullptr;
        if (Factory() && SUCCEEDED(Factory()->CreateRenderingParams(&params))) {
            IDWriteRenderingParams1* more = nullptr;
            gamma = params->GetGamma();
            if (SUCCEEDED(params->QueryInterface(__uuidof(IDWriteRenderingParams1), (void**)&more))) contrast = more->GetGrayscaleEnhancedContrast(), more->Release();
            params->Release();
        }
        return std::pair{ gamma, contrast };
    }();
    const auto [gamma, boost] = values;
    static constexpr float kRatios[13][4] = {
        { 0, 0, 0, 0 }, { 0.0166f, -0.0807f, 0.2227f, -0.0751f }, { 0.0350f, -0.1760f, 0.4325f, -0.1370f }, { 0.0543f, -0.2821f, 0.6302f, -0.1876f },
        { 0.0739f, -0.3963f, 0.8167f, -0.2287f }, { 0.0933f, -0.5161f, 0.9926f, -0.2616f }, { 0.1121f, -0.6395f, 1.1588f, -0.2877f },
        { 0.1300f, -0.7649f, 1.3159f, -0.3080f }, { 0.1469f, -0.8911f, 1.4644f, -0.3234f }, { 0.1627f, -1.0170f, 1.6051f, -0.3347f },
        { 0.1773f, -1.1420f, 1.7385f, -0.3426f }, { 0.1908f, -1.2652f, 1.8650f, -0.3476f }, { 0.2031f, -1.3864f, 1.9851f, -0.3501f },
    };
    const float* g = kRatios[std::clamp((int)std::lround(gamma * 10), 10, 22) - 10];
    const float light = (0.30f * c.r + 0.59f * c.g + 0.11f * c.b) / 255, tone = (c.r + 2 * c.g + c.b) / 1020.0f;
    const float k = boost * std::clamp(3 - 4 * light, 0.0f, 1.0f);
    std::array<BYTE, 256> curve;
    for (int n = 0; n < 256; n++) {
        const float a = n / 255.0f, b = a * (k + 1) / (a * k + 1);
        curve[n] = (BYTE)std::lround(255 * std::clamp(b + b * (1 - b) * ((g[0] * tone + g[1]) * b + g[2] * tone + g[3]), 0.0f, 1.0f));
    }
    return curve;
}
