#include "acrylic.h"

#include <algorithm>

namespace {
constexpr int kShrink = 8;
}

// Copies what is behind, scaled down, and blurs it (about 30 px, like the Windows one).
void Acrylic::Capture(const RECT& area) {
    const int w = width_ = area.right - area.left, h = height_ = area.bottom - area.top;
    pixels_.clear();
    smallW_ = std::max(2, w / kShrink), smallH_ = std::max(2, h / kShrink);
    blurred_.assign(smallW_ * smallH_, 0xFF202020);
    BITMAPINFO info{};
    info.bmiHeader = { sizeof(BITMAPINFOHEADER), smallW_, -smallH_, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    DWORD* bits = nullptr;
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    if (HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void**)&bits, nullptr, 0)) {
        HGDIOBJ old = SelectObject(dc, bitmap);
        SetStretchBltMode(dc, HALFTONE);
        if (StretchBlt(dc, 0, 0, smallW_, smallH_, screen, area.left, area.top, w, h, SRCCOPY)) {
            GdiFlush();
            std::copy_n(bits, blurred_.size(), blurred_.begin());
        }
        SelectObject(dc, old);
        DeleteObject(bitmap);
    }
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);

    std::vector<DWORD> line(std::max(smallW_, smallH_));
    auto box = [&](DWORD* p, int n, int stride) {
        constexpr int r = 3;
        for (int i = 0; i < n; i++) line[i] = p[i * stride];
        for (int i = 0; i < n; i++) {
            unsigned a = 0, b = 0, c = 0;
            for (int k = -r; k <= r; k++) {
                const DWORD v = line[std::clamp(i + k, 0, n - 1)];
                a += v >> 16 & 255, b += v >> 8 & 255, c += v & 255;
            }
            p[i * stride] = a / (2 * r + 1) << 16 | b / (2 * r + 1) << 8 | c / (2 * r + 1);
        }
    };
    for (int pass = 0; pass < 3; pass++) {  // three box passes: almost a Gaussian
        for (int y = 0; y < smallH_; y++) box(&blurred_[y * smallW_], smallW_, 1);
        for (int x = 0; x < smallW_; x++) box(&blurred_[x], smallH_, smallW_);
    }
}

void Acrylic::Tint(const Recipe& recipe) {
    DWORD on = 1, bytes = sizeof(on);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"EnableTransparency",
                 RRF_RT_REG_DWORD, nullptr, &on, &bytes);
    const std::array<float, 6> asked{ recipe.tint, recipe.luminosity, recipe.cover, recipe.grey, recipe.plain, on ? 1.0f : 0.0f };
    if (!pixels_.empty() && asked == tinted_) return;  // it is redrawn far more often than the theme changes
    tinted_ = asked;
    const float tint = recipe.tint, luminosity = recipe.luminosity, cover = on ? recipe.cover : 1, grey = on ? recipe.grey : recipe.plain;
    std::vector<float> small(blurred_.size() * 3);
    for (size_t n = 0; n < blurred_.size(); n++) {
        float c[3] = { (float)(blurred_[n] >> 16 & 255), (float)(blurred_[n] >> 8 & 255), (float)(blurred_[n] & 255) };
        const float lum = 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
        float moved[3], low = 255, high = 0;
        for (int k = 0; k < 3; k++) moved[k] = c[k] + tint - lum, low = std::min(low, moved[k]), high = std::max(high, moved[k]);
        for (int k = 0; k < 3; k++) {
            if (low < 0) moved[k] = tint + (moved[k] - tint) * tint / (tint - low);
            if (high > 255) moved[k] = tint + (moved[k] - tint) * (255 - tint) / (high - tint);
            c[k] += (moved[k] - c[k]) * luminosity;
        }
        for (int k = 0; k < 3; k++) small[n * 3 + k] = c[k] + (grey - c[k]) * cover;
    }
    const int w = width_, h = height_;
    pixels_.resize(w * h);
    unsigned seed = 1;
    for (int y = 0; y < h; y++) {
        const float fy = std::clamp((y + 0.5f) / kShrink - 0.5f, 0.0f, smallH_ - 1.001f);
        const int y0 = (int)fy;
        const float *a = &small[y0 * smallW_ * 3], *b = a + smallW_ * 3, v = fy - y0;
        for (int x = 0; x < w; x++) {
            const float fx = std::clamp((x + 0.5f) / kShrink - 0.5f, 0.0f, smallW_ - 1.001f);
            const int x0 = (int)fx * 3;
            const float u = fx - (int)fx;
            seed = seed * 1664525 + 1013904223;
            const float grain = on ? (seed >> 24) / 128.0f - 1.0f : 0;  // the acrylic grain, which also prevents banding
            DWORD out = 0xFF;
            for (int k = 0; k < 3; k++) {
                const float value = (a[x0 + k] * (1 - u) + a[x0 + 3 + k] * u) * (1 - v) + (b[x0 + k] * (1 - u) + b[x0 + 3 + k] * u) * v;
                out = out << 8 | (DWORD)std::clamp(value + grain + 0.5f, 0.0f, 255.0f);
            }
            pixels_[y * w + x] = out;
        }
    }
}

void Acrylic::Fill(DWORD colour) {
    tinted_ = {};
    pixels_.assign(width_ * height_, colour);
}

void Acrylic::Clear() { blurred_ = {}, pixels_ = {}; }
