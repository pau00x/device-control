#include <winsock2.h>
#include <ws2bth.h>

#include "noise_control.h"
#include "noise_protocol.h"

#include <setupapi.h>
#include <initguid.h>
#include <devpkey.h>

#include <cwchar>
#include <map>

#include "drivers/airpods_aap.h"
#include "drivers/drivers.h"
#include "hid.h"

namespace noise {
namespace {

const DEVPROPKEY kIsConnected = { { 0x83DA6326, 0x97A6, 0x4088, { 0x94, 0x53, 0xA1, 0x92, 0x3F, 0x57, 0x3B, 0x29 } }, 15 };

const DEVPROPKEY kService = { { 0x2BD67D8B, 0x8BEB, 0x48D5, { 0x87, 0xE0, 0x6C, 0xDA, 0x34, 0x28, 0x04, 0x0A } }, 2 };

struct Found {
    ULONGLONG address = 0;
    std::wstring name;
    std::vector<GUID> soundcore;  // Soundcore has a service of its own per model
};

std::wstring Container(const GUID& g) {
    wchar_t text[40];
    swprintf(text, 40, L"{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}", (unsigned long)g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3], g.Data4[4],
             g.Data4[5], g.Data4[6], g.Data4[7]);
    return text;
}

bool IsSoundcore(const GUID& g) {
    static const BYTE rest[] = { 0xBD, 0x80, 0xD6, 0x83, 0x2E };
    return g.Data1 == 0x0CF12D31 && g.Data2 == 0xFAC3 && g.Data3 == 0x4553 && !memcmp(g.Data4, rest, sizeof(rest)) && (g.Data4[5] & 0xF0) == 0x70;
}

// The connected Bluetooth device behind a key: by its address, by its container or, for the AirPods, by its name.
bool Find(const std::wstring& key, const std::wstring& name, Found& out) {
    HDEVINFO di = SetupDiGetClassDevsW(nullptr, L"BTHENUM", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (di == INVALID_HANDLE_VALUE) return false;
    const std::wstring wanted = Lower(key);
    std::wstring hex;
    SP_DEVINFO_DATA dd{ sizeof(dd) };
    for (DWORD i = 0; SetupDiEnumDeviceInfo(di, i, &dd); i++) {
        wchar_t id[512];
        if (!SetupDiGetDeviceInstanceIdW(di, &dd, id, 512, nullptr)) continue;
        DEVPROPTYPE t;
        if (_wcsnicmp(id, L"BTHENUM\\DEV_", 12)) continue;
        const std::wstring address = Lower(std::wstring(id + 12, wcsnlen(id + 12, 12)));
        DEVPROP_BOOLEAN connected = DEVPROP_FALSE;
        if (address.size() != 12 || !SetupDiGetDevicePropertyW(di, &dd, &kIsConnected, &t, (PBYTE)&connected, sizeof(connected), nullptr, 0) || t != DEVPROP_TYPE_BOOLEAN || connected == DEVPROP_FALSE)
            continue;  // calling one that is not connected would only make it wait
        wchar_t friendly[256] = {};
        if (!SetupDiGetDevicePropertyW(di, &dd, &DEVPKEY_Device_FriendlyName, &t, (PBYTE)friendly, sizeof(friendly) - sizeof(wchar_t), nullptr, 0) || t != DEVPROP_TYPE_STRING) continue;
        GUID container{};
        SetupDiGetDevicePropertyW(di, &dd, &DEVPKEY_Device_ContainerId, &t, (PBYTE)&container, sizeof(container), nullptr, 0);
        const bool same = wanted.find(address) != std::wstring::npos || wanted.find(Container(container)) != std::wstring::npos;
        if (!same && (wanted.rfind(L"airpods:", 0) != 0 || name != friendly)) continue;
        hex = address;
        out.address = wcstoull(address.c_str(), nullptr, 16);
        out.name = friendly;
        if (same) break;
    }
    if (!hex.empty()) {  // BTHENUM\{service}_...\...&<address>_C00000000
        for (DWORD i = 0; SetupDiEnumDeviceInfo(di, i, &dd); i++) {
            wchar_t id[512];
            DEVPROPTYPE t;
            GUID service;
            if (!SetupDiGetDeviceInstanceIdW(di, &dd, id, 512, nullptr) || Lower(id).find(hex) == std::wstring::npos) continue;
            if (SetupDiGetDevicePropertyW(di, &dd, &kService, &t, (PBYTE)&service, sizeof(service), nullptr, 0) && t == DEVPROP_TYPE_GUID && IsSoundcore(service)) out.soundcore.push_back(service);
        }
    }
    SetupDiDestroyDeviceInfoList(di);
    return out.address != 0;
}

// ---- Bluetooth ----------------------------------------------------------------------------------------------

class Socket : public Link {
public:
    ~Socket() override { Close(); }
    bool Open(ULONGLONG address, const GUID& service) {
        static const bool ready = [] { WSADATA data; return WSAStartup(MAKEWORD(2, 2), &data) == 0; }();
        Close();
        if (!ready || (s_ = socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM)) == INVALID_SOCKET) return false;
        u_long on = 1;
        ioctlsocket(s_, FIONBIO, &on);
        SOCKADDR_BTH to{};
        to.addressFamily = AF_BTH;
        to.btAddr = address;
        to.serviceClassId = service;  // Windows finds the channel
        if (connect(s_, (sockaddr*)&to, sizeof(to)) == 0 || (WSAGetLastError() == WSAEWOULDBLOCK && Wait(true, 4000))) return true;
        Close();
        return false;
    }
    void Close() {
        if (s_ != INVALID_SOCKET) closesocket(s_);
        s_ = INVALID_SOCKET;
    }
    bool Send(const Bytes& data) override {
        for (size_t sent = 0; sent < data.size();) {
            if (!Wait(true, 1000)) return false;
            const int n = send(s_, (const char*)data.data() + sent, (int)(data.size() - sent), 0);
            if (n <= 0) return false;
            sent += n;
        }
        return true;
    }
    bool Receive(Bytes& data, int ms) override {
        char chunk[512];
        if (!Wait(false, ms)) return false;
        const int n = recv(s_, chunk, sizeof(chunk), 0);
        if (n <= 0) return false;
        data.insert(data.end(), chunk, chunk + n);
        return true;
    }

private:
    bool Wait(bool write, int ms) {
        fd_set set, bad;
        FD_ZERO(&set);
        FD_ZERO(&bad);
        FD_SET(s_, &set);
        FD_SET(s_, &bad);
        timeval limit{ ms / 1000, (ms % 1000) * 1000 };
        return select(0, write ? nullptr : &set, write ? &set : nullptr, &bad, &limit) > 0 && FD_ISSET(s_, &set) && !FD_ISSET(s_, &bad);
    }
    SOCKET s_ = INVALID_SOCKET;
};

std::vector<GUID> Services(const Family& family, const Found& found) {
    static const GUID spp = { 0x00001101, 0x0000, 0x1000, { 0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB } };
    static const GUID sppOld = { 0x00001102, 0x0000, 0x1000, { 0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFD } };
    static const GUID sonyOne = { 0x96CC203E, 0x5068, 0x46AD, { 0xB3, 0x2D, 0xE3, 0x16, 0xF5, 0xE0, 0x69, 0xBA } };
    static const GUID sonyTwo = { 0x956C7B26, 0xD49A, 0x4BA8, { 0xB0, 0x3F, 0xB1, 0x7D, 0x39, 0x3C, 0xB6, 0xE2 } };
    static const GUID galaxy = { 0x2E73A4AD, 0x332D, 0x41FC, { 0x90, 0xE2, 0x16, 0xBE, 0xF0, 0x65, 0x23, 0xF2 } };
    static const GUID nothing = { 0xAEAC4A03, 0xDFF5, 0x498F, { 0x84, 0x3A, 0x34, 0x48, 0x7C, 0xF1, 0x33, 0xEB } };
    static const GUID buds = { 0xA2129FF3, 0x081B, 0x4C45, { 0x8A, 0xFE, 0x46, 0x9D, 0x9C, 0x48, 0x42, 0xEC } };
    static const GUID headset = { 0x1DDCE62A, 0xECB1, 0x4455, { 0x81, 0x53, 0x07, 0x43, 0xC8, 0x7A, 0xEC, 0x9F } };
    static const GUID oppo = { 0x0000079A, 0xD102, 0x11E1, { 0x9B, 0x23, 0x00, 0x02, 0x5B, 0x00, 0xA5, 0xA5 } };
    static const GUID gaia = { 0x00001107, 0xD102, 0x11E1, { 0x9B, 0x23, 0x00, 0x02, 0x5B, 0x00, 0xA5, 0xA5 } };
    std::vector<GUID> out;
    for (Service s : family.services) {
        switch (s) {
            case Service::Spp: out.push_back(spp); break;
            case Service::SppOld: out.push_back(sppOld); break;
            case Service::SonyOne: out.push_back(sonyOne); break;
            case Service::SonyTwo: out.push_back(sonyTwo); break;
            case Service::Galaxy: out.push_back(galaxy); break;
            case Service::Nothing: out.push_back(nothing); break;
            case Service::SennheiserBuds: out.push_back(buds); break;
            case Service::SennheiserHeadset: out.push_back(headset); break;
            case Service::Oppo: out.push_back(oppo); break;
            case Service::Gaia: out.push_back(gaia); break;
            case Service::Soundcore: out.insert(out.end(), found.soundcore.begin(), found.soundcore.end()); break;
        }
    }
    return out;
}

bool OverBluetooth(const Found& found, unsigned want, State& state) {
    const Family family = FamilyOf(found.name);
    if (!family.make) return false;
    static std::map<ULONGLONG, int> strengths;  // only one of these runs at a time
    int& strength = strengths[found.address];
    const std::vector<GUID> services = Services(family, found);
    // They take one link at a time, and the battery reading may be using it.
    for (int attempt = 0; attempt < 2; attempt++) {
        if (attempt) Sleep(1500);
        bool opened = false;
        for (const GUID& service : services) {
            Socket link;
            if (!link.Open(found.address, service)) continue;
            opened = true;
            const auto headphones = family.make(Lower(found.name));
            const Outcome outcome = Talk(*headphones, link, want, state, strength);
            if (outcome == Outcome::Done) return true;
            if (outcome == Outcome::Failed) continue;
            link.Close();
            Sleep(500);
            const auto again = family.make(Lower(found.name));
            return link.Open(found.address, service) && again->Read(link, state, strength);
        }
        if (opened) return false;  // they listened, and it is not theirs
    }
    return false;
}

// AirPods and Beats: over the session that already reads their battery, which needs a driver Windows does not have.
bool OverAap(ULONGLONG address, const std::wstring& key, unsigned want, State& state) {
    static const unsigned modes[] = { None, Off, Cancelling, Transparency, Adaptive };
    airpods_aap::Snapshot snap;
    if (!airpods_aap::GetSession(address, snap) || snap.noise < 1 || snap.noise > 4) return false;
    // Adaptive: AirPods Pro 2 (both cases), Pro 3 and AirPods 4 with noise cancelling.
    bool adaptive = snap.noise == 4;
    for (const wchar_t* pid : { L":2014", L":2024", L":2027", L":201b" }) adaptive |= Lower(key).find(pid) != std::wstring::npos;
    state = { Off | Transparency | Cancelling | (adaptive ? Adaptive : 0u), modes[snap.noise] };
    if (!want || want == state.mode) return true;
    if (!(want & state.modes)) return false;
    uint8_t value = 1;
    while (modes[value] != want) value++;
    if (!airpods_aap::SetNoise(address, value)) return false;
    for (int n = 0; n < 20 && state.mode != want; n++) {
        Sleep(100);
        if (!airpods_aap::GetSession(address, snap)) return false;
        if (snap.noise >= 1 && snap.noise <= 4) state.mode = modes[snap.noise];
    }
    return true;
}

// ---- USB receivers ------------------------------------------------------------------------------------------

// SteelSeries: the state (B0) carries the mode, 0 off, 1 transparency, 2 cancelling, and BD sets it.
// Nova Pro Wireless with report 06, Elite and Omni with 01, and GameBuds without number.
bool SteelSeries(USHORT pid, unsigned want, State& state) {
    BYTE report = 0;
    size_t at = 9;
    int iface = -1;
    switch (pid) {
        case 0x12E0: case 0x12E5: case 0x225D: report = 0x06, at = 10, iface = 4; break;
        case 0x2244: case 0x2270: case 0x2290: report = 0x01, at = 10, iface = 3; break;
        case 0x230A: case 0x2317: break;
        default: return false;
    }
    for (const HidColl& c : EnumHid()) {
        if (c.vid != 0x1038 || c.pid != pid || !c.outLen() || c.page() < 0xFF00 || (iface >= 0 && c.iface >= 0 && c.iface != iface)) continue;
        HidDev d;
        if (!d.Open(c)) continue;
        auto read = [&](unsigned& mode) {
            std::vector<BYTE> ask(c.outLen(), 0), r;
            ask[0] = report;
            ask[1] = 0xB0;
            d.Flush();
            if (!d.Write(ask)) return false;
            const ULONGLONG end = GetTickCount64() + 800;
            for (;;) {
                const LONGLONG left = (LONGLONG)(end - GetTickCount64());
                if (left <= 0 || d.Read(r, (int)left) <= 0) return false;
                const bool ours = report ? r.size() > at && r[0] == report && r[1] == 0xB0 : r.size() > at && r[0] == 0xB0;
                if (!ours) continue;
                if (r[at] > 2) return false;
                mode = r[at] == 0 ? Off : r[at] == 1 ? Transparency : Cancelling;
                return true;
            }
        };
        state.modes = Off | Transparency | Cancelling;
        if (c.outLen() < 4 || !read(state.mode)) continue;
        if (!want || want == state.mode) return true;
        if (!(want & state.modes)) return false;
        std::vector<BYTE> set(c.outLen(), 0);
        set[0] = report;
        set[1] = 0xBD;
        set[2] = want == Off ? 0 : want == Transparency ? 1 : 2;
        if (!d.Write(set)) return false;
        for (int n = 0; n < 5; n++) {
            Sleep(150);
            if (read(state.mode) && state.mode == want) break;
        }
        return true;
    }
    return false;
}

// Sony INZONE: [0 off, 1 cancelling, 2 ambient] [level] [..] [focus], all of it back when setting.
bool Inzone(USHORT pid, unsigned want, State& state) {
    constexpr BYTE kAmbient = 0x41, kGet = 0x01, kSet = 0x02;
    std::vector<BYTE> now;
    auto read = [&] {
        if (!AskSonyInzone(pid, kAmbient, kGet, {}, now) || now.size() < 4 || now[0] > 2) return false;
        state = { Off | Transparency | Cancelling, now[0] == 0 ? Off : now[0] == 1 ? Cancelling : Transparency };
        return true;
    };
    if (!read()) return false;
    if (!want || want == state.mode) return true;
    if (!(want & state.modes)) return false;
    std::vector<BYTE> set(now.begin(), now.begin() + 4), reply;
    set[0] = want == Off ? 0 : want == Cancelling ? 1 : 2;
    AskSonyInzone(pid, kAmbient, kSet, set, reply);
    for (int n = 0; n < 5; n++) {
        Sleep(150);
        if (read() && state.mode == want) break;
    }
    return true;
}

}  // namespace

bool Control(const std::wstring& key, const std::wstring& name, unsigned want, State& state) {
    state = {};
    const size_t colon = key.find(L':');
    const std::wstring driver = key.substr(0, colon);
    const USHORT pid = colon == std::wstring::npos ? 0 : (USHORT)wcstoul(key.c_str() + colon + 1, nullptr, 16);
    if (driver == L"steelseries") return SteelSeries(pid, want, state);
    if (driver == L"inzone") return Inzone(pid, want, state);
    Found found;
    if (!Find(key, name, found)) return false;
    return driver == L"airpods" ? OverAap(found.address, key, want, state) : OverBluetooth(found, want, state);
}

}  // namespace noise
