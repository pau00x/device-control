#pragma once
#include <windows.h>

#include <string>
#include <vector>

// A Windows sound output, or a microphone.
struct Output {
    std::wstring id, name;
    wchar_t glyph = 0;
    bool active = false;
    unsigned short vid = 0, pid = 0;  // its USB receiver: Windows considers the output active even if the headset is off
    std::wstring container;           // the device it belongs to: a headset and its microphone share it
};

struct Sound {
    std::vector<Output> outputs, inputs;
};

constexpr wchar_t kScreenGlyph = 0xE7F4, kSpeakerGlyph = 0xE7F5;

// They work on another thread and reply with `msg` to `wnd`; lparam is a Sound* freed by the receiver.
namespace audio {
void Refresh(HWND wnd, UINT msg);
void Select(const std::wstring& output, const std::wstring& input, HWND wnd, UINT msg);  // empty: the current one stays
void Watch(HWND wnd, UINT msg);  // sends `msg`, with nothing else, every time something changes in them
}  // namespace audio
