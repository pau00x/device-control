// Device Control installer. With /S it installs without asking.
#include <windows.h>
#include <commctrl.h>
#include <propsys.h>
#include <shlobj.h>

#include "app.h"
#include "install.h"
#include "language.h"

namespace {

bool Extract(int id, const std::wstring& path) {
    HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
    HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
    if (!loaded) return false;
    const DWORD size = SizeofResource(nullptr, found);
    // To a separate file first: if something fails, the installed version stays intact.
    const std::wstring temp = path + L".new";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, LockResource(loaded), size, &written, nullptr) && written == size;
    CloseHandle(file);
    if (ok && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(temp.c_str());
    return false;
}

// With its own identity instead of the program path: Start and the notifications cache the icon by identity, and with
// the previous one they kept showing the old one.
bool Identify(IShellLinkW* link) {
    const PROPERTYKEY key = { { 0x9f4c2855, 0x9f79, 0x4b39, { 0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3 } }, 5 };  // System.AppUserModel.ID
    IPropertyStore* store = nullptr;
    if (FAILED(link->QueryInterface(__uuidof(IPropertyStore), (void**)&store))) return false;
    PROPVARIANT id;
    PropVariantInit(&id);
    id.vt = VT_LPWSTR;
    id.pwszVal = const_cast<wchar_t*>(install::kIdentity);
    // Without a CLSID to notify, Windows does not keep the notifications in its centre.
    const PROPERTYKEY activatorKey = { key.fmtid, 26 };  // System.AppUserModel.ToastActivatorCLSID
    CLSID activator;
    PROPVARIANT target;
    PropVariantInit(&target);
    target.vt = VT_CLSID;
    target.puuid = &activator;
    const bool ok = SUCCEEDED(CLSIDFromString(install::kActivator, &activator)) && SUCCEEDED(store->SetValue(key, id)) &&
                    SUCCEEDED(store->SetValue(activatorKey, target)) && SUCCEEDED(store->Commit());
    store->Release();
    return ok;
}

bool Shortcut() {
    IShellLinkW* link = nullptr;
    IPersistFile* file = nullptr;
    bool ok = SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&link)) &&
              SUCCEEDED(link->SetPath(install::ExePath().c_str())) && SUCCEEDED(link->SetWorkingDirectory(install::Folder().c_str())) &&
              SUCCEEDED(link->SetDescription(T(L"Batería de los dispositivos inalámbricos", L"Battery of the wireless devices"))) &&
              SUCCEEDED(link->SetIconLocation(install::ExePath().c_str(), 0)) && Identify(link) &&
              SUCCEEDED(link->QueryInterface(IID_IPersistFile, (void**)&file)) && SUCCEEDED(file->Save(install::ShortcutPath().c_str(), TRUE));
    if (file) file->Release();
    if (link) link->Release();
    if (ok) SHSetLocalizedName(install::ShortcutPath().c_str(), install::ExePath().c_str(), 101);  // if it fails, the file's own is shown
    return ok;
}

void Value(const wchar_t* key, const wchar_t* name, const std::wstring& text) {
    RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_SZ, text.c_str(), (DWORD)((text.size() + 1) * sizeof(wchar_t)));
}

void Value(const wchar_t* key, const wchar_t* name, DWORD number) { RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_DWORD, &number, sizeof(number)); }

const wchar_t* Install(bool autostart) {
    if (!install::CloseRunning()) return T(L"No se ha podido cerrar la versión que está abierta.", L"The running version could not be closed.");
    CreateDirectoryW(install::Folder().c_str(), nullptr);
    if (!Extract(10, install::ExePath()) || !Extract(11, install::Folder() + L"\\LICENSE.txt")) return T(L"No se han podido copiar los archivos.", L"The files could not be copied.");
    if (!Shortcut()) return T(L"No se ha podido crear el acceso directo del menú Inicio.", L"The Start menu shortcut could not be created.");

    const std::wstring quoted = L"\"" + install::ExePath() + L"\"";
    install::SetAutostart(autostart, install::ExePath());

    Value((install::kActivatorKey + std::wstring(L"\\LocalServer32")).c_str(), nullptr, quoted);

    const wchar_t* key = install::kUninstallKey;
    Value(key, L"DisplayName", AppName());
    Value(key, L"DisplayVersion", APP_VERSION);
    Value(key, L"Publisher", APP_NAME);
    Value(key, L"DisplayIcon", install::ExePath());
    Value(key, L"InstallLocation", install::Folder());
    Value(key, L"UninstallString", quoted + L" --uninstall");
    Value(key, L"QuietUninstallString", quoted + L" --uninstall --quiet");
    Value(key, L"NoModify", 1);
    Value(key, L"NoRepair", 1);
    Value(key, L"EstimatedSize", SizeofResource(nullptr, FindResourceW(nullptr, MAKEINTRESOURCEW(10), (LPCWSTR)RT_RCDATA)) / 1024);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);  // so that Explorer does not keep the previous icon
    return nullptr;
}

void Launch() {
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(install::ExePath().c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, install::Folder().c_str(), &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR args, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    // Depending on who launches it, a space may follow (Start-Process in PowerShell 5 adds it).
    std::wstring option = args;
    option.erase(option.find_last_not_of(L" \t") + 1);
    const bool quiet = option == L"/S" || option == L"/s";
    const bool installed = GetFileAttributesW(install::ExePath().c_str()) != INVALID_FILE_ATTRIBUTES;
    // When updating, whatever was chosen is respected.
    BOOL autostart = !installed || install::Autostart();

    const std::wstring name = AppName(), title = T(L"Instalar ", L"Install ") + name, heading = installed ? name + T(L" ya está instalado", L" is already installed") : title + L" " APP_VERSION;
    if (!quiet) {
        const TASKDIALOG_BUTTON buttons[] = { { IDOK, installed ? T(L"Actualizar", L"Update") : T(L"Instalar", L"Install") }, { IDNO, T(L"Desinstalar", L"Uninstall") } };
        TASKDIALOGCONFIG dialog{};
        dialog.cbSize = sizeof(dialog);
        dialog.hInstance = inst;
        dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | (autostart ? TDF_VERIFICATION_FLAG_CHECKED : 0);
        dialog.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        dialog.pszWindowTitle = title.c_str();
        dialog.pszMainIcon = MAKEINTRESOURCEW(1);
        dialog.pszMainInstruction = heading.c_str();
        dialog.pszContent = installed ? T(L"Puedes actualizarlo a la versión " APP_VERSION L" o desinstalarlo.", L"You can update it to version " APP_VERSION L" or uninstall it.")
                                       : T(L"La batería de tus dispositivos inalámbricos, en la barra de tareas.\n\nSe instala sólo para tu usuario, sin permisos de administrador.", L"The battery of your wireless devices, on the taskbar.\n\nIt is installed only for your user, without administrator rights.");
        dialog.cButtons = installed ? 2 : 1;
        dialog.pButtons = buttons;
        dialog.nDefaultButton = IDOK;
        dialog.pszVerificationText = T(L"Iniciar con Windows", L"Start with Windows");
        int pressed = 0;
        if (FAILED(TaskDialogIndirect(&dialog, &pressed, nullptr, &autostart))) return 1;
        if (pressed == IDNO) return install::Uninstall(false);
        if (pressed != IDOK) return 1;
    }
    if (const wchar_t* error = Install(autostart)) {
        if (!quiet) MessageBoxW(nullptr, error, name.c_str(), MB_ICONERROR);
        else if (installed) Launch();  // so that a failed update does not leave the user without the app
        return 1;
    }
    Launch();
    return 0;
}
