#pragma once
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

#include "audio.h"
#include "devices.h"
#include "noise_control.h"
#include "printers.h"

// App identity: window classes, registry and installation.
#ifndef APP_ID
#define APP_ID L"DeviceControl"
#endif
#define APP_VERSION L"1.20.0"
#ifndef APP_REPO
#define APP_REPO L"pau00x/device-control"  // GitHub "user/repository" where the versions are published
#endif
#ifndef APP_NAME
#define APP_NAME L"Device Control"
#endif

std::wstring AppName();  // the displayed name, in the language of Windows; APP_NAME is the one used for files

// A device as the interface shows it.
struct Item {
    std::wstring key, name, status, value, left, link;  // value: "46%", "Low"... empty if it reports no battery; left: what remains, or when it will be known
    DeviceKind kind = DeviceKind::Other;
    bool bluetooth = false;
    int percent = -1;
    bool charging = false;
    bool dim = false;     // asleep: last known value
    bool hidden = false;  // the user does not want it on the taskbar
};

namespace settings {
bool Get(const wchar_t* name, bool fallback);
void Set(const wchar_t* name, bool on);
bool IsHidden(const std::wstring& key);
void SetHidden(const std::wstring& key, bool hidden);
int Number(const wchar_t* name, int fallback);
void SetNumber(const wchar_t* name, int value);
// Lists: "Order", the device keys in the order chosen by the user; "Outputs" and "Inputs", the sound outputs and
// microphones, last used first.
std::vector<std::wstring> List(const wchar_t* name);
void SetList(const wchar_t* name, const std::vector<std::wstring>& items);
// When to alert. Each device can have its own; otherwise the general ones apply, which are those of the empty key.
constexpr int kLowMin = 5, kLowMax = 50, kFullMin = 50, kFullMax = 100, kAlertStep = 1;
struct Alerts {
    bool low = true;
    int lowAt = 20;
    bool full = true;
    int fullAt = 100;
};
bool HasOwnAlerts(const std::wstring& key);
Alerts AlertsFor(const std::wstring& key);
void SetAlerts(const std::wstring& key, const Alerts& alerts);
void ForgetAlerts(const std::wstring& key);  // back to the general ones
// The outputs the keyboard shortcut cycles through: all but the ones removed.
bool InCycle(const Output& output);
void SetInCycle(const Output& output, bool on);
bool Autostart();
void SetAutostart(bool on);
}  // namespace settings

enum class Side { Right, Left };  // "BarSide"
enum class Level { None, Percent, Bar };  // "BarLevel": how the battery is shown on the taskbar

// What sits on the taskbar.
namespace strip {
const wchar_t* LeftTaken();  // what takes up the left of the taskbar, or null if it is free
Side Where();
Level Shows();
bool Several();  // there are taskbars on other displays
void Tick();  // creates the missing strips (e.g. when Explorer restarts) and repositions them
void Update(const std::vector<Item>& items);
void Repaint();
void Destroy();
void UseMain();  // the panel will open on the main display, and not where the last click was
bool ScreenRect(RECT& out);  // of the strip the panel opens next to
int Dpi();
}  // namespace strip

// The panel that opens when clicking it.
namespace flyout {
// Order matters: going to a later one is entering, to an earlier one, going back.
enum class Page { Devices, Device, DeviceAlerts, Sound, SoundOptions, Shortcut, Printers, Printer, Settings, Panel, Taskbar, Alerts, Advanced, About };
void Create(HINSTANCE inst);
void Update(const std::vector<Item>& items, ULONGLONG readAt);
void UpdateOutputs(const std::vector<Output>& outputs, const std::wstring& input);  // `input`: the microphone in use
void UpdatePrinters(const std::vector<Printer>& printers, bool partial = false);  // `partial`: some may be missing
void Open(Page page);
void OpenHere();  // like opening the main page, but moving the panel if it is still on another display
void OpenDevice(const std::wstring& key);  // its page; if it is not there, the main one
void UpdateNoise(const std::wstring& key, const noise::State& state);  // without modes: it has no noise control
void OpenUpdates();
void Close();
void Reopen();  // closes and opens again, to show it in its new place
bool IsOpen();
ULONGLONG ClosedAt();
void Repaint();
}  // namespace flyout

namespace app {
void Refresh();
bool AsksUnknown();  // "Unknown": devices not on the list are asked too
void AskUnknown(bool on);
void ClearHistory();
void AskNoise(const std::wstring& key, unsigned want = noise::None);  // the noise control of a headset, or another mode for it
std::wstring Report(const std::wstring& key);  // what helps to fix a device that is read wrongly, to paste in GitHub
void RefreshOutputs();
void RefreshPrinters();
void SelectOutput(const std::wstring& id);
// The shortcut to move to the next sound output: modifiers << 16 | key.
int Shortcut();
bool BindShortcut();     // applies it; false if another app holds it
void ReleaseShortcut();  // while another one is being chosen
bool ShortcutTaken();
void Reorder(const std::vector<std::wstring>& keys);  // those of the visible devices
void SettingsChanged();  // redraws and applies the hidden ones
void ShowMenu(POINT at);
void Quit();
}  // namespace app
