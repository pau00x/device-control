#include "install.h"

#include <windows.h>
#include <initguid.h>
#include <knownfolders.h>
#include <shlobj.h>
#define ____FIReference_1_boolean_INTERFACE_DEFINED__  // see toast.cpp
#include <roapi.h>
#include <windows.ui.notifications.h>
#include <winstring.h>
#include <wrl/client.h>

#include "app.h"
#include "language.h"

namespace {

std::wstring Known(REFKNOWNFOLDERID id) {
    PWSTR path = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &path))) out = path;
    CoTaskMemFree(path);
    return out;
}

// The ones still in the notification centre would no longer lead anywhere.
void ClearNotices() {
    namespace ui = ABI::Windows::UI::Notifications;
    using Microsoft::WRL::ComPtr;
    const std::wstring name = L"Windows.UI.Notifications.ToastNotificationManager", identity = install::kIdentity;
    HSTRING type = nullptr, id = nullptr;
    ComPtr<ui::IToastNotificationManagerStatics2> manager;
    ComPtr<ui::IToastNotificationHistory> history;
    RoInitialize(RO_INIT_SINGLETHREADED);
    WindowsCreateString(name.c_str(), (UINT32)name.size(), &type);
    WindowsCreateString(identity.c_str(), (UINT32)identity.size(), &id);
    if (SUCCEEDED(RoGetActivationFactory(type, __uuidof(ui::IToastNotificationManagerStatics2), (void**)manager.GetAddressOf())) &&
        SUCCEEDED(manager->get_History(&history))) history->ClearWithId(id);
    WindowsDeleteString(type);
    WindowsDeleteString(id);
}

}  // namespace

namespace {

// A string of res/name.rc: Windows picks the language, with its own order when the one of the user is missing.
std::wstring Load(UINT id) {
#ifdef TEST_COPY  // the tests try several languages
    static const bool chosen = [] {
        wchar_t language[16] = {};  // the list ends in two zeros
        DWORD size = sizeof(language) - sizeof(wchar_t);
        return !RegGetValueW(HKEY_CURRENT_USER, L"Software\\" APP_ID, L"Language", RRF_RT_REG_SZ, nullptr, language, &size) &&
               SetProcessPreferredUILanguages(MUI_LANGUAGE_NAME, language, nullptr);
    }();
    (void)chosen;
#endif
    wchar_t text[64];
    return LoadStringW(GetModuleHandleW(nullptr), id, text, 64) ? text : L"";
}

}  // namespace

bool Spanish() {
    static const bool spanish = Load(102) == L"es";
    return spanish;
}

std::wstring AppName() {
    const std::wstring name = Load(101);
    return name.empty() ? APP_NAME : name;
}

namespace install {

const wchar_t* const kUninstallKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" APP_ID;
const wchar_t* const kIdentity = APP_ID L".App";
#ifdef TEST_COPY
#define ACTIVATOR L"{681ECDBB-5BE9-4922-ACA8-FDDC58968607}"
#else
#define ACTIVATOR L"{6CA2A174-B11C-42C7-BD2B-B8076184751B}"
#endif
const wchar_t* const kActivator = ACTIVATOR;
const wchar_t* const kActivatorKey = L"Software\\Classes\\CLSID\\" ACTIVATOR;

std::wstring Folder() { return Known(FOLDERID_UserProgramFiles) + L"\\" APP_NAME; }
std::wstring ExePath() { return Folder() + L"\\" APP_ID L".exe"; }
std::wstring ShortcutPath() { return Known(FOLDERID_Programs) + L"\\" APP_NAME L".lnk"; }

std::wstring DataFolder() { return Known(FOLDERID_LocalAppData) + L"\\" APP_ID; }
std::wstring HistoryPath() { return DataFolder() + L"\\history.tsv"; }
std::wstring UpdatePath() { return DataFolder() + L"\\DeviceControl-Setup.exe"; }

// Turning it off in Task Manager or in the Windows settings leaves `kRunKey` as it was and notes it in the other one: an odd
// first byte means off.
const wchar_t* const kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* const kApprovedKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

bool Autostart() {
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, APP_ID, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) != ERROR_SUCCESS) return false;
    BYTE approved[64] = {};
    DWORD size = sizeof(approved);
    return RegGetValueW(HKEY_CURRENT_USER, kApprovedKey, APP_ID, RRF_RT_REG_BINARY, nullptr, approved, &size) != ERROR_SUCCESS || !(approved[0] & 1);
}

void SetAutostart(bool on, const std::wstring& exe) {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kApprovedKey, APP_ID);
    if (!on) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, APP_ID);
        return;
    }
    const std::wstring command = L"\"" + exe + L"\"";
    RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, APP_ID, REG_SZ, command.c_str(), (DWORD)((command.size() + 1) * sizeof(wchar_t)));
}

bool CloseRunning() {
    HWND wnd = FindWindowW(APP_ID L"Main", nullptr);
    if (!wnd) return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(wnd, &pid);
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
    PostMessageW(wnd, WM_CLOSE, 0, 0);
    const bool closed = process && WaitForSingleObject(process, 10000) == WAIT_OBJECT_0;
    if (process) CloseHandle(process);
    return closed;
}

int Uninstall(bool quiet) {
    const std::wstring name = AppName();
    auto ask = [&](const std::wstring& text, UINT type) { return MessageBoxW(nullptr, text.c_str(), name.c_str(), type); };
    if (!quiet && ask(T(L"¿Quieres quitar ", L"Remove ") + name + T(L" y su configuración?", L" and its settings?"), MB_YESNO | MB_ICONQUESTION) != IDYES) return 1;
    if (!CloseRunning()) {
        if (!quiet) ask(T(L"No se ha podido cerrar ", L"Could not close ") + name + T(L". Ciérrala y vuelve a intentarlo.", L". Close it and try again."), MB_ICONWARNING);
        return 1;
    }
    ClearNotices();  // before the shortcut, which is what identifies them
    SetAutostart(false, {});
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\" APP_ID);
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallKey);
    RegDeleteTreeW(HKEY_CURRENT_USER, kActivatorKey);
    WIN32_FIND_DATAW image;
    HANDLE images = FindFirstFileW((DataFolder() + L"\\notice-*.png").c_str(), &image);
    if (images != INVALID_HANDLE_VALUE) {
        do DeleteFileW((DataFolder() + L"\\" + image.cFileName).c_str());
        while (FindNextFileW(images, &image));
        FindClose(images);
    }
    DeleteFileW(HistoryPath().c_str());
    DeleteFileW((HistoryPath() + L".new").c_str());  // left by a power cut
    DeleteFileW((DataFolder() + L"\\autodetect2.tsv").c_str());  // which unknown devices answered
    DeleteFileW(UpdatePath().c_str());
    RemoveDirectoryW(DataFolder().c_str());
    SHRemoveLocalizedName(ShortcutPath().c_str());
    DeleteFileW(ShortcutPath().c_str());

    // A program cannot delete itself: cmd does it as soon as it ends. It only deletes what was installed.
    wchar_t self[MAX_PATH], cmd[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (_wcsicmp(self, ExePath().c_str())) {  // from the installer
        const bool gone = DeleteFileW(ExePath().c_str());
        DeleteFileW((Folder() + L"\\LICENSE.txt").c_str());
        RemoveDirectoryW(Folder().c_str());
        if (!quiet) ask(gone ? name + T(L" se ha desinstalado.", L" has been uninstalled.") : T(L"No se ha podido borrar el programa.", L"The program could not be deleted."), gone ? MB_ICONINFORMATION : MB_ICONWARNING);
        return gone ? 0 : 1;
    }
    if (!quiet) ask(name + T(L" se ha desinstalado.", L" has been uninstalled."), MB_ICONINFORMATION);
    GetSystemDirectoryW(cmd, MAX_PATH);
    std::wstring line = L"\"" + std::wstring(cmd) + L"\\cmd.exe\" /d /c \"ping -n 3 127.0.0.1 >nul & del \"" + ExePath() + L"\" \"" +
                        Folder() + L"\\LICENSE.txt\" & rmdir \"" + Folder() + L"\"\"";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, cmd, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return 0;
}

}  // namespace install
