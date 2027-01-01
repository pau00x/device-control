// Four wireless headsets of makers no other driver covers. The protocols are HeadsetControl's (GPL-3.0, lib/devices/*.hpp,
// where their owners checked them); the code is written here and untested on hardware. Only battery reads are sent.
//
// EPOS H3PRO Hybrid, dongle 1395:0303 or its USB cable 1395:0101, collection FFFF:0001 on interface 3, report 01. Words are
// 16 bits, little endian:  01 EB FE [0001][type][target][payload bytes][crc8 of the payload][group][command][values...]
//   dongle asks the headset with target 5 and gets 4 back, itself with 1 and gets 0; type 4 = request and reply
//   01/09 = headset connected, 12/03 = level. No charging flag is known.
//
// EPOS | Sennheiser GSP 370, dongle 1395:009A: its settings go over its serial port (interface 4, 921600 baud).
//   request 01 9C FC 00      reply 04 0E len 01 9C FC status level     status 0C = headset off
//
// Logitech G930, dongle 046D:0A1F, collection FF00:0001: feature report FF, level = byte 13, 44..91 for 0..100 %.
//
// Lenovo Wireless VoIP Headset, receiver 17EF:A07D, collection FF07:0222 on interface 3: feature report 24 01, answered by
// input report 27 01 [2 = 0 when the headset is linked] ... [7 = level]. No charging flag.
#include "drivers.h"
#include "ask.h"

#include <setupapi.h>
#include <initguid.h>
#include <devguid.h>

#include <algorithm>
#include <cwctype>

namespace {

constexpr USHORT kEpos = 0x1395, kH3Dongle = 0x0303, kH3Cable = 0x0101, kGsp370 = 0x009A;

DeviceStatus Headset(const wchar_t* key, const wchar_t* name, bool cable = false) {
    DeviceStatus s;
    s.key = key;
    s.name = name;
    s.kind = DeviceKind::Headset;
    s.via = cable ? L"USB cable" : L"2.4 GHz receiver";
    s.graceSec = 60;
    return s;
}

BYTE Crc8(const BYTE* p, size_t n) {
    BYTE crc = 0xFF;
    while (n--) {
        crc ^= *p++;
        for (int bit = 0; bit < 8; bit++) crc = (BYTE)(crc & 0x80 ? (crc << 1) ^ 0x07 : crc << 1);
    }
    return crc;
}

// The first value of the reply; -1 without one, -2 when the dongle says the headset is not there.
int AskH3(HidDev& d, BYTE target, BYTE group, BYTE command) {
    std::vector<BYTE> req = { 0x01, 0xEB, 0xFE, 0x01, 0x00, 0x04, 0x00, target, 0x00, 0x04, 0x00, 0x00, 0x00, group, 0x00, command, 0x00 };
    req[11] = Crc8(&req[13], 4);
    int value = -1;
    AskHid(d, req, 700, [&](const std::vector<BYTE>& r) {
        if (r.size() < 17 || r[0] != 0x01 || r[1] != 0xEB || r[2] != 0xFE || r[13] != group || r[14] || r[15] != command || r[16]) return false;
        const size_t length = r[9] | (r[10] << 8);
        if (length < 4 || 13 + length > r.size() || r[11] != Crc8(&r[13], length)) return false;
        if (target == 5 && r[7] == 1) { value = -2; return true; }
        if (r[7] != target - 1 || length != 6) return false;
        value = r[17] | (r[18] << 8);
        return true;
    });
    return value;
}

void PollH3Pro(PollContext& ctx) {
    for (USHORT pid : { kH3Cable, kH3Dongle }) {
        if (ctx.IsClaimed(kEpos, pid)) continue;
        const bool cable = pid == kH3Cable;
        for (const HidColl* c : ctx.Find(kEpos, pid, [](const HidColl& c) { return c.iface == 3 && c.page() == 0xFFFF && c.usage() == 0x0001 && c.outLen() >= 17; })) {
            HidDev d;
            if (!d.Open(*c)) continue;
            DeviceStatus s = Headset(L"epos:h3pro", L"EPOS H3PRO Hybrid", cable);
            const int linked = cable ? 1 : AskH3(d, 1, 0x01, 0x09);
            if (linked < 0) continue;
            const int level = linked ? AskH3(d, cable ? 1 : 5, 0x12, 0x03) : -2;
            s.connected = level != -2;
            s.percent = ValidLevel(level);
            if (s.connected && s.percent < 0) continue;
            ctx.Add(s, kEpos, pid);
            if (cable) ctx.Claim(kEpos, kH3Dongle);
            break;
        }
    }
}

// The serial port of a USB device, "COMn", or empty.
std::wstring PortOf(const wchar_t* hardware) {
    std::wstring port;
    HDEVINFO di = SetupDiGetClassDevsW(&GUID_DEVCLASS_PORTS, nullptr, nullptr, DIGCF_PRESENT);
    if (di == INVALID_HANDLE_VALUE) return port;
    SP_DEVINFO_DATA dd{ sizeof(dd) };
    for (DWORD i = 0; port.empty() && SetupDiEnumDeviceInfo(di, i, &dd); i++) {
        wchar_t id[512] = {};
        if (!SetupDiGetDeviceInstanceIdW(di, &dd, id, 512, nullptr)) continue;
        for (wchar_t* p = id; *p; p++) *p = (wchar_t)towupper(*p);
        if (!wcsstr(id, hardware)) continue;
        HKEY k = SetupDiOpenDevRegKey(di, &dd, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (k == INVALID_HANDLE_VALUE) continue;
        wchar_t name[32] = {};
        DWORD size = sizeof(name) - sizeof(wchar_t), type = 0;
        if (RegQueryValueExW(k, L"PortName", nullptr, &type, (BYTE*)name, &size) == ERROR_SUCCESS && type == REG_SZ) port = name;
        RegCloseKey(k);
    }
    SetupDiDestroyDeviceInfoList(di);
    return port;
}

void PollGsp370(PollContext& ctx) {
    if (ctx.IsClaimed(kEpos, kGsp370) || ctx.Find(kEpos, kGsp370, [](const HidColl&) { return true; }).empty()) return;
    const std::wstring port = PortOf(L"VID_1395&PID_009A");
    if (port.empty()) return;
    HANDLE h = CreateFileW((L"\\\\.\\" + port).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;  // EPOS Gaming Suite has it
    DCB dcb{ sizeof(dcb) };
    GetCommState(h, &dcb);
    dcb.BaudRate = 921600;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fOutxCtsFlow = dcb.fOutxDsrFlow = FALSE;
    dcb.fOutX = dcb.fInX = FALSE;
    COMMTIMEOUTS to{};
    to.ReadIntervalTimeout = 50;
    to.ReadTotalTimeoutConstant = 200;
    to.WriteTotalTimeoutConstant = 300;
    const BYTE request[] = { 0x01, 0x9C, 0xFC, 0x00 };
    DWORD n = 0;
    int status = -1, level = -1;
    if (SetCommState(h, &dcb) && SetCommTimeouts(h, &to) && PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR) &&
        WriteFile(h, request, sizeof(request), &n, nullptr) && n == sizeof(request)) {
        std::vector<BYTE> got;
        const ULONGLONG end = GetTickCount64() + 1000;
        while (status < 0 && GetTickCount64() < end) {
            BYTE buf[128];
            if (!ReadFile(h, buf, sizeof(buf), &n, nullptr)) break;
            got.insert(got.end(), buf, buf + n);
            for (size_t i = 0; i + 7 <= got.size(); i++) {
                if (got[i] != 0x04 || got[i + 1] != 0x0E || got[i + 3] != 0x01 || got[i + 4] != 0x9C || got[i + 5] != 0xFC) continue;
                if (i + 3 + got[i + 2] > got.size()) break;  // the rest is still to come
                status = got[i + 6];
                if (status == 0 && got[i + 2] >= 5) level = got[i + 7];
                break;
            }
        }
    }
    CloseHandle(h);
    if (status < 0) return;
    DeviceStatus s = Headset(L"epos:gsp370", L"EPOS | Sennheiser GSP 370");
    s.connected = status != 0x0C;
    s.percent = ValidLevel(level);
    if (s.connected && s.percent < 0) return;
    ctx.Add(s, kEpos, kGsp370);
}

void PollG930(PollContext& ctx) {
    constexpr USHORT kVid = 0x046D, kPid = 0x0A1F;
    if (ctx.IsClaimed(kVid, kPid)) return;
    for (const HidColl* c : ctx.Find(kVid, kPid, [](const HidColl& c) { return c.page() == 0xFF00 && c.usage() == 0x0001 && c.featLen() >= 14; })) {
        HidDev d;
        std::vector<BYTE> r;
        if (!d.Open(*c) && !d.OpenFeatureOnly(*c)) continue;
        if (!d.SetFeature({ 0xFF, 0x09, 0x00, 0xFD, 0xF4, 0x10, 0x05, 0xB1, 0xBF, 0xA0, 0x04 })) continue;
        bool ok = true;
        for (int i = 0; i < 3 && ok; i++) {  // the third read is the one that carries the answer
            if (i) Sleep(100);
            ok = d.GetFeature(0xFF, r) && r.size() >= 14;
        }
        if (!ok || r[13] < 40 || r[13] > 100) continue;  // not a level: the headset is off
        DeviceStatus s = Headset(L"logitech:g930", L"Logitech G930");
        s.percent = MapTo100(r[13], 44, 91);
        ctx.Add(s, kVid, kPid);
        return;
    }
}

void PollLenovoVoip(PollContext& ctx) {
    constexpr USHORT kVid = 0x17EF, kPid = 0xA07D;
    if (ctx.IsClaimed(kVid, kPid)) return;
    for (const HidColl* c : ctx.Find(kVid, kPid, [](const HidColl& c) { return c.iface == 3 && c.page() == 0xFF07 && c.usage() == 0x0222 && c.featLen() && c.inLen() >= 8; })) {
        HidDev d;
        if (!d.Open(*c)) continue;
        d.Flush();
        if (!d.SetFeature({ 0x24, 0x01 })) continue;
        const ULONGLONG end = GetTickCount64() + 1000;
        std::vector<BYTE> r;
        for (;;) {
            const int left = (int)((LONGLONG)end - (LONGLONG)GetTickCount64());
            if (left <= 0 || d.Read(r, left) < 0) return;
            if (r.size() >= 8 && r[0] == 0x27 && r[1] == 0x01) break;
        }
        DeviceStatus s = Headset(L"lenovo:a07d", L"Lenovo Wireless VoIP Headset");
        s.connected = r[2] == 0;
        if (s.connected) s.percent = ValidLevel(r[7]);
        ctx.Add(s, kVid, kPid);
        return;
    }
}

}  // namespace

void PollMoreHeadsets(PollContext& ctx) {
    PollH3Pro(ctx);
    PollGsp370(ctx);
    PollG930(ctx);
    PollLenovoVoip(ctx);
}
