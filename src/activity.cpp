#include "activity.h"

#include <cwchar>
#include <map>

namespace activity {
namespace {

// A gaming mouse sends up to 8000 reports per second, so it only listens for a moment every so often, and not at all to
// one that has just been heard.
constexpr UINT kListenMs = 250, kRestMs = 2000;
constexpr ULONGLONG kEnoughMs = 30000;

HWND g_wnd;
UINT_PTR g_timer;
std::set<Id> g_mice;
std::map<Id, ULONGLONG> g_heard;
std::map<HANDLE, Id> g_names;  // only while listening: Windows reuses the handles
bool g_listening;
bool g_any;       // something has been heard, from whichever mouse
POINT g_pointer;  // where it was when it started listening

bool Pending() {
    const ULONGLONG now = GetTickCount64();
    for (const Id& id : g_mice)
        if (const ULONGLONG at = HeardAt(id); !at || now - at >= kEnoughMs) return true;
    return false;
}

void Listen(bool on) {
    if (on == g_listening) return;
    RAWINPUTDEVICE mouse{ 1, 2, (DWORD)(on ? RIDEV_INPUTSINK : RIDEV_REMOVE), on ? g_wnd : nullptr };
    if (!RegisterRawInputDevices(&mouse, 1, sizeof(mouse)) && on) return;
    g_listening = on;
    g_names.clear();
    g_any = false;
    GetCursorPos(&g_pointer);
}

Id NameOf(HANDLE device) {
    if (!device) return {};  // made by a program, not by a mouse
    if (auto it = g_names.find(device); it != g_names.end()) return it->second;
    wchar_t path[512] = L"";
    UINT size = ARRAYSIZE(path) - 1;
    Id id{};
    if ((int)GetRawInputDeviceInfoW(device, RIDI_DEVICENAME, path, &size) > 0) {
        for (wchar_t* c = path; *c; c++) *c = (wchar_t)towupper(*c);
        unsigned vid = 0, pid = 0;
        const wchar_t* at = wcsstr(path, L"VID_");
        if (at && swscanf(at, L"VID_%4x&PID_%4x", &vid, &pid) == 2) id = { (unsigned short)vid, (unsigned short)pid };
    }
    return g_names[device] = id;
}

}  // namespace

ULONGLONG HeardAt(const Id& id) {
    const auto it = g_heard.find(id);
    return it == g_heard.end() ? 0 : it->second;
}

void Watch(HWND wnd, UINT_PTR timer, const std::set<Id>& mice) {
    const bool start = g_mice.empty() && !mice.empty();
    g_wnd = wnd;
    g_timer = timer;
    g_mice = mice;
    if (mice.empty()) {
        Listen(false);
        KillTimer(wnd, timer);
    } else if (start) {
        Tick();
    }
}

void Tick() {
    if (g_listening) {
        // With the window of a program run as administrator in front, Windows sends nothing here. If the pointer moves and
        // nobody is heard, there is no telling whose it is: none of them is taken for absent.
        POINT now{};
        if (!g_any && GetCursorPos(&now) && (now.x != g_pointer.x || now.y != g_pointer.y))
            for (const Id& id : g_mice)
                if (HeardAt(id)) g_heard[id] = GetTickCount64();
        Listen(false);
    } else if (Pending()) {
        Listen(true);
    }
    SetTimer(g_wnd, g_timer, g_listening ? kListenMs : kRestMs, nullptr);
}

bool Input(LPARAM lp, Heard& who) {
    RAWINPUTHEADER header{};
    UINT size = sizeof(header);
    if (!g_listening || GetRawInputData((HRAWINPUT)lp, RID_HEADER, &header, &size, sizeof(header)) == (UINT)-1) return false;
    g_any = true;
    const Id id = NameOf(header.hDevice);
    if (!g_mice.count(id)) return false;
    const ULONGLONG now = GetTickCount64(), before = HeardAt(id);
    if (before && now - before < kEnoughMs) return false;
    who = { id, before };
    g_heard[id] = now;
    if (!Pending()) {
        Listen(false);
        SetTimer(g_wnd, g_timer, kRestMs, nullptr);
    }
    return true;
}

}  // namespace activity
