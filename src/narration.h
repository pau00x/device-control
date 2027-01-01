#pragma once
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

// What screen readers (Narrator, NVDA...) are told, through UI Automation: the windows are drawn by hand, so without this
// they would be blank to them. Nothing is loaded until one of them asks.
namespace narration {

enum class Role { Text, Button, Toggle, Option, Slider };

struct Element {
    std::wstring id, name, help;
    Role role = Role::Text;
    RECT rect{};             // on the window; empty if it is scrolled out of view
    bool on = false;         // Toggle and Option
    int value = 0, low = 0, high = 0, step = 0;  // Slider
    int hit = -1;            // the control it is, for whoever fills this in
};

// What a window tells. All of it is asked and answered on the thread of the window.
struct Source {
    std::function<std::wstring(HWND)> name;
    std::function<void(HWND)> press;                  // if the window itself is a button
    std::function<const std::vector<Element>&()> all;  // what is inside, if anything
    std::function<std::wstring()> focused;            // id
    std::function<void(const std::wstring&)> focus, act, reveal;
    std::function<void(const std::wstring&, int)> set;
};

LRESULT Answer(HWND h, WPARAM wp, LPARAM lp, const Source& source);  // to WM_GETOBJECT
void Gone(HWND h);  // the window is being destroyed
bool Asked();       // someone has been interested, so changes have to be told
bool Reader();      // Windows says there is a screen reader on
// Tells what is different from the last time: another page, the focus or the state of something.
void Changed(HWND h, const Source& source, int page);

}  // namespace narration
