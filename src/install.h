#pragma once
#include <string>

// Per-user installation, without administrator rights. Shared by the installer and the uninstaller (which is the app
// itself with --uninstall).
namespace install {
std::wstring Folder();         // %LOCALAPPDATA%\Programs\Device Control
std::wstring ExePath();
std::wstring ShortcutPath();   // in the Start menu
std::wstring DataFolder();     // %LOCALAPPDATA%\DeviceControl: the history and the notification images
std::wstring HistoryPath();
std::wstring UpdatePath();     // the installer downloaded to update
extern const wchar_t* const kUninstallKey;
extern const wchar_t* const kIdentity;  // AppUserModelID
extern const wchar_t* const kActivator;     // CLSID Windows uses to report that a notification was clicked
extern const wchar_t* const kActivatorKey;
bool Autostart();              // with Windows; false too if it was turned off in Task Manager
void SetAutostart(bool on, const std::wstring& exe);
bool CloseRunning();           // closes the running app and waits for it to end
int Uninstall(bool quiet);
}  // namespace install
