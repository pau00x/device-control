#include "printers.h"

#include <initguid.h>
#include <cfgmgr32.h>
#include <devpropdef.h>
#include <winhttp.h>
#include <winspool.h>

#include <algorithm>
#include <cwctype>
#include <map>
#include <memory>

#include "language.h"

namespace {

std::wstring Lower(std::wstring s) {
    for (wchar_t& c : s) c = (wchar_t)towlower(c);
    return s;
}

std::wstring Wide(const std::string& s) {
    std::wstring out(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), (int)out.size());
    return out;
}

std::wstring PortValue(const std::wstring& key, const wchar_t* name) {
    wchar_t text[256];
    DWORD size = sizeof(text);
    const std::wstring path = L"SYSTEM\\CurrentControlSet\\Control\\Print\\Monitors\\" + key;
    return RegGetValueW(HKEY_LOCAL_MACHINE, path.c_str(), name, RRF_RT_REG_SZ, nullptr, text, &size) ? L"" : text;
}

// Windows keeps track of WSD printers even if their address changes, but it only notes it in their device.
std::wstring AddressOfDevice(const std::wstring& uuid) {
    const DEVPROPKEY address = { { 0x656a3bb3, 0xecc0, 0x43fd, { 0x84, 0x77, 0x4a, 0xe0, 0x40, 0x4a, 0x96, 0xcd } }, 12297 };
    const wchar_t* provider = L"SWD\\DAFWSDProvider";
    ULONG count = 0;
    if (uuid.empty() || CM_Get_Device_ID_List_SizeW(&count, provider, CM_GETIDLIST_FILTER_ENUMERATOR) || !count) return {};
    std::vector<wchar_t> ids(count + 1);
    if (CM_Get_Device_ID_ListW(provider, ids.data(), count, CM_GETIDLIST_FILTER_ENUMERATOR)) return {};
    for (wchar_t* id = ids.data(); *id; id += wcslen(id) + 1) {
        DEVINST device;
        if (Lower(id).find(Lower(uuid)) == std::wstring::npos || CM_Locate_DevNodeW(&device, id, CM_LOCATE_DEVNODE_PHANTOM)) continue;
        wchar_t text[256]{};
        ULONG size = sizeof(text) - sizeof(wchar_t);
        DEVPROPTYPE type = 0;
        if (!CM_Get_DevNode_PropertyW(device, &address, &type, (BYTE*)text, &size, 0) && (type == DEVPROP_TYPE_STRING || type == DEVPROP_TYPE_STRING_LIST) && *text) return text;  // the first one, if there are several
    }
    return {};
}

std::wstring AddressOfPort(const std::wstring& port) {
    if (const size_t at = port.find(L"://"); at != std::wstring::npos) return port.substr(at + 3, port.find_first_of(L":/", at + 3) - at - 3);
    if (const std::wstring uuid = PortValue(L"WSD Port\\Ports\\" + port, L"Printer UUID"); !uuid.empty()) return AddressOfDevice(uuid);
    const std::wstring tcp = L"Standard TCP/IP Port\\Ports\\" + port, host = PortValue(tcp, L"HostName");
    return host.empty() ? PortValue(tcp, L"IPAddress") : host;
}

// ---- IPP ----------------------------------------------------------------------------------------------------

using Attributes = std::map<std::string, std::vector<std::string>>;  // numbers, in their 4 bytes

std::string Request(const std::wstring& address, const std::wstring& path) {
    std::string out("\x01\x01\x00\x0B\x00\x00\x00\x01\x01", 9);  // IPP 1.1, Get-Printer-Attributes
    auto add = [&](char tag, const std::string& name, const std::string& value) {
        out += tag;
        for (const std::string& part : { name, value }) out += (char)(part.size() >> 8), out += (char)part.size(), out += part;
    };
    std::string uri = "ipp://";
    for (wchar_t c : address + path) uri += (char)c;
    add(0x47, "attributes-charset", "utf-8");
    add(0x48, "attributes-natural-language", "en");
    add(0x45, "printer-uri", uri);
    bool first = true;
    for (const char* name : { "printer-state", "printer-state-reasons", "printer-make-and-model", "queued-job-count", "marker-names", "marker-types", "marker-levels" })
        add(0x44, first ? "requested-attributes" : "", name), first = false;
    return out + '\x03';
}

Attributes Parse(const std::string& in) {
    Attributes out;
    if (in.size() < 8 || (BYTE)in[2] >= 4) return out;  // the status: from 0x0400 on, errors
    size_t i = 8;
    std::string name;
    auto text = [&](std::string& to) {
        if (i + 2 > in.size()) return false;
        const size_t n = (BYTE)in[i] << 8 | (BYTE)in[i + 1];
        if (i + 2 + n > in.size()) return false;
        to = in.substr(i + 2, n);
        i += 2 + n;
        return true;
    };
    while (i < in.size()) {
        const BYTE tag = in[i++];
        if (tag == 3) break;
        if (tag < 0x10) continue;
        std::string key, value;
        if (!text(key) || !text(value)) break;
        if (!key.empty()) name = key;
        out[name].push_back(value);
    }
    return out;
}

Attributes Ask(const std::wstring& address, int patience) {
    Attributes out;
    struct Close { void operator()(void* h) const { WinHttpCloseHandle(h); } };
    using Handle = std::unique_ptr<void, Close>;
    Handle session(WinHttpOpen(L"DeviceControl", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0));
    if (!session) return out;
    WinHttpSetTimeouts(session.get(), patience, patience, 2000, 3000);
    Handle server(WinHttpConnect(session.get(), address.c_str(), 631, 0));
    if (!server) return out;
    for (const wchar_t* path : { L"/ipp/print", L"/ipp/printer" }) {
        Handle request(WinHttpOpenRequest(server.get(), L"POST", path, nullptr, nullptr, nullptr, 0));
        std::string body = Request(address, path);
        if (!request || !WinHttpSendRequest(request.get(), L"Content-Type: application/ipp", (DWORD)-1, body.data(), (DWORD)body.size(), (DWORD)body.size(), 0) ||
            !WinHttpReceiveResponse(request.get(), nullptr)) return out;
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr);
        if (status != 200) continue;
        std::string answer;
        char piece[4096];
        for (DWORD got = 0; WinHttpReadData(request.get(), piece, sizeof(piece), &got) && got && answer.size() < 65536;) answer.append(piece, got);
        out = Parse(answer);
        if (!out.empty()) return out;
    }
    return out;
}

int Number(const Attributes& all, const char* name, size_t at, int fallback) {
    const auto found = all.find(name);
    if (found == all.end() || at >= found->second.size() || found->second[at].size() != 4) return fallback;
    const std::string& v = found->second[at];
    return (int)((DWORD)(BYTE)v[0] << 24 | (BYTE)v[1] << 16 | (BYTE)v[2] << 8 | (BYTE)v[3]);
}

std::string Text(const Attributes& all, const char* name, size_t at) {
    const auto found = all.find(name);
    return found == all.end() || at >= found->second.size() ? "" : found->second[at];
}

// "black cartridge", "toner-cartridge" -> "Tóner negro", "Black toner"
std::wstring SupplyName(const std::string& name, const std::string& type) {
    const std::wstring n = Lower(Wide(name)), t = Lower(Wide(type));
    auto has = [&](const wchar_t* word) { return n.find(word) != std::wstring::npos || t.find(word) != std::wstring::npos; };
    if (has(L"opc") || has(L"drum")) return T(L"Tambor", L"Drum");
    if (has(L"fuser")) return T(L"Fusor", L"Fuser");
    const bool ink = has(L"ink");
    if (has(L"tri-color") || has(L"tricolor") || (has(L"cyan") && has(L"yellow"))) return ink ? T(L"Tinta de color", L"Color ink") : T(L"Tóner de color", L"Color toner");
    if (has(L"black")) return ink ? T(L"Tinta negra", L"Black ink") : T(L"Tóner negro", L"Black toner");
    if (has(L"cyan")) return ink ? T(L"Tinta cian", L"Cyan ink") : T(L"Tóner cian", L"Cyan toner");
    if (has(L"magenta")) return ink ? T(L"Tinta magenta", L"Magenta ink") : T(L"Tóner magenta", L"Magenta toner");
    if (has(L"yellow")) return ink ? T(L"Tinta amarilla", L"Yellow ink") : T(L"Tóner amarillo", L"Yellow toner");
    return name.empty() ? ink ? T(L"Tinta", L"Ink") : T(L"Tóner", L"Toner") : Wide(name);
}

// What prevents printing goes before what only warns.
std::wstring Problem(const Attributes& all) {
    const auto found = all.find("printer-state-reasons");
    if (found == all.end()) return {};
    static const std::pair<const char*, const wchar_t*> known[] = {
        { "media-jam", T(L"Atasco de papel", L"Paper jam") }, { "cover-open", T(L"Tapa abierta", L"Cover open") }, { "door-open", T(L"Puerta abierta", L"Door open") }, { "interlock-open", T(L"Puerta abierta", L"Door open") },
        { "media-empty", T(L"Sin papel", L"Out of paper") }, { "media-needed", T(L"Sin papel", L"Out of paper") }, { "input-tray-missing", T(L"Falta una bandeja", L"Tray missing") },
        { "toner-empty", T(L"Sin tóner", L"Out of toner") }, { "marker-supply-empty", T(L"Cartucho vacío", L"Cartridge empty") }, { "marker-supply-missing", T(L"Falta un cartucho", L"Cartridge missing") },
        { "output-area-full", T(L"Salida llena", L"Output full") }, { "marker-waste-full", T(L"Depósito de residuos lleno", L"Waste container full") }, { "paused", T(L"En pausa", L"Paused") },
        { "media-low", T(L"Queda poco papel", L"Paper low") }, { "toner-low", T(L"Queda poco tóner", L"Toner low") }, { "marker-supply-low", T(L"Queda poca tinta o tóner", L"Ink or toner low") },
    };
    for (auto [reason, text] : known)
        for (const std::string& each : found->second)
            if (!each.compare(0, strlen(reason), reason)) return text;
    return {};
}

// ---- Windows queue ------------------------------------------------------------------------------------------

std::wstring SpoolerStatus(DWORD s) {
    static const std::pair<DWORD, const wchar_t*> known[] = {
        { PRINTER_STATUS_PAPER_JAM, T(L"Atasco de papel", L"Paper jam") }, { PRINTER_STATUS_DOOR_OPEN, T(L"Puerta abierta", L"Door open") }, { PRINTER_STATUS_PAPER_OUT, T(L"Sin papel", L"Out of paper") },
        { PRINTER_STATUS_PAPER_PROBLEM, T(L"Problema con el papel", L"Paper problem") }, { PRINTER_STATUS_NO_TONER, T(L"Sin tóner", L"Out of toner") }, { PRINTER_STATUS_OUTPUT_BIN_FULL, T(L"Salida llena", L"Output full") },
        { PRINTER_STATUS_USER_INTERVENTION, T(L"Necesita atención", L"Needs attention") }, { PRINTER_STATUS_ERROR, L"Error" }, { PRINTER_STATUS_PAUSED, T(L"En pausa", L"Paused") },
        { PRINTER_STATUS_PRINTING | PRINTER_STATUS_PROCESSING, T(L"Imprimiendo", L"Printing") }, { PRINTER_STATUS_TONER_LOW, T(L"Queda poco tóner", L"Toner low") },
    };
    for (auto [bits, text] : known)
        if (s & bits) return text;
    return printers::Ready();
}

bool IsVirtual(const PRINTER_INFO_2W& p) {
    const std::wstring port = Lower(p.pPortName ? p.pPortName : L""), driver = Lower(p.pDriverName ? p.pDriverName : L"");
    for (const wchar_t* word : { L"portprompt:", L"nul:", L"file:", L"xpsport:", L"shrfax:", L"onenote", L"pdf" })
        if (port.find(word) != std::wstring::npos) return true;
    for (const wchar_t* word : { L"print to pdf", L"xps document", L"onenote", L"pdf", L"fax" })
        if (driver.find(word) != std::wstring::npos) return true;
    return false;
}

struct Found {
    Printer printer;
    std::wstring address;
    bool offline = false;
};

// "HPA91CA5 (HP LaserJet Pro M404-M405)" -> "HP LaserJet Pro M404-M405"; a name set by the user is respected.
std::wstring CleanName(const std::wstring& queue, const std::wstring& driver) {
    const size_t open = queue.find(L" (");
    if (open == std::wstring::npos || queue.back() != L')') return queue;
    const std::wstring inside = queue.substr(open + 2, queue.size() - open - 3);
    return Lower(driver).find(Lower(inside)) != std::wstring::npos ? inside : queue;
}

std::vector<Found> Queues() {
    std::vector<Found> out;
    DWORD bytes = 0, count = 0;
    const DWORD which = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
    EnumPrintersW(which, nullptr, 2, nullptr, 0, &bytes, &count);
    std::vector<ULONGLONG> buffer(bytes / sizeof(ULONGLONG) + 1);
    if (!bytes || !EnumPrintersW(which, nullptr, 2, (BYTE*)buffer.data(), bytes, &bytes, &count)) return out;
    wchar_t standard[512]{};
    DWORD size = 512;
    GetDefaultPrinterW(standard, &size);
    const auto* all = (const PRINTER_INFO_2W*)buffer.data();
    for (DWORD i = 0; i < count; i++) {
        const PRINTER_INFO_2W& p = all[i];
        if (!p.pPrinterName || IsVirtual(p)) continue;
        Found f;
        f.printer.queue = p.pPrinterName;
        f.printer.name = CleanName(p.pPrinterName, p.pDriverName ? p.pDriverName : L"");
        f.printer.jobs = (int)p.cJobs;
        f.printer.standard = f.printer.queue == standard;
        f.printer.status = SpoolerStatus(p.Status);
        const std::wstring port = p.pPortName ? p.pPortName : L"";
        f.address = AddressOfPort(port);
        f.printer.link = !f.address.empty() ? T(L"Red · ", L"Network · ") + f.address : !Lower(port).compare(0, 3, L"usb") ? L"USB" : L"";
        f.offline = (p.Status & (PRINTER_STATUS_OFFLINE | PRINTER_STATUS_NOT_AVAILABLE | PRINTER_STATUS_SERVER_UNKNOWN)) || (p.Attributes & PRINTER_ATTRIBUTE_WORK_OFFLINE);
        out.push_back(std::move(f));
    }
    return out;
}

// Windows takes a while to notice it was switched on or off: if the printer itself answers, it is there.
void Complete(Found& f) {
    if (f.address.empty()) return;
    const Attributes all = Ask(f.address, f.offline ? 1000 : 2000);
    if (all.empty()) return;
    f.offline = false;
    Printer& p = f.printer;
    p.jobs = std::max(p.jobs, Number(all, "queued-job-count", 0, 0));
    const int state = Number(all, "printer-state", 0, 3);
    const std::wstring problem = Problem(all);
    p.status = !problem.empty() ? problem : state == 4 ? T(L"Imprimiendo", L"Printing") : state == 5 ? T(L"Detenida", L"Stopped") : printers::Ready();
    const auto levels = all.find("marker-levels");
    p.supplies.clear();
    for (size_t i = 0; levels != all.end() && i < levels->second.size(); i++) {
        const std::string type = Text(all, "marker-types", i), name = Text(all, "marker-names", i);
        if (type.find("waste") != std::string::npos || name.find("aste") != std::string::npos) continue;  // there the level goes the other way round
        const int level = Number(all, "marker-levels", i, -1);
        p.supplies.push_back({ SupplyName(name, type), level < 0 ? -1 : std::min(level, 100) });
    }
}

struct Target {
    HWND wnd;
    UINT msg;
};
volatile LONG g_busy;

DWORD WINAPI Work(void* parameter) {
    const std::unique_ptr<Target> to((Target*)parameter);
    auto post = [&](std::vector<Printer> found, bool partial) {
        auto list = std::make_unique<std::vector<Printer>>(std::move(found));
        if (PostMessageW(to->wnd, to->msg, partial, (LPARAM)list.get())) list.release();
    };
    std::vector<Printer> all = printers::Read([&](std::vector<Printer> ready) { post(std::move(ready), true); });
    InterlockedExchange(&g_busy, 0);
    post(std::move(all), false);
    return 0;
}

DWORD WINAPI CompleteOne(void* found) {
    Complete(*(Found*)found);
    return 0;
}

}  // namespace

int Printer::Lowest() const {
    int least = -1;
    for (const Supply& s : supplies)
        if (s.percent >= 0 && (least < 0 || s.percent < least)) least = s.percent;
    return least;
}

std::wstring Printer::LowestKind() const {
    const int least = Lowest();
    for (const Supply& s : supplies)
        if (s.percent == least) {
            const size_t last = s.name.rfind(L' ');  // in English the kind goes at the end
            const std::wstring end = last == std::wstring::npos ? L"" : s.name.substr(last + 1);
            return end == L"ink" ? L"Ink" : end == L"toner" ? L"Toner" : s.name.substr(0, s.name.find(L' '));
        }
    return {};
}

namespace printers {

const wchar_t* Ready() { return T(L"Lista", L"Ready"); }

std::vector<Printer> Read(const std::function<void(std::vector<Printer>)>& early) {
    std::vector<Found> found = Queues();
    std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.printer.standard > b.printer.standard; });
    std::vector<Found*> on, off;
    for (Found& f : found) (f.offline ? off : on).push_back(&f);
    // Each one on its own thread, and the ones that are off apart: they take a while to be given up on.
    auto start = [](const std::vector<Found*>& list) {
        std::vector<HANDLE> threads;
        for (size_t i = 0; i < list.size() && i < MAXIMUM_WAIT_OBJECTS; i++)
            if (HANDLE thread = CreateThread(nullptr, 0, CompleteOne, list[i], 0, nullptr)) threads.push_back(thread);
        return threads;
    };
    auto wait = [](const std::vector<HANDLE>& threads) {
        if (!threads.empty()) WaitForMultipleObjects((DWORD)threads.size(), threads.data(), TRUE, INFINITE);
        for (HANDLE thread : threads) CloseHandle(thread);
    };
    const std::vector<HANDLE> first = start(on), second = start(off);
    wait(first);
    if (early && !off.empty()) {
        std::vector<Printer> ready;
        for (const Found* f : on) ready.push_back(f->printer);
        early(std::move(ready));
    }
    wait(second);
    std::vector<Printer> out;
    for (Found& f : found)
        if (!f.offline) out.push_back(std::move(f.printer));  // disconnected printers are not shown
    return out;
}

void Refresh(HWND wnd, UINT msg) {
    if (InterlockedExchange(&g_busy, 1)) return;
    Target* to = new Target{ wnd, msg };
    if (HANDLE thread = CreateThread(nullptr, 0, Work, to, 0, nullptr)) CloseHandle(thread);
    else delete to, InterlockedExchange(&g_busy, 0);
}

}  // namespace printers
