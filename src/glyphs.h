#pragma once
// Text shaped and smoothed by DirectWrite, like in the Windows panels: GDI makes it thicker and narrower. Only the shapes
// come from here, without Direct2D; the canvas paints them.
#include <windows.h>

#include <array>
#include <string>
#include <vector>

struct Color;
enum class Font;

namespace glyphs {
int Width(const std::wstring& s, Font font, int dpi);
// How much of each pixel of a `w` x `h` box the text covers, on a single line, vertically centred and cut with an ellipsis.
std::vector<BYTE> Cover(const std::wstring& s, Font font, int dpi, int w, int h, UINT align);
// The correction DirectWrite gives to that coverage depending on the colour of the text.
std::array<BYTE, 256> Curve(Color c);
}  // namespace glyphs
