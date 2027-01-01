#pragma once
#include <windows.h>

#include <array>
#include <vector>

// What is behind a window, blurred and tinted like the Windows acrylic.
class Acrylic {
public:
    // The tint sets the luminosity (in the `luminosity` proportion), the hue stays from the background, and a grey layer goes on top.
    struct Recipe {
        float tint, luminosity, cover, grey, plain;
    };
    void Capture(const RECT& area);  // from the screen, so before the window is up
    void Tint(const Recipe& recipe);  // with transparency off in Windows, only `plain` remains
    void Fill(DWORD colour);         // or this instead: a plain one, 0xAARRGGBB
    void Clear();
    const DWORD* pixels() const { return pixels_.data(); }
    int height() const { return height_; }

private:
    std::vector<DWORD> blurred_, pixels_;  // scaled down, and already tinted at full size
    std::array<float, 6> tinted_{};  // what `pixels_` was tinted with
    int width_ = 0, height_ = 0, smallW_ = 0, smallH_ = 0;
};
