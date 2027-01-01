#pragma once
#include <windows.h>

#include <string>

// Windows notifications, the kind that stay in its notification centre. They only work with the app installed: Windows
// associates them with its Start menu shortcut.
namespace toast {

struct Notice {
    std::wstring title, text;
    wchar_t glyph = 0;
    std::wstring tag;     // a new one with the same key replaces the previous one
    std::wstring launch;  // what is received when it is clicked
    bool brief = false;   // silent, and it does not stay
};

// On clicking one, `msg` arrives, with a std::wstring* in lparam freed by the receiver.
void Start(HWND wnd, UINT msg);
bool Show(const Notice& notice);  // false if Windows does not know the app
void Stop();

}  // namespace toast
