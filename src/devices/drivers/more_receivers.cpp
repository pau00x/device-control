// Devices with a small exchange of their own, one table row per exact USB id. Each reader sends only the
// read-only request the vendor's own software uses, and takes nothing but a reply of the right shape, so a
// product that speaks something else shows nothing. Nothing here was tested on the hardware by this project.
//
// Protocols from:
//   [O] Octans, github.com/s0ng1v/Octans (GPL-3.0), engine/family_request.c and prototable.h.
//   [B] battery-hub, github.com/battery-hub/battery-hub (MIT), src/main/hid/drivers/table.js.
//   [V] vigil-watt, github.com/evren-oct/vigil-watt (MIT), docs/hardware/brands.
//
// Two kinds of device: the ones that are asked, and the ones that only push (Listen): their handle stays open
// between polls so the reports queue up, and the newest one counts.
#include "drivers.h"
#include "ask.h"
#include "family_readers.h"

#include <algorithm>
#include <map>
#include <memory>

namespace {

using Bytes = std::vector<BYTE>;

constexpr const wchar_t* kDongle = L"2.4 GHz receiver";
constexpr const wchar_t* kUsb = L"USB cable";
constexpr const wchar_t* kBt = L"Bluetooth";
constexpr DeviceKind MOUSE = DeviceKind::Mouse, KEYS = DeviceKind::Keyboard, HEAD = DeviceKind::Headset, PAD = DeviceKind::Gamepad;

struct Row;
using Reader = bool (*)(HidDev&, const Row&, DeviceStatus&);
using Decoder = bool (*)(const Bytes&, DeviceStatus&);

// Lengths count the report id, as Windows gives them. 0 = any.
struct Channel { USHORT page, usage; int iface; USHORT in, out, feat; bool anyUsage = false; USHORT altPage = 0; };

struct Row {
    USHORT vid, pid;
    const wchar_t* name;
    DeviceKind kind;
    const wchar_t* via;
    const Channel* channel;
    Reader read;       // asks for the level
    Decoder listen;    // or takes it from pushed reports
};

bool Cable(const Row& r) { return r.via == kUsb; }
bool IsLevel(int v) { return v >= 1 && v <= 100; }

BYTE Sum(const Bytes& b, size_t from, size_t to) {  // [from, to)
    unsigned sum = 0;
    for (size_t i = from; i < to && i < b.size(); i++) sum += b[i];
    return (BYTE)sum;
}

// One feature request and its reply, read up to `tries` times.
template <class Accept>
bool AskFeature(HidDev& d, const Bytes& req, int waitMs, int tries, Accept accept) {
    if (!d.SetFeature(req)) return false;
    for (int i = 0; i < tries; i++) {
        Sleep((DWORD)waitMs);
        Bytes r;
        if (d.GetFeature(req[0], r) && accept(r)) return true;
    }
    return false;
}

// ---- mice --------------------------------------------------------------------------------------

// Scyrox [O]: 08 2E, last byte = sum. Reply: 4 level, 5 charging, 6 linked, 12..15 the paired mouse's own id.
bool ReadScyrox(HidDev& d, const Row& row, DeviceStatus& s) {
    Bytes req = HidFrame({ 0x08, 0x2E }, 64);
    req[63] = Sum(req, 0, 63);
    return AskHid(d, req, 700, [&](const Bytes& r) {
        if (r.size() != 64 || r[0] != 0x08 || r[1] != 0x2E || r[63] != Sum(r, 0, 63) || r[6] > 1) return false;
        const USHORT vid = (USHORT)(r[12] | r[13] << 8);
        if (vid && vid != row.vid) return false;
        if (!Cable(row) && !r[6]) { s.connected = false; return true; }
        if (!IsLevel(r[4]) || r[5] > 1) return false;
        s.percent = r[4];
        s.charging = r[5] == 1;
        return true;
    });
}

// CHAOS M1 / M2 / M3 [O]: 02 11 <01 cable, 02 receiver>, answered 02 03 <level>.
bool ReadChaos(HidDev& d, const Row& row, DeviceStatus& s) {
    return AskHid(d, { 0x02, 0x11, (BYTE)(Cable(row) ? 1 : 2) }, 600, [&](const Bytes& r) {
        if (r.size() < 3 || r[0] != 0x02 || r[1] != 0x03 || !IsLevel(r[2])) return false;
        s.percent = r[2];
        return true;
    });
}

// Lenovo Legion M6X S / SE / L [O]: 10 = info. Reply 10 00 .. [12] charge, [13] level, [14] online; C0 is a push.
bool ReadLegionM6x(HidDev& d, const Row&, DeviceStatus& s) {
    return AskHid(d, { 0x00, 0x10 }, 900, [&](const Bytes& r) {
        BYTE online, level, charge;
        if (r.size() >= 32 && r[0] == 0x10 && r[1] == 0x00 && r[14] <= 1) online = r[14], level = r[13], charge = r[12];
        else if (r.size() >= 6 && r[0] == 0xC0) online = r[1], level = r[2], charge = r[3];
        else return false;
        if (!online) { s.connected = false; return true; }
        if (!IsLevel(level) || charge > 2) return false;
        s.percent = level;
        s.charging = charge != 0;
        s.full = charge == 2;
        return true;
    });
}

// Lenovo Legion M600 / M600s [O]: 0B = battery, answered 0B .. <mV, 2 bytes> <level>; 0E .. 00 = link lost.
bool ReadLegionM600(HidDev& d, const Row& row, DeviceStatus& s) {
    return AskHid(d, { 0x00, 0x0B }, 900, [&](const Bytes& r) {
        if (r.size() >= 3 && r[0] == 0x0E && !r[2]) { s.connected = false; return true; }
        if (r.size() < 5 || r[0] != 0x0B) return false;
        const int mv = r[2] | r[3] << 8;
        if (!r[4] && !mv) { s.connected = false; return true; }
        if (!IsLevel(r[4])) return false;
        s.percent = r[4];
        s.millivolts = mv;
        s.charging = Cable(row);
        return true;
    });
}

// Xiaomi Wireless Mouse 4 Pro [O]: feature 05, <00 receiver, 01 Bluetooth> 16. Reply: 16 .. <charge> <level>.
bool ReadXiaomi4Pro(HidDev& d, const Row& row, DeviceStatus& s) {
    return AskFeature(d, HidFrame({ 0x05, (BYTE)(row.via == kBt ? 1 : 0), 0x16 }, 64), 80, 2, [&](const Bytes& r) {
        for (size_t i = 0; i < 4 && i + 3 < r.size(); i++) {
            if (r[i] != 0x16) continue;
            if (!IsLevel(r[i + 3]) || r[i + 2] > 3) return false;  // 0 is also what our request reads back as
            s.percent = r[i + 3];
            s.charging = r[i + 2] != 0;
            return true;
        }
        return false;
    });
}

// Xiaomi Mouse X1 [O]: 00 00 08 81 01 <00 cable, 02 receiver>, 16-bit sum at 63. Reply 00 01 08 81 01 <..> .. [7] level.
bool ReadXiaomiX1(HidDev& d, const Row& row, DeviceStatus& s) {
    const BYTE target = Cable(row) ? 0 : 2;
    auto sum = [](const Bytes& b) { unsigned v = 0; for (int i = 0; i < 63; i++) v += b[i]; return v; };
    Bytes req = HidFrame({ 0x00, 0x00, 0x08, 0x81, 0x01, target }, 65);
    const unsigned mine = sum(req);
    req[63] = (BYTE)mine;
    req[64] = (BYTE)(mine >> 8);
    return AskFeature(d, req, 40, 3, [&](const Bytes& r) {
        if (r.size() != 65 || r[1] != 0x01 || r[2] != 0x08 || r[3] != 0x81 || r[4] != 0x01 || r[5] != target || !IsLevel(r[7])) return false;
        const unsigned theirs = sum(r);
        if (r[63] != (BYTE)theirs || r[64] != (BYTE)(theirs >> 8)) return false;
        s.percent = r[7];
        s.charging = Cable(row) && r[7] < 100;
        return true;
    });
}

// Microsoft Wireless Mobile Mouse 4000 [O]: feature 26 06, answered on input report 21 with the request at 5..6.
bool ReadMobile4000(HidDev& d, const Row&, DeviceStatus& s) {
    d.Flush();
    for (int burst = 0; burst < 6; burst++) {
        if (!d.SetFeature(HidFrame({ 0x26, 0x06 }, 32))) return false;
        for (int i = 0; i < 3; i++) {
            Bytes r;
            if (d.Read(r, 50) < 32 || r[0] != 0x21 || r[2] > 100 || r[5] != 0x26 || r[6] != 0x06) continue;
            if (r[1] == 0x00) { s.connected = false; return true; }
            if (r[1] != 0x04) continue;
            s.percent = r[2];
            return true;
        }
    }
    return false;
}

// MSI VERSA PRO Wireless [O]: 0D B0 01 00 00 00 05, answered .. [6] 05, [8] level, [9] charging.
bool ReadVersaPro(HidDev& d, const Row&, DeviceStatus& s) {
    return AskHid(d, { 0x00, 0x0D, 0xB0, 0x01, 0x00, 0x00, 0x00, 0x05 }, 900, [&](const Bytes& r) {
        if (r.size() < 10 || r[6] != 0x05 || !IsLevel(r[8])) return false;
        s.percent = r[8];
        s.charging = r[9] == 1;
        return true;
    });
}

// ELECOM Bluetooth mice [O]: the current input report 03 is the level.
bool ReadElecom(HidDev& d, const Row&, DeviceStatus& s) {
    Bytes r;
    if (!d.GetInputReport(0x03, r) || r.size() < 2 || r[0] != 0x03 || !IsLevel(r[1])) return false;
    s.percent = r[1];
    return true;
}

// ATK A9 PRO MAX [B]: 0B 14 = awake (byte 4), 0B 13 = info, 17 charging and 18 level.
bool ReadAtkHechi(HidDev& d, const Row& row, DeviceStatus& s) {
    bool awake = false;
    if (!AskHid(d, HidFrame({ 0x0B, 0x14 }, 64), 500, [&](const Bytes& r) {
            if (r.size() < 5 || r[0] != 0x0B || r[1] != 0x14) return false;
            awake = r[4] != 0;
            return true;
        })) return false;
    if (!awake && !Cable(row)) { s.connected = false; return true; }
    return AskHid(d, HidFrame({ 0x0B, 0x13 }, 64), 500, [&](const Bytes& r) {
        if (r.size() < 19 || r[0] != 0x0B || r[1] != 0x13 || !IsLevel(r[18])) return false;
        s.percent = r[18];
        s.charging = r[17] == 1;
        return true;
    });
}

// ATK Duckbill ELITE [B]: feature 02 0E 81 01, answered 02 .. [3] 01, [5] level, [6] 1 charging, 2 asleep.
bool ReadAtkDuckbill(HidDev& d, const Row&, DeviceStatus& s) {
    return AskFeature(d, HidFrame({ 0x02, 0x0E, 0x81, 0x01 }, 64), 20, 5, [&](const Bytes& r) {
        // The request itself, read back, has 81 at 2 and nothing at 5.
        if (r.size() < 7 || r[0] != 0x02 || r[3] != 0x01) return false;
        if (r[6] == 2) { s.connected = false; return true; }
        if (!IsLevel(r[5])) return false;
        s.percent = r[5];
        s.charging = r[6] == 1;
        return true;
    });
}

// ATK / VXE NearLink mice [B]: <05 behind the 1K dongle, 04 elsewhere> 01 00 1A, answered .. [8] level, [9] charging.
bool ReadAtkNearLink(HidDev& d, const Row& row, DeviceStatus& s) {
    const BYTE first = row.pid == 0x108C ? 0x05 : 0x04;
    for (BYTE id : { first, (BYTE)(first ^ 1) }) {
        if (!d.HasInputOutputReport(id)) continue;
        if (AskHid(d, HidFrame({ id, 0x01, 0x00, 0x1A }, 64), 600, [&](const Bytes& r) {
                if (r.size() < 10 || r[0] != id || r[1] != 0x01 || r[2] != 0x00 || r[3] != 0x1A || r[8] > 100) return false;
                if (!r[8]) { s.connected = false; return true; }
                s.percent = r[8];
                s.charging = r[9] == 1 || r[9] == 2;
                return true;
            })) return true;
    }
    return false;
}

// JamesDonkey RSR5S on its cable [O]: B5 02 gives its own id, then B3 06 the state: bit 7 of byte 20 charging.
bool ReadRsr5s(HidDev& d, const Row& row, DeviceStatus& s) {
    if (!AskHid(d, HidFrame({ 0xB5, 0x02 }, 64), 450, [&](const Bytes& r) {
            return r.size() == 64 && r[0] == 0xB6 && r[1] == 0x02 && (r[4] | r[5] << 8) == row.vid && (r[6] | r[7] << 8) == row.pid;
        })) return false;
    Sleep(50);
    return AskHid(d, HidFrame({ 0xB3, 0x06 }, 64), 450, [&](const Bytes& r) {
        if (r.size() != 64 || r[0] != 0xB4 || r[1] != 0x06 || !IsLevel(r[20] & 0x7F)) return false;
        s.percent = r[20] & 0x7F;
        s.charging = (r[20] & 0x80) != 0;
        return true;
    });
}

// EWEADN's request on Telink ids (Valkyrie VK M3, LEOBOG GM2, AJAZZ AJ179 V2) [O]: 10 or 30, last byte the sum of
// 5..31 = 0. Reply <cmd> 00 .. [12] charging, [13] level, [14] linked (command 10); <cmd> 02 = asleep.
bool ReadEweadn30(HidDev& d, const Row&, DeviceStatus& s) {
    for (BYTE cmd : { (BYTE)0x10, (BYTE)0x30 }) {
        if (AskHid(d, { 0x00, cmd }, 600, [&](const Bytes& r) {
                if (r.size() < 15 || r[0] != cmd) return false;
                if (r[1] == 0x02 || (r[1] == 0 && cmd == 0x10 && !r[14])) { s.connected = false; return true; }
                if (r[1] != 0x00 || !IsLevel(r[13])) return false;
                s.percent = r[13];
                s.charging = r[12] != 0;
                return true;
            })) return true;
    }
    return false;
}

// Genesis Zircon 660 Pro and SMX Bonobo V2 [B]: 05 24 FA 48 on the collection without a usage; the reply carries
// the battery's voltage (4..5), which each vendor's software turns into a level its own way.
bool AskZircon(HidDev& d, Bytes& out) {
    return AskHid(d, HidFrame({ 0x05, 0x24, 0xFA, 0x48 }, 33), 700, [&](const Bytes& r) {
        if (r.size() < 7 || r[0] != 0x05 || r[2] != 0xFA || r[3] != 0x48) return false;
        out = r;
        return true;
    });
}
bool ReadGenesis(HidDev& d, const Row&, DeviceStatus& s) {
    Bytes r;
    if (!AskZircon(d, r)) return false;
    if (!r[4] && !r[5] && !r[6]) { s.connected = false; return true; }
    static const int steps[][2] = { { 4200, 100 }, { 4100, 90 }, { 4000, 80 }, { 3900, 70 }, { 3800, 60 },
                                    { 3700, 50 }, { 3500, 40 }, { 3400, 30 }, { 3200, 20 }, { 0, 10 } };
    s.millivolts = (r[5] << 8 | r[4]) * 990 / 240;
    for (const auto& step : steps)
        if (s.millivolts >= step[0]) { s.percent = step[1]; break; }
    s.percentFromVoltage = true;
    s.charging = r[6] != 0;
    return true;
}
bool ReadBonobo(HidDev& d, const Row&, DeviceStatus& s) {
    Bytes r;
    if (!AskZircon(d, r)) return false;
    const int raw = r[5] << 8 | r[4];
    if (!raw) return false;
    s.percent = Clamp100((100 * (raw - 750) + 117) / 235);
    return true;
}

// Corsair SABRE v3 PRO [B]: Slipstream V2 without a list of paired devices: 00 01 01 01 02 <0F level, 10 charge>,
// answered 01 .. 01 02 00 <value>, tenths of a percent.
bool ReadSabreV3(HidDev& d, const Row&, DeviceStatus& s) {
    auto get = [&](BYTE prop, int& value) {
        return AskHid(d, { 0x00, 0x01, 0x01, 0x01, 0x02, prop }, 600, [&](const Bytes& r) {
            if (r.size() < 7 || r[0] != 0x01 || r[2] != 0x01 || r[3] != 0x02 || r[4] != 0x00) return false;
            value = r[5] | r[6] << 8;
            return true;
        });
    };
    int level = 0, charge = 0;
    if (!get(0x0F, level) || level < 1 || level > 1000) return false;
    s.percent = Clamp100((level + 5) / 10);
    if (get(0x10, charge)) {
        s.charging = charge == 1 || charge == 3;
        s.full = charge == 3;
    }
    return true;
}

// Delux M618 / M800 family, HECATE G3M / G4M PRO and Legion M6X Pro 8K [O]: 04 20 00 1A 06 (bytes 1..2 the sum of the
// rest), answered 04 .. 1A at 3, [8] level, [9] charge. 0 = the mouse is off.
bool ReadDelux(HidDev& d, const Row&, DeviceStatus& s) {
    return AskHid(d, HidFrame({ 0x04, 0x20, 0x00, 0x1A, 0x06 }, 64), 800, [&](const Bytes& r) {
        if (r.size() < 10 || r[0] != 0x04 || r[3] != 0x1A || r[7] >= 0xFE || r[8] > 100 || r[9] > 2) return false;
        if (!r[8]) { s.connected = false; return true; }
        s.percent = r[8];
        s.charging = r[9] != 0;
        s.full = r[9] != 0 && r[8] == 100;
        return true;
    });
}

// Rapoo's first generation [O]: BA <A5 receiver, FF cable> AA, then input report BA 01 <1 battery, 2 charging> <level>.
bool ReadRapooBa(HidDev& d, const Row& row, DeviceStatus& s) {
    auto take = [&](const Bytes& r) {
        const size_t at = r.size() >= 7 && r[0] == 0xBB ? 5 : r.size() >= 4 && r[0] == 0xBA && r[1] == 0x01 ? 2 : 0;
        if (!at || (r[at] != 1 && r[at] != 2) || !IsLevel(r[at + 1])) return false;
        s.percent = r[at + 1];
        s.charging = r[at] == 2;
        return true;
    };
    d.Flush();
    if (!d.Write(HidFrame({ 0xBA, (BYTE)(Cable(row) ? 0xFF : 0xA5), 0xAA }, 33))) return false;
    Sleep(50);
    Bytes r;
    for (int i = 0; i < 4; i++)
        if (d.GetInputReport(0xBA, r) && take(r)) return true;
    for (int i = 0; i < 6 && d.Read(r, 80) >= 0; i++)
        if (take(r)) return true;
    return false;
}

// ---- keyboards ---------------------------------------------------------------------------------

// DAREU A98 [O]: feature 10 04 07 80. Reply ?2 .. [6] state, [7] level or step, [8] how many steps.
bool ReadDareuA98(HidDev& d, const Row&, DeviceStatus& s) {
    return AskFeature(d, HidFrame({ 0x00, 0x10, 0x04, 0x07, 0x80 }, 65), 25, 4, [&](const Bytes& r) {
        if (r.size() < 11 || (r[1] & 0x0F) != 2) return false;
        const int state = r[7], now = r[8], top = r[9];
        const int level = top >= 2 && top < 100 && now <= top ? (now * 100 + top / 2) / top : now;
        if (!IsLevel(level)) return false;
        s.percent = level;
        s.charging = state == 1 || state == 2;
        s.full = state == 2;
        return true;
    });
}

// 8BitDo Retro 108 [O]: 52 06, answered <B1 or 54> 06 .. [11] level.
bool ReadRetro108(HidDev& d, const Row& row, DeviceStatus& s) {
    return AskHid(d, HidFrame({ 0x52, 0x06 }, 33), 700, [&](const Bytes& r) {
        if (r.size() < 33 || (r[0] != 0xB1 && r[0] != 0x54) || r[1] != 0x06 || !IsLevel(r[11])) return false;
        s.percent = r[11];
        s.charging = Cable(row);
        s.full = Cable(row) && r[11] == 100;
        return true;
    });
}

// AULA Neos75 on its cable [O]: 51 16 with its CRC, answered 51 16 00 .. [5] length, [8] level, [9] charge.
bool ReadNeos75(HidDev& d, const Row&, DeviceStatus& s) {
    return AskHid(d, HidFrame({ 0x00, 0x51, 0x16, 0x00, 0x00, 0x00, 0x00, 0xB5, 0x38 }, 33), 600, [&](const Bytes& r) {
        if (r.size() < 10 || r[0] != 0x51 || r[1] != 0x16 || r[2] || r[5] < 2 || r[5] > 24 || !IsLevel(r[8]) || r[9] > 2) return false;
        s.percent = r[8];
        s.charging = r[9] != 0;
        s.full = r[9] != 0 && r[8] == 100;
        return true;
    });
}

// Sonix keyboards with AULA's device info (AULA MINI60 HE, LANGTU T87) [B][O]: AA 10 30, answered 55 10 .. [25] level.
bool ReadSonixInfo(HidDev& d, const Row&, DeviceStatus& s) {
    return AskHid(d, { 0x00, 0xAA, 0x10, 0x30, 0x00, 0x00, 0x00, 0x01, 0x00 }, 700, [&](const Bytes& r) {
        if (r.size() < 27 || r[0] != 0x55 || r[1] != 0x10 || r[3] || r[4] || !IsLevel(r[25])) return false;
        s.percent = r[25];
        s.charging = r[26] == 1 || r[26] == 2;
        return true;
    });
}

// LANGTU LT95 / LT75 Pro and AULA F98Pro V3 on their cable [O]: 20 01, sum 21 at the end, answered 20 01 00 <level>.
bool ReadLangtu(HidDev& d, const Row&, DeviceStatus& s) {
    Bytes req = HidFrame({ 0x00, 0x20, 0x01 }, 33);
    req[32] = 0x21;
    return AskHid(d, req, 600, [&](const Bytes& r) {
        if (r.size() < 4 || r[0] != 0x20 || r[1] != 0x01 || r[2] != 0x00 || !IsLevel(r[3])) return false;
        s.percent = r[3];
        return true;
    });
}

// Keyboards on PMO's firmware behind a receiver of their own (WOB Zen65, KRUX Drox) [O][B]: a session of three
// messages, as via_dongle.cpp has with PMO's own dongle: AA 10 start, AA 30 battery, AA 11 stop.
bool ReadPmo(HidDev& d, const Row&, DeviceStatus& s) {
    const size_t len = d.coll().outLen();
    auto ask = [&](BYTE cmd, BYTE size, Bytes& r) {
        return AskHid(d, HidFrame({ 0x00, 0xAA, cmd, 0x00, 0x00, size }, len), 500, [&](const Bytes& got) {
            if (got.size() < 10 || got[0] != 0xAA || got[1] != cmd || got[2] || got[3]) return false;
            r = got;
            return true;
        });
    };
    Bytes r;
    if (!ask(0x10, 0, r)) return false;
    const bool ok = r[7] == 0x55 && ask(0x30, 0x18, r) && r[7] == 0x55 && IsLevel(r[8]);
    if (ok) {
        s.percent = r[8];
        s.charging = r[9] != 0;
    }
    Bytes end;
    ask(0x11, 0, end);  // always close the session
    return ok;
}

// Lofree Flow Lite84 [B]: the Compx frame with the keyboard flag 80 at byte 5. 08 03 link (6), 08 04 level (6), charge (7).
bool ReadFlowLite(HidDev& d, const Row&, DeviceStatus& s) {
    auto ask = [&](BYTE cmd, Bytes& r) {
        Bytes req = HidFrame({ 0x08, cmd, 0x00, 0x00, 0x00, 0x80 }, 17);
        req[16] = (BYTE)(0x55 - Sum(req, 0, 16));
        return AskHid(d, req, 600, [&](const Bytes& got) {
            if (got.size() < 17 || got[0] != 0x08 || got[1] != cmd) return false;
            r = got;
            return true;
        });
    };
    Bytes r;
    if (!ask(0x03, r)) return false;
    if (r[6] != 1) { s.connected = false; return true; }
    if (!ask(0x04, r) || !IsLevel(r[6])) return false;
    s.percent = r[6];
    s.charging = r[7] != 0;
    return true;
}

// HATOR Icefall PRO on an I-CHIP receiver [B]: 06 1F 00 00 02 21, answered 06 1F .. [7] 55, level, charge.
bool ReadIcefall(HidDev& d, const Row&, DeviceStatus& s) {
    return AskHid(d, HidFrame({ 0x06, 0x1F, 0x00, 0x00, 0x02, 0x21 }, 64), 700, [&](const Bytes& r) {
        if (r.size() < 10 || r[0] != 0x06 || r[1] != 0x1F || r[7] != 0x55 || !IsLevel(r[8])) return false;
        s.percent = r[8];
        s.full = r[9] != 0 && r[8] == 100;
        s.charging = r[9] != 0;
        return true;
    });
}

// Bytech keyboards on their cable (ATK A87 / A98 / V75X Ultra, VGN V98 Pro V4) [O]: 87 = battery, the last byte
// completes the sum to FF. Reply 87 00 .. 01 00 .. <level> <charging, full nibbles>.
bool ReadBytech(HidDev& d, const Row&, DeviceStatus& s) {
    Bytes req = HidFrame({ 0x00, 0x87, 0x00, 0x00, 0x01 }, 64);
    req[63] = (BYTE)(0xFF - Sum(req, 0, 63));
    return AskHid(d, req, 700, [&](const Bytes& r) {
        if (r.size() < 8 || r[0] != 0x87 || r[1] != 0x00 || r[3] != 0x01 || r[4] != 0x00 || !IsLevel(r[6])) return false;
        s.percent = r[6];
        s.full = (r[7] & 0x0F) != 0;
        s.charging = r[7] != 0;
        return true;
    });
}

bool ReadNuphyIo(HidDev& d, const Row&, DeviceStatus& s) { return NuphyQueryBattery(d.coll(), s.percent, s.charging); }

// ---- headsets and earbuds ----------------------------------------------------------------------

// VGN Siren V2 [O]: 02 0B 01, answered 02 0B 01 .. <step 0..9, FF below the first>.
bool ReadSirenV2(HidDev& d, const Row& row, DeviceStatus& s) {
    return AskHid(d, { 0x02, 0x0B, 0x01 }, 900, [&](const Bytes& r) {
        if (r.size() < 5 || r[0] != 0x02 || r[1] != 0x0B || r[2] != 0x01 || (r[4] > 9 && r[4] != 0xFF)) return false;
        if (!r[3] && !r[4]) return false;  // our own request read back
        s.percent = r[4] == 0xFF ? 10 : (r[4] + 1) * 10;
        s.charging = Cable(row);
        s.full = Cable(row) && r[4] == 9;
        return true;
    });
}

// DAREU A3 [O]: 02 12 01 and its sum, answered 02 12 01 00 <level>; BC = charging, no level.
bool ReadDareuA3(HidDev& d, const Row&, DeviceStatus& s) {
    Bytes req = HidFrame({ 0x02, 0x12, 0x01 }, 64);
    req[62] = 0x71;
    req[63] = 0x12;
    return AskHid(d, req, 500, [&](const Bytes& r) {
        if (r.size() != 64 || r[0] != 0x02 || r[1] != 0x12 || r[2] != 0x01 || r[3] || (!IsLevel(r[4]) && r[4] != 0xBC)) return false;
        s.charging = r[4] == 0xBC;
        if (!s.charging) s.percent = r[4];
        return true;
    });
}

// EDIFIER Halo Space / Evo Space [O]: 2E AA EC <command> 00 00 <sum>, answered 2F BB EC <command> <length> <data>
// <sum>. 65 tells how the data is scrambled, D0 is the level, F2 the level of each side, the case and its charge.
bool ReadEdifier(HidDev& d, const Row& row, DeviceStatus& s) {
    BYTE scramble = row.pid == 0xE057 ? 0x00 : 0x10;
    auto ask = [&](BYTE cmd, Bytes& data) {
        Bytes req = HidFrame({ 0x2E, 0xAA, 0xEC, cmd }, 64);
        req[6] = Sum(req, 1, 6);
        return AskHid(d, req, 600, [&](const Bytes& r) {
            if (r.size() < 8 || r[0] != 0x2F || r[1] != 0xBB || r[2] != 0xEC || r[3] != cmd) return false;
            const size_t len = (size_t)r[4] << 8 | r[5];
            if (len < 1 || 6 + len >= r.size() || Sum(r, 1, 6 + len) != r[6 + len]) return false;
            data.assign(r.begin() + 6, r.begin() + 6 + len);
            if (cmd != 0x65 && scramble)
                for (BYTE& b : data) b = scramble == 0x10 ? (BYTE)(b ^ 0xA5) : (BYTE)~b;
            return true;
        });
    };
    Bytes data;
    if (ask(0x65, data) && data.size() >= 2) scramble = data[1];
    if (scramble != 0x00 && scramble != 0x10 && scramble != 0x30) return false;
    if (ask(0xD0, data) && data[0] <= 100) s.percent = data[0];
    if (ask(0xF2, data) && data.size() >= 5) {
        if (s.percent < 0) {
            if (data[3] <= 100) s.percent = data[3];
            else if (data[1] <= 100 && data[2] <= 100) s.percent = std::min(data[1], data[2]);
            else if (data[1] <= 100 || data[2] <= 100) s.percent = data[1] <= 100 ? data[1] : data[2];
        }
        s.charging = s.percent >= 0 && data[4] == 1;
    }
    return s.percent >= 0;
}

// ASUS headsets on an Avnera chip [O]: ROG Strix Go 2.4 and TUF Gaming H3 Wireless. Feature report FF gives the
// battery's voltage; ASUS's software shows it in quarters, and so does this.
bool ReadAsusAvnera(HidDev& d, const Row& row, DeviceStatus& s) {
    const bool h3 = row.pid == 0x1963;
    const Bytes req = h3 ? HidFrame({ 0xFF, 0x07, 0x00, 0xFD, 0x04, 0x0C, 0xF1, 0x02, 0x01 }, 64)
                         : HidFrame({ 0xFF, 0x08, 0x00, 0xFD, 0x04, 0x12, 0xF1, 0x03, 0x52, 0x01 }, 64);
    return AskFeature(d, req, 50, 4, [&](const Bytes& r) {
        if (r.size() < 13 || r[0] != 0xFF) return false;
        int mv = r[11] | r[12] << 8;
        if (h3) {
            if (r[1] != 0x12 || r[3] != 0xFE || r[9] == 0x0A) return false;  // 0A: not ready yet
        } else {
            if (r[1] == 0x00) mv = 0;
            else if (r[1] != 0x1B) return false;
        }
        if (!mv) { s.connected = false; return true; }
        if (mv < 2500 || mv > 4500) return false;
        s.charging = h3 ? r[9] == 0x05 : r[9] == 0x0A || Cable(row);
        if (!h3 && s.charging) mv -= 160;
        s.millivolts = mv;
        s.percentFromVoltage = true;
        if (h3) s.percent = mv > 3916 ? 100 : mv > 3725 ? 75 : mv > 3557 ? 50 : 25;
        else s.percent = mv >= 4100 ? 100 : mv >= 3800 ? 75 : mv >= 3700 ? 50 : mv >= 3500 ? 25 : 10;
        return true;
    });
}

// ASUS ROG Cetra SpeedNova earbuds [B]: CC 12 07 has left, right and case at 6..8, CC 12 08 the charging bits.
bool ReadCetraSpeedNova(HidDev& d, const Row&, DeviceStatus& s) {
    int side[3] = { -1, -1, -1 };
    if (!AskHid(d, HidFrame({ 0xCC, 0x12, 0x07 }, 64), 600, [&](const Bytes& r) {
            if (r.size() < 9 || r[0] != 0xCC) return false;
            if ((r[1] == 0xFF && r[2] == 0xAA) || (r[1] == 0x12 && r[2] == 0x07 && r[5] == 0xFF && r[6] == 0xAA)) return true;
            if (r[1] != 0x12 || r[2] != 0x07) return false;
            for (int i = 0; i < 3; i++) side[i] = IsLevel(r[6 + i]) ? r[6 + i] : -1;
            return true;
        })) return false;
    if (side[0] < 0 && side[1] < 0) { s.connected = false; return true; }
    BYTE charging = 0;
    AskHid(d, HidFrame({ 0xCC, 0x12, 0x08 }, 64), 400, [&](const Bytes& r) {
        if (r.size() < 6 || r[0] != 0xCC || r[1] != 0x12 || r[2] != 0x08) return false;
        if (r[5] != 0xFF) charging = r[5];
        return true;
    });
    const wchar_t* const names[] = { L"Left", L"Right", L"Case" };
    const wchar_t* const labels[] = { L"L ", L"R ", L"case " };
    for (int i = 0; i < 3; i++) {
        if (side[i] < 0) continue;
        const bool on = i < 2 && (charging >> i & 1);
        s.batteries.push_back({ names[i], side[i], on, on && side[i] == 100 });
        s.detail += (s.detail.empty() ? L"" : L", ") + (labels[i] + std::to_wstring(side[i])) + L"%";
        if (i < 2 && (s.percent < 0 || side[i] < s.percent)) s.percent = side[i];
    }
    s.charging = (charging & 3) != 0;
    return true;
}

// Misiom Aries Pro [B]: 55 70, answered 55 70 <level>.
bool ReadAries(HidDev& d, const Row&, DeviceStatus& s) {
    return AskHid(d, HidFrame({ 0x55, 0x70 }, 64), 700, [&](const Bytes& r) {
        if (r.size() < 3 || r[0] != 0x55 || r[1] != 0x70 || !IsLevel(r[2])) return false;
        s.percent = r[2];
        return true;
    });
}

// The 55 65 status frame of C-Media and BLK headset receivers (family_readers.h).
bool ReadBlkHeadset(HidDev& d, const Row&, DeviceStatus& s) {
    const HidColl c = d.coll();
    d.Close();
    const BlkReading reading = BlkQuery(c);
    if (!reading.answered) return false;
    s.connected = !reading.off;
    s.percent = reading.percent;
    s.charging = reading.charging;
    s.full = reading.full;
    return reading.off || reading.percent >= 0;
}

bool ReadRace(HidDev& d, const Row&, DeviceStatus& s) {
    const HidColl c = d.coll();
    d.Close();
    s.percent = RaceReadLevel(c);
    return s.percent > 0;
}

// Razer Barracuda [O]: every question goes in two frames, the first picks the headset behind the receiver:
// 01 80 07 "PA" 0E 08 02 E1 01, then 01 80 08 "PA" 08 08 03 <20 link, 2A charging, 21 level>.
bool ReadBarracuda(HidDev& d, const Row&, DeviceStatus& s) {
    auto ask = [&](BYTE cmd) {
        int value = -1;
        d.Flush();
        if (!d.Write(HidFrame({ 0x01, 0x80, 0x07, 0x50, 0x41, 0x0E, 0x08, 0x02, 0xE1, 0x01 }, 64), 100)) return value;
        Sleep(10);
        AskHid(d, HidFrame({ 0x01, 0x80, 0x08, 0x50, 0x41, 0x08, 0x08, 0x03, cmd }, 64), 300, [&](const Bytes& r) {
            if (r.size() != 64 || r[0] != 0x01 || r[1] != 0x80 || r[2] != 0x0E || r[3] != 0x50 || r[4] != 0x49 || r[5] != 0x08 ||
                r[11] != 0x04 || r[12] || r[13] != cmd || r[14] != 1 || r[15] != 1)
                return false;
            value = r[16];
            return true;
        }, false);
        return value;
    };
    const int link = ask(0x20);
    if (link < 0 || link > 1) return false;
    if (!link) { s.connected = false; return true; }
    s.charging = ask(0x2A) == 1;
    const int level = ask(0x21);
    if (!IsLevel(level)) return false;
    s.percent = level;
    return true;
}

// Maono PD100W microphone [B]: C4 GET of value 0042, answered by a list of <id> <value> pairs; 0049 is the charge.
bool ReadMaono(HidDev& d, const Row&, DeviceStatus& s) {
    return AskHid(d, HidFrame({ 0xC4, 0x09, 0x00, 0x00, 0x04, 0x42, 0x00, 0xED, 0xFE }, 64), 1200, [&](const Bytes& r) {
        if (r.size() < 9 || r[0] != 0xC4 || r[3] || (r[4] != 0x03 && r[4] != 0x04)) return false;
        const size_t len = r[1] | (size_t)r[2] << 8;
        if (len < 11) return false;
        for (size_t k = 5; k + 3 < std::min(r.size(), len); k += 4) {
            const int id = r[k] | r[k + 1] << 8;
            if (id == 0x0042 && IsLevel(r[k + 2])) s.percent = r[k + 2];
            if (id == 0x0049) s.charging = r[k + 2] == 1;
        }
        return s.percent > 0;
    });
}

// EPOS BTD 800 adapter [B]: 01 EB FE .. asks group 12, command 03 of the headset; the body has a CRC-8.
bool ReadEpos(HidDev& d, const Row&, DeviceStatus& s) {
    auto crc = [](const Bytes& b, size_t from, size_t to) {
        BYTE c = 0xFF;
        for (size_t k = from; k < to; k++) {
            c ^= b[k];
            for (int i = 0; i < 8; i++) c = (BYTE)(c & 0x80 ? (c << 1) ^ 0x07 : c << 1);
        }
        return c;
    };
    Bytes req = { 0x01, 0xEB, 0xFE, 0x01, 0x00, 0x04, 0x00, 0x04, 0x00, 0x04, 0x00, 0x00, 0x00, 0x12, 0x00, 0x03, 0x00 };
    req[11] = crc(req, 13, 17);
    return AskHid(d, req, 1000, [&](const Bytes& r) {
        if (r.size() < 19 || r[0] != 0x01 || r[1] != 0xEB || r[2] != 0xFE) return false;
        const size_t len = r[9] | (size_t)r[10] << 8;
        if (len < 4 || 13 + len > r.size() || r[13] != 0x12 || r[14] || r[15] != 0x03 || r[16]) return false;
        if (r[5] == 0x05 && r[6] == 0x30) { s.connected = false; return true; }
        if (len < 6 || r[7] != 4 || crc(r, 13, 13 + len) != r[11] || !IsLevel(r[17])) return false;
        s.percent = r[17];
        return true;
    });
}

// Yealink BT51 adapter [B]: message 0231, answered by the notification 000A of channel 7: level at 13, charging at 14.
bool ReadYealink(HidDev& d, const Row&, DeviceStatus& s) {
    return AskHid(d, HidFrame({ 0xC8, 0x13, 0x10, 0x00, 0x31, 0x02, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02 }, 64), 1500, [&](const Bytes& r) {
        if (r.size() < 15 || r[0] != 0xC8 || (r[1] >> 3) != 7 || !(r[1] & 1) || (r[1] & 4) || ((r[2] | r[3] << 8) & 0x3FF) < 16 ||
            r[4] != 0x0A || r[5] || r[8] != 0x02 || !IsLevel(r[13]))
            return false;
        s.percent = r[13];
        s.charging = r[14] == 1;
        return true;
    });
}

// ---- controllers -------------------------------------------------------------------------------

// ASUS ROG Raikiri II [B]: B0 12 04, answered B0 12 04 00 00 <level> .. [10] charging; B0 FF AA = no controller.
bool ReadRaikiri2(HidDev& d, const Row&, DeviceStatus& s) {
    return AskHid(d, HidFrame({ 0xB0, 0x12, 0x04 }, 64), 700, [&](const Bytes& r) {
        if (r.size() < 11 || r[0] != 0xB0) return false;
        if (r[1] == 0xFF && r[2] == 0xAA) { s.connected = false; return true; }
        if (r[1] != 0x12 || r[2] != 0x04 || !IsLevel(r[5])) return false;
        s.percent = r[5];
        s.charging = r[10] == 1;
        return true;
    });
}

// NVIDIA SHIELD Controller (2017) [O]: 04 07 level at 14, 04 3A power: cable at 3, state at 5.
bool ReadShield(HidDev& d, const Row&, DeviceStatus& s) {
    if (!AskHid(d, HidFrame({ 0x04, 0x07 }, 33), 800, [&](const Bytes& r) {
            if (r.size() < 15 || r[0] != 0x03 || r[1] != 0x07 || r[2] || r[14] > 100) return false;
            s.percent = r[14];
            return true;
        })) return false;
    AskHid(d, HidFrame({ 0x04, 0x3A }, 33), 500, [&](const Bytes& r) {
        if (r.size() < 6 || r[0] != 0x03 || r[1] != 0x3A || r[2]) return false;
        s.charging = r[3] == 1 && (r[5] == 2 || r[5] == 3);
        s.full = r[3] == 1 && r[5] == 3;
        return true;
    });
    return true;
}

// Leadjoy Xeno Pro / Guangjian Plus [O]: A5 08 CC 81 A1 63 0E <sum>, answered by a 26-byte frame with tagged values:
// A2 6D 62 <level> .. A2 63 73 <charge>.
bool ReadLeadjoy(HidDev& d, const Row& row, DeviceStatus& s) {
    Bytes req = HidFrame({ 0x00, 0xA5, 0x08, 0xCC, 0x81, 0xA1, 0x63, 0x0E }, 65);
    req[8] = Sum(req, 1, 8);
    return AskHid(d, req, 600, [&](const Bytes& r) {
        static const BYTE head[] = { 0xA5, 0x1A, 0xCC, 0x83, 0xA1, 0x63, 0x0E, 0xA1, 0x65, 0x00, 0xA1, 0x72, 0x83, 0xA2, 0x6D, 0x62 };
        if (r.size() < 26 || !std::equal(std::begin(head), std::end(head), r.begin()) || r[21] != 0xA2 || r[22] != 0x63 || r[23] != 0x73 ||
            r[25] != Sum(r, 0, 25) || !IsLevel(r[16]))
            return false;
        s.percent = r[16];
        s.full = r[16] == 100;
        s.charging = row.pid == 0x3519 && r[24] == 1;  // the other controller sends it with another meaning
        return true;
    });
}

// ---- devices that only push --------------------------------------------------------------------

// AULA G9 headset [O][V]: AB 47 4D .. [6] level, [8] 1 charging, 2 on battery, 3 full.
bool PushAulaG9(const Bytes& r, DeviceStatus& s) {
    if (r.size() < 9 || r[0] != 0xAB || r[1] != 0x47 || r[2] != 0x4D || !IsLevel(r[6]) || r[8] < 1 || r[8] > 3) return false;
    s.percent = r[6];
    s.charging = r[8] != 2;
    s.full = r[8] == 3;
    return true;
}

// Lingbao M9 / M9 Pro [O]: 09 <bit 7 charging, level> <DPI stage, polling rate>.
bool PushLingbao(const Bytes& r, DeviceStatus& s) {
    if (r.size() < 3 || r[0] != 0x09 || (r[2] >> 4) >= 6 || (r[2] & 0x0F) > 6 || !IsLevel(r[1] & 0x7F)) return false;
    s.percent = r[1] & 0x7F;
    s.charging = (r[1] & 0x80) != 0;
    return true;
}

// aesco A83 Air [O]: BA 01 .. [9] level, top bits of [11] the state. Rapoo V700DIY [O]: BD 01 .. [7] state, [8] level.
bool PushAesco(const Bytes& r, DeviceStatus& s) {
    if (r.size() != 32 || r[0] != 0xBA || r[1] != 0x01 || !IsLevel(r[9]) || !(r[11] >> 6)) return false;
    s.percent = r[9];
    s.charging = r[11] >> 6 > 1;
    s.full = r[11] >> 6 == 3;
    return true;
}
bool PushRapooBd(const Bytes& r, DeviceStatus& s) {
    if (r.size() < 9 || r[0] != 0xBD || r[1] != 0x01 || (r[7] != 1 && r[7] != 2) || !IsLevel(r[8])) return false;
    s.percent = r[8];
    s.charging = r[7] == 2;
    return true;
}

// MelGeek MADE90 [O]: 08 08 13 00 01 00 .. 01 0A <level> (the 100 after it is the battery's health).
bool PushMade90(const Bytes& r, DeviceStatus& s) {
    static const BYTE head[] = { 0x08, 0x08, 0x13, 0x00, 0x01, 0x00 };
    if (r.size() != 64 || !std::equal(std::begin(head), std::end(head), r.begin()) || r[8] != 0x01 || r[9] != 0x0A || !IsLevel(r[10])) return false;
    s.percent = r[10];
    return true;
}

// Controllers with open SInput firmware [O]: every report 01 starts with the power state and the level.
bool PushSInput(const Bytes& r, DeviceStatus& s) {
    if (r.size() < 3 || r[0] != 0x01 || r[1] < 2 || r[1] > 4 || (r[1] != 3 && !IsLevel(r[2]))) return false;
    s.percent = r[1] == 3 ? 100 : r[2];
    s.charging = r[1] == 2 || r[1] == 3;
    s.full = r[1] == 3;
    return true;
}

// ---- channels: page, usage, interface, input / output / feature length ---------------------------

const Channel kScyrox{ 0xFF00, 0x0002, 2, 64, 64, 0 };
const Channel kChaosB{ 0xFF00, 0x0001, -1, 0, 33, 0 };
const Channel kChaosC{ 0xFF0A, 0x0001, -1, 0, 33, 0 };
const Channel kPlain33{ 0x0001, 0x0000, -1, 33, 33, 0 };
const Channel kPlain65If2{ 0x0001, 0x0000, 2, 65, 65, 0 };
const Channel kPlain65{ 0x0001, 0x0000, -1, 65, 65, 0 };
const Channel kXiaomi4{ 0xFFEF, 0x0000, -1, 0, 0, 64 };
const Channel kXiaomiX1{ 0xFFFF, 0x0001, 2, 0, 0, 65 };
const Channel kMs4000{ 0x000C, 0x0001, 2, 0, 0, 32 };
const Channel kVersa{ 0x00FF, 0x0001, -1, 65, 65, 0 };
const Channel kElecom{ 0x000C, 0x0001, -1, 0, 0, 0 };
const Channel kHechi{ 0xFFA0, 0x0002, -1, 64, 64, 0 };
const Channel kDuckbill{ 0xFF02, 0x0002, -1, 0, 0, 64 };
const Channel kNearB2{ 0xFFB2, 0x0001, -1, 64, 64, 0, true, 0xFFB1 };
const Channel kKc2{ 0xFFC1, 0x0001, 4, 64, 64, 0 };
const Channel kYjx{ 0xFF01, 0x0010, -1, 0, 33, 0 };
const Channel kZircon{ 0x0001, 0x0000, -1, 33, 33, 0 };
const Channel kSabre{ 0xFF42, 0x0001, -1, 0, 513, 0 };
const Channel kA98{ 0x000C, 0x0001, -1, 0, 0, 65 };
const Channel k8c33{ 0x008C, 0x0001, 1, 33, 33, 0 };
const Channel k8c64{ 0x008C, 0x0001, 3, 64, 64, 0 };
const Channel kVia33{ 0xFF60, 0x0061, -1, 33, 33, 0 };
const Channel kViaAny{ 0xFF60, 0x0061, -1, 0, 33, 0 };
const Channel kFf68{ 0xFF68, 0x0061, -1, 65, 65, 0, true };
const Channel kVendor33{ 0xFF00, 0x0000, -1, 33, 33, 0, true };
const Channel kCompx{ 0xFF02, 0x0002, -1, 17, 17, 0 };
const Channel kFf87{ 0xFF87, 0x0020, -1, 64, 64, 0 };
const Channel kSiren{ 0x0000, 0x0000, 3, 0, 0, 0 };
const Channel kEdifier{ 0xFF14, 0x0001, -1, 64, 64, 0 };
const Channel kAvnera{ 0xFF00, 0x0000, -1, 0, 0, 64, true };
const Channel kCetra{ 0xFF00, 0x0001, -1, 64, 64, 0 };
const Channel kFf90{ 0xFF90, 0x0001, -1, 64, 64, 0 };
const Channel kRace{ 0xFF13, 0x0001, -1, 62, 62, 0 };
const Channel kBarracuda{ 0xFF00, 0x0000, 3, 64, 64, 0, true };
const Channel kEpos{ 0xFFFF, 0x0001, -1, 0, 0, 0 };
const Channel kFf00{ 0xFF00, 0x0000, -1, 64, 64, 0, true };
const Channel kFf03{ 0xFF03, 0x0001, -1, 64, 64, 0 };
const Channel kShield{ 0x0000, 0x0000, -1, 33, 33, 0 };
const Channel kLeadjoy{ 0xFF80, 0x0001, -1, 65, 65, 0 };
const Channel kG9{ 0xFFAB, 0x0000, -1, 0, 0, 0 };
const Channel kLingbao{ 0xFF05, 0x0000, -1, 0, 0, 0 };
const Channel kMade90{ 0xFF60, 0x0061, 2, 65, 65, 0 };
const Channel kEvision{ 0xFF1C, 0x0092, -1, 64, 64, 0 };
const Channel kRapooBa{ 0xFF00, 0x000E, -1, 0, 0, 0 };
const Channel kRapooBd{ 0xFF00, 0x0000, -1, 0, 0, 0, true };
const Channel kBytech{ 0xFF60, 0x0061, -1, 0, 33, 0 };
const Channel kMaono{ 0x000C, 0x0001, 3, 64, 64, 0 };
const Channel kPad{ 0x0001, 0x0005, -1, 0, 0, 0 };

const Row kRows[] = {
    { 0x395A, 0x0003, L"Scyrox V12L", MOUSE, kUsb, &kScyrox, ReadScyrox, nullptr },
    { 0x395A, 0x0005, L"Scyrox V12M", MOUSE, kUsb, &kScyrox, ReadScyrox, nullptr },
    { 0x395A, 0x0007, L"Scyrox V12L Ultra", MOUSE, kUsb, &kScyrox, ReadScyrox, nullptr },
    { 0x395A, 0x0009, L"Scyrox V12M Ultra", MOUSE, kUsb, &kScyrox, ReadScyrox, nullptr },
    { 0x395A, 0x000B, L"Scyrox V6S", MOUSE, kUsb, &kScyrox, ReadScyrox, nullptr },
    { 0x395A, 0x000C, L"Scyrox V6S", MOUSE, kDongle, &kScyrox, ReadScyrox, nullptr },
    { 0x395A, 0x000D, L"Scyrox V8S", MOUSE, kUsb, &kScyrox, ReadScyrox, nullptr },
    { 0x395A, 0x000E, L"Scyrox V8S", MOUSE, kDongle, &kScyrox, ReadScyrox, nullptr },
    { 0x395A, 0x000F, L"Scyrox V10", MOUSE, kUsb, &kScyrox, ReadScyrox, nullptr },
    { 0x395A, 0x0010, L"Scyrox V10", MOUSE, kDongle, &kScyrox, ReadScyrox, nullptr },
    { 0x395A, 0x0011, L"Scyrox LX08", MOUSE, kUsb, &kScyrox, ReadScyrox, nullptr },
    { 0x395A, 0x0012, L"Scyrox LX08", MOUSE, kDongle, &kScyrox, ReadScyrox, nullptr },
    { 0x1915, 0x521C, L"CHAOS M1", MOUSE, kUsb, &kChaosC, ReadChaos, nullptr },
    { 0x1915, 0x520B, L"CHAOS M1", MOUSE, kDongle, &kChaosB, ReadChaos, nullptr },
    { 0x1915, 0x520C, L"CHAOS M1", MOUSE, kDongle, &kChaosC, ReadChaos, nullptr },
    { 0x1915, 0x531C, L"CHAOS M1 PRO", MOUSE, kUsb, &kChaosC, ReadChaos, nullptr },
    { 0x1915, 0x530B, L"CHAOS M1 PRO", MOUSE, kDongle, &kChaosB, ReadChaos, nullptr },
    { 0x1915, 0x530C, L"CHAOS M1 PRO", MOUSE, kDongle, &kChaosC, ReadChaos, nullptr },
    { 0x1915, 0x541C, L"CHAOS M2 PRO", MOUSE, kUsb, &kChaosC, ReadChaos, nullptr },
    { 0x1915, 0x540B, L"CHAOS M2 PRO", MOUSE, kDongle, &kChaosB, ReadChaos, nullptr },
    { 0x1915, 0x540C, L"CHAOS M2 PRO", MOUSE, kDongle, &kChaosC, ReadChaos, nullptr },
    { 0x1915, 0x551C, L"CHAOS M3 PRO", MOUSE, kUsb, &kChaosC, ReadChaos, nullptr },
    { 0x1915, 0x550B, L"CHAOS M3 PRO", MOUSE, kDongle, &kChaosB, ReadChaos, nullptr },
    { 0x1915, 0x550C, L"CHAOS M3 PRO", MOUSE, kDongle, &kChaosC, ReadChaos, nullptr },
    { 0x17EF, 0x61DD, L"Lenovo Legion M6X S", MOUSE, kUsb, &kPlain33, ReadLegionM6x, nullptr },
    { 0x17EF, 0x61DE, L"Lenovo Legion M6X S", MOUSE, kDongle, &kPlain33, ReadLegionM6x, nullptr },
    { 0x17EF, 0x61DA, L"Lenovo Legion M6X SE", MOUSE, kUsb, &kPlain33, ReadLegionM6x, nullptr },
    { 0x17EF, 0x61DB, L"Lenovo Legion M6X SE", MOUSE, kDongle, &kPlain33, ReadLegionM6x, nullptr },
    { 0x17EF, 0x62DD, L"Lenovo Legion M6X L", MOUSE, kUsb, &kPlain33, ReadLegionM6x, nullptr },
    { 0x17EF, 0x62DE, L"Lenovo Legion M6X L", MOUSE, kDongle, &kPlain33, ReadLegionM6x, nullptr },
    { 0x17EF, 0x60E5, L"Lenovo Legion M600", MOUSE, kUsb, &kPlain65If2, ReadLegionM600, nullptr },
    { 0x17EF, 0x60E6, L"Lenovo Legion M600", MOUSE, kDongle, &kPlain65If2, ReadLegionM600, nullptr },
    { 0x17EF, 0x6133, L"Lenovo Legion M600s", MOUSE, kUsb, &kPlain65If2, ReadLegionM600, nullptr },
    { 0x17EF, 0x6135, L"Lenovo Legion M600s", MOUSE, kDongle, &kPlain65If2, ReadLegionM600, nullptr },
    { 0x17EF, 0x6140, L"Lenovo Legion M600s", MOUSE, kDongle, &kPlain65If2, ReadLegionM600, nullptr },
    { 0x17EF, 0x6136, L"Lenovo Legion M600s Qi", MOUSE, kUsb, &kPlain65If2, ReadLegionM600, nullptr },
    { 0x17EF, 0x6138, L"Lenovo Legion M600s Qi", MOUSE, kDongle, &kPlain65If2, ReadLegionM600, nullptr },
    { 0x17EF, 0x6141, L"Lenovo Legion M600s Qi", MOUSE, kDongle, &kPlain65If2, ReadLegionM600, nullptr },
    { 0x2717, 0x5110, L"Xiaomi Wireless Mouse 4 Pro", MOUSE, kDongle, &kXiaomi4, ReadXiaomi4Pro, nullptr },
    { 0x2717, 0x5111, L"Xiaomi Wireless Mouse 4 Pro", MOUSE, kBt, &kXiaomi4, ReadXiaomi4Pro, nullptr },
    { 0x2717, 0x50A6, L"Xiaomi Mouse X1", MOUSE, kUsb, &kXiaomiX1, ReadXiaomiX1, nullptr },
    { 0x2717, 0x50A5, L"Xiaomi Mouse X1", MOUSE, kDongle, &kXiaomiX1, ReadXiaomiX1, nullptr },
    { 0x045E, 0x07B2, L"Microsoft Wireless Mobile Mouse 4000", MOUSE, kDongle, &kMs4000, ReadMobile4000, nullptr },
    { 0x0DB0, 0x1FC6, L"MSI VERSA PRO WIRELESS", MOUSE, kDongle, &kVersa, ReadVersaPro, nullptr },
    { 0x056E, 0x00E5, L"ELECOM wireless mouse", MOUSE, kBt, &kElecom, ReadElecom, nullptr },
    { 0x373B, 0x1147, L"ATK A9 PRO MAX", MOUSE, kUsb, &kHechi, ReadAtkHechi, nullptr },
    { 0x373B, 0x1148, L"ATK A9 PRO MAX", MOUSE, kDongle, &kHechi, ReadAtkHechi, nullptr },
    { 0x373B, 0x1196, L"ATK A9 PRO MAX", MOUSE, kDongle, &kHechi, ReadAtkHechi, nullptr },
    { 0x373B, 0x1282, L"ATK Duckbill ELITE", MOUSE, kUsb, &kDuckbill, ReadAtkDuckbill, nullptr },
    { 0x373B, 0x1283, L"ATK Duckbill ELITE", MOUSE, kDongle, &kDuckbill, ReadAtkDuckbill, nullptr },
    { 0x373B, 0x108B, L"ATK X1 NearLink", MOUSE, kUsb, &kNearB2, ReadAtkNearLink, nullptr },
    { 0x373B, 0x108C, L"ATK X1 NearLink", MOUSE, kDongle, &kNearB2, ReadAtkNearLink, nullptr },
    { 0x373B, 0x11B5, L"ATK A9 Ultimate NearLink", MOUSE, kUsb, &kNearB2, ReadAtkNearLink, nullptr },
    { 0x373B, 0x1156, L"ATK F1 NearLink", MOUSE, kUsb, &kNearB2, ReadAtkNearLink, nullptr },
    { 0x373B, 0x1179, L"ATK NearLink mouse", MOUSE, kDongle, &kNearB2, ReadAtkNearLink, nullptr },
    { 0x362D, 0xD204, L"JamesDonkey RSR5S", MOUSE, kUsb, &kKc2, ReadRsr5s, nullptr },
    { 0x249A, 0x5C2E, L"Valkyrie VK M3 Lite", MOUSE, kUsb, &kYjx, ReadEweadn30, nullptr },
    { 0x248A, 0x5C2E, L"Valkyrie VK M3 Lite", MOUSE, kUsb, &kYjx, ReadEweadn30, nullptr },
    { 0x248A, 0x5C2F, L"Valkyrie VK M3 Lite", MOUSE, kDongle, &kYjx, ReadEweadn30, nullptr },
    { 0x249A, 0x5E2E, L"Valkyrie VK M3", MOUSE, kUsb, &kYjx, ReadEweadn30, nullptr },
    { 0x248A, 0x5E2E, L"Valkyrie VK M3", MOUSE, kUsb, &kYjx, ReadEweadn30, nullptr },
    { 0x249A, 0x5C2F, L"LEOBOG GM2", MOUSE, kDongle, &kYjx, ReadEweadn30, nullptr },
    { 0x248A, 0x5D2E, L"LEOBOG GM2", MOUSE, kUsb, &kYjx, ReadEweadn30, nullptr },
    { 0x331A, 0x502E, L"Genesis Zircon 660 Pro", MOUSE, kDongle, &kZircon, ReadGenesis, nullptr },
    { 0x248A, 0x8373, L"SMX Bonobo V2", MOUSE, kDongle, &kZircon, ReadBonobo, nullptr },
    { 0x1B1C, 0x2B42, L"Corsair SABRE v3 PRO", MOUSE, kDongle, &kSabre, ReadSabreV3, nullptr },
    { 0x248A, 0x5B49, L"Lingbao M9", MOUSE, kUsb, &kLingbao, nullptr, PushLingbao },
    { 0x248A, 0x5B4A, L"Lingbao M9", MOUSE, kDongle, &kLingbao, nullptr, PushLingbao },
    { 0x320F, 0x221D, L"Delux M618XSD", MOUSE, kDongle, &kEvision, ReadDelux, nullptr },
    { 0x320F, 0x225A, L"Delux M800 / M600 Ultra", MOUSE, kUsb, &kEvision, ReadDelux, nullptr },
    { 0x320F, 0x226D, L"Delux M900 PRO+", MOUSE, kUsb, &kEvision, ReadDelux, nullptr },
    { 0x320F, 0x2271, L"Delux M700 PRO+", MOUSE, kUsb, &kEvision, ReadDelux, nullptr },
    { 0x320F, 0x2289, L"Delux M800 Ultra", MOUSE, kUsb, &kEvision, ReadDelux, nullptr },
    { 0x248A, 0x5B50, L"Delux M618XSD", MOUSE, kDongle, &kEvision, ReadDelux, nullptr },
    { 0x0C45, 0x1007, L"Delux M618XSD", MOUSE, kDongle, &kEvision, ReadDelux, nullptr },
    { 0x320F, 0x7062, L"HECATE G3M PRO", MOUSE, kDongle, &kEvision, ReadDelux, nullptr },
    { 0x320F, 0x706A, L"HECATE G3M PRO", MOUSE, kDongle, &kEvision, ReadDelux, nullptr },
    { 0x320F, 0x706F, L"HECATE G3M PRO", MOUSE, kDongle, &kEvision, ReadDelux, nullptr },
    { 0x320F, 0x7064, L"HECATE G4M PRO", MOUSE, kDongle, &kEvision, ReadDelux, nullptr },
    { 0x17EF, 0x61E0, L"Lenovo Legion M6X Pro 8K", MOUSE, kDongle, &kEvision, ReadDelux, nullptr },
    { 0x24AE, 0x186B, L"Rapoo VT7 ULTRA NL", MOUSE, kDongle, &kRapooBa, ReadRapooBa, nullptr },
    { 0x24AE, 0x4400, L"Rapoo VT9 Air", MOUSE, kUsb, &kRapooBa, ReadRapooBa, nullptr },
    { 0x24AE, 0x4510, L"Rapoo MT760 NL", MOUSE, kUsb, &kRapooBa, ReadRapooBa, nullptr },

    { 0x260D, 0x0037, L"DAREU A98", KEYS, kDongle, &kA98, ReadDareuA98, nullptr },
    { 0x2DC8, 0x5201, L"8BitDo Retro 108", KEYS, kDongle, &k8c33, ReadRetro108, nullptr },
    { 0x2DC8, 0x5209, L"8BitDo Retro 108", KEYS, kDongle, &k8c33, ReadRetro108, nullptr },
    { 0x2DC8, 0x520A, L"8BitDo Retro 108", KEYS, kUsb, &k8c33, ReadRetro108, nullptr },
    { 0x1EA7, 0x4884, L"AULA Neos75", KEYS, kUsb, &kVia33, ReadNeos75, nullptr },
    { 0x0C45, 0x8032, L"AULA MINI60 HE", KEYS, kUsb, &kFf68, ReadSonixInfo, nullptr },
    { 0x0C45, 0x8006, L"LANGTU T87", KEYS, kUsb, &kFf68, ReadSonixInfo, nullptr },
    { 0x0C45, 0x80A1, L"LANGTU T87 Ultra", KEYS, kUsb, &kFf68, ReadSonixInfo, nullptr },
    { 0x0C45, 0x8009, L"LANGTU LT95 / LT75 Pro", KEYS, kUsb, &kVendor33, ReadLangtu, nullptr },
    { 0x0C45, 0x800A, L"AULA F98Pro V3", KEYS, kUsb, &kVendor33, ReadLangtu, nullptr },
    { 0x36B0, 0x3025, L"WOB Zen65", KEYS, kDongle, &kViaAny, ReadPmo, nullptr },
    { 0x3299, 0x2736, L"KRUX Drox", KEYS, kDongle, &kViaAny, ReadPmo, nullptr },
    { 0x3554, 0xFA0A, L"Lofree Flow Lite84", KEYS, kDongle, &kCompx, ReadFlowLite, nullptr },
    { 0x379A, 0x0921, L"HATOR Icefall PRO", KEYS, kDongle, &kFf87, ReadIcefall, nullptr },
    { 0x19F5, 0x8F0B, L"Royal Kludge R87 Pro V2", KEYS, kDongle, &kPlain65, ReadNuphyIo, nullptr },
    { 0x3854, 0x0303, L"MelGeek MADE90", KEYS, kDongle, &kMade90, nullptr, PushMade90 },
    { 0x373B, 0x1241, L"ATK A87 Ultra", KEYS, kUsb, &kBytech, ReadBytech, nullptr },
    { 0x373B, 0x1243, L"ATK A98 Ultra", KEYS, kUsb, &kBytech, ReadBytech, nullptr },
    { 0x373B, 0x1247, L"ATK V75X Ultra", KEYS, kUsb, &kBytech, ReadBytech, nullptr },
    { 0x372E, 0x103E, L"AULA HERO Air", KEYS, kUsb, &kBytech, ReadBytech, nullptr },
    { 0x391D, 0x201C, L"VGN V98 Pro V4", KEYS, kUsb, &kBytech, ReadBytech, nullptr },
    { 0x38A6, 0x2336, L"LEOBOG wireless keyboard", KEYS, kDongle, &kBytech, ReadBytech, nullptr },
    { 0x24AE, 0x1914, L"aesco A83 Air", KEYS, kDongle, &kRapooBa, nullptr, PushAesco },
    { 0x24AE, 0x1924, L"Rapoo V700DIY", KEYS, kDongle, &kRapooBd, nullptr, PushRapooBd },
    { 0x24AE, 0x4824, L"Rapoo V700DIY", KEYS, kUsb, &kRapooBd, nullptr, PushRapooBd },
    { 0x19F5, 0x1030, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },
    { 0x19F5, 0x1031, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },
    { 0x19F5, 0x1032, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },
    { 0x19F5, 0x1033, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },
    { 0x19F5, 0x1034, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },
    { 0x19F5, 0x1035, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },
    { 0x19F5, 0x1036, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },
    { 0x19F5, 0x1037, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },
    { 0x19F5, 0x1038, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },
    { 0x19F5, 0x1039, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },
    { 0x19F5, 0x103A, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },
    { 0x19F5, 0x103B, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },
    { 0x19F5, 0x103C, L"NuPhy Node", KEYS, kUsb, &kPlain65, ReadNuphyIo, nullptr },

    { 0x391D, 0x0005, L"VGN Siren V2", HEAD, kUsb, &kSiren, ReadSirenV2, nullptr },
    { 0x391D, 0x0003, L"VGN Siren V2", HEAD, kDongle, &kSiren, ReadSirenV2, nullptr },
    { 0x391D, 0x0006, L"VGN Siren V2", HEAD, kDongle, &kSiren, ReadSirenV2, nullptr },
    { 0x391D, 0x0010, L"VGN Siren V2", HEAD, kDongle, &kSiren, ReadSirenV2, nullptr },
    { 0x040B, 0xF779, L"VGN Siren V2", HEAD, kDongle, &kSiren, ReadSirenV2, nullptr },
    { 0x260D, 0x2038, L"DAREU A3", HEAD, kDongle, &k8c64, ReadDareuA3, nullptr },
    { 0x2D99, 0xE048, L"EDIFIER Halo Space", HEAD, kUsb, &kEdifier, ReadEdifier, nullptr },
    { 0x2D99, 0xE049, L"EDIFIER Halo Space", HEAD, kDongle, &kEdifier, ReadEdifier, nullptr },
    { 0x2D99, 0xE057, L"EDIFIER Evo Space", HEAD, kDongle, &kEdifier, ReadEdifier, nullptr },
    { 0x0B05, 0x18D7, L"ROG Strix Go 2.4", HEAD, kUsb, &kAvnera, ReadAsusAvnera, nullptr },
    { 0x0B05, 0x18D6, L"ROG Strix Go 2.4", HEAD, kDongle, &kAvnera, ReadAsusAvnera, nullptr },
    { 0x0B05, 0x1963, L"TUF Gaming H3 Wireless", HEAD, kDongle, &kAvnera, ReadAsusAvnera, nullptr },
    { 0x0B05, 0x1AD3, L"ROG Cetra SpeedNova", HEAD, kDongle, &kCetra, ReadCetraSpeedNova, nullptr },
    { 0x39A5, 0x3D21, L"Misiom Aries Pro", HEAD, kDongle, &kFf90, ReadAries, nullptr },
    { 0x38A6, 0x001F, L"AULA A700", HEAD, kDongle, &kFf90, ReadBlkHeadset, nullptr },
    { 0x0D8C, 0x0334, L"iKF V11 Pro 7.1", HEAD, kDongle, &kFf90, ReadBlkHeadset, nullptr },
    { 0x4C4A, 0x4255, L"iKF V11 Pro 7.1", HEAD, kDongle, &kFf90, ReadBlkHeadset, nullptr },
    { 0x20F8, 0xA962, L"iKF V11 Pro 7.1", HEAD, kDongle, &kFf90, ReadBlkHeadset, nullptr },
    { 0x20F8, 0xA963, L"iKF V11 Pro 7.1", HEAD, kDongle, &kFf90, ReadBlkHeadset, nullptr },
    { 0x20F8, 0xA964, L"iKF V11 Pro 7.1", HEAD, kDongle, &kFf90, ReadBlkHeadset, nullptr },
    { 0x046A, 0x01ED, L"iKF V11 Pro 7.1", HEAD, kDongle, &kFf90, ReadBlkHeadset, nullptr },
    { 0x34F0, 0x3210, L"Skullcandy PLYR", HEAD, kDongle, &kRace, ReadRace, nullptr },
    { 0x34F0, 0x5310, L"Skullcandy Crusher PLYR 720", HEAD, kDongle, &kRace, ReadRace, nullptr },
    { 0x1532, 0x053C, L"Razer Barracuda", HEAD, kDongle, &kBarracuda, ReadBarracuda, nullptr },
    { 0x1395, 0x0382, L"EPOS BTD 800", HEAD, kDongle, &kEpos, ReadEpos, nullptr },
    { 0x352F, 0x0414, L"Maono PD100W", DeviceKind::Microphone, kDongle, &kMaono, ReadMaono, nullptr },
    { 0x6993, 0xB204, L"Yealink headset", HEAD, kDongle, &kFf00, ReadYealink, nullptr },
    { 0x38A6, 0x0030, L"AULA G9", HEAD, kDongle, &kG9, nullptr, PushAulaG9 },
    { 0x38A6, 0x0021, L"AULA G9", HEAD, kDongle, &kG9, nullptr, PushAulaG9 },

    { 0x0B05, 0x1C92, L"ROG Raikiri II", PAD, kDongle, &kFf03, ReadRaikiri2, nullptr },
    { 0x0955, 0x7214, L"NVIDIA SHIELD Controller", PAD, kUsb, &kShield, ReadShield, nullptr },
    { 0x4131, 0x830A, L"Leadjoy Xeno Pro", PAD, kDongle, &kLeadjoy, ReadLeadjoy, nullptr },
    { 0x4131, 0x3519, L"Leadjoy Guangjian Plus", PAD, kDongle, &kLeadjoy, ReadLeadjoy, nullptr },
    { 0x2E8A, 0x10C6, nullptr, PAD, kBt, &kPad, nullptr, PushSInput },
    { 0x2E8A, 0x10DD, nullptr, PAD, kBt, &kPad, nullptr, PushSInput },
    { 0x2E8A, 0x10DF, nullptr, PAD, kBt, &kPad, nullptr, PushSInput },
    { 0x2E8A, 0x10E0, nullptr, PAD, kBt, &kPad, nullptr, PushSInput },
    { 0x2E8A, 0x10E5, nullptr, PAD, kBt, &kPad, nullptr, PushSInput },
    { 0x38D2, 0x1014, nullptr, PAD, kBt, &kPad, nullptr, PushSInput },
};

bool Matches(const Row& row, const HidColl& c) {
    const Channel& ch = *row.channel;
    if (ch.iface >= 0 && c.iface >= 0 && c.iface != ch.iface) return false;
    if (ch.page ? c.page() != ch.page && (!ch.altPage || c.page() != ch.altPage) : c.page() < 0xFF00) return false;  // page 0: any vendor collection
    if (ch.page && !ch.anyUsage && c.usage() != ch.usage) return false;
    if (ch.in && c.inLen() != ch.in) return false;
    if (ch.out && c.outLen() < ch.out) return false;
    if (ch.feat && c.featLen() < ch.feat) return false;
    if (row.listen) return c.inLen() >= 3;
    return true;
}

constexpr ULONGLONG kKeyboardMs = 10 * 60 * 1000;  // like known_receivers.cpp: asking could wake a keyboard
constexpr ULONGLONG kSilentMs = 2 * 60 * 1000;
constexpr int kFirstTries = 5;

struct State {
    ULONGLONG nextAsk = 0;
    int misses = 0;
    bool answered = false;
    DeviceStatus last;
    std::unique_ptr<HidDev> open;  // devices that push
    std::wstring path;
};

// The newest report of a device that pushes. The first time it is given a moment to send one.
bool Listen(State& st, const HidColl& c, Decoder decode, DeviceStatus& s) {
    const bool fresh = !st.open || st.path != c.path;
    if (fresh) {
        st.open = std::make_unique<HidDev>();
        st.path = c.path;
        if (!st.open->OpenReadOnly(c)) { st.open.reset(); return false; }
    }
    bool got = false;
    Bytes r;
    // A controller sends hundreds of reports a second, so draining has a limit in time too.
    const ULONGLONG drainEnd = GetTickCount64() + 300;
    while (GetTickCount64() < drainEnd && st.open->Read(r, 20) >= 0) {
        DeviceStatus one;
        if (decode(r, one)) s = one, got = true;
    }
    const ULONGLONG end = GetTickCount64() + (fresh ? 2000 : 0);
    while (!got && GetTickCount64() < end) {
        if (st.open->Read(r, (int)(end - GetTickCount64())) < 0) break;
        got = decode(r, s);
    }
    return got;
}

}  // namespace

void PollMoreReceivers(PollContext& ctx) {
    static std::map<std::pair<USHORT, USHORT>, State> states;
    for (const Row& row : kRows) {
        const std::pair<USHORT, USHORT> id{ row.vid, row.pid };
        if (ctx.IsClaimed(row.vid, row.pid)) continue;
        const auto colls = ctx.Find(row.vid, row.pid, [&row](const HidColl& c) { return Matches(row, c); });
        if (colls.empty()) {
            states.erase(id);  // unplugged: asked at once when it comes back
            continue;
        }
        State& st = states[id];
        const ULONGLONG now = GetTickCount64();
        if (row.read && now < st.nextAsk) {
            if (st.answered) ctx.Add(st.last, row.vid, row.pid);
            continue;
        }
        DeviceStatus s;
        bool answered = false;
        const HidColl* from = nullptr;
        for (const HidColl* c : colls) {
            s = {};
            if (row.listen) {
                answered = Listen(st, *c, row.listen, s);
            } else {
                HidDev d;
                // Mice and keyboards keep their collections to themselves: feature reports need no access at all.
                if (!d.Open(*c) && !(row.channel->feat && d.OpenFeatureOnly(*c))) continue;
                answered = row.read(d, row, s);
            }
            if (answered) { from = c; break; }
            if (row.listen) break;  // one handle per device
        }
        const bool slow = row.kind == KEYS && !Cable(row) && row.read;
        if (!answered) {
            if (++st.misses >= kFirstTries && !st.answered) st.nextAsk = now + (slow ? kKeyboardMs : kSilentMs);
            if (st.answered && slow) {  // asleep: the last level stays until the next ask
                st.nextAsk = now + kKeyboardMs;
                ctx.Add(st.last, row.vid, row.pid);
            }
            continue;
        }
        st.misses = 0;
        if (!s.connected) {  // the receiver answered for a device that is off: the tray keeps its last level
            ctx.Claim(row.vid, row.pid);
            continue;
        }
        s.key = L"more:" + Hex4(row.vid) + L":" + Hex4(row.pid);
        s.name = row.name ? row.name : HidProduct(*from);
        if (s.name.empty()) s.name = row.kind == PAD ? L"Wireless controller" : L"Wireless device";
        s.kind = row.kind;
        s.via = row.via;
        s.graceSec = 1800;
        if (slow) {
            st.answered = true;
            st.nextAsk = now + kKeyboardMs;
            st.last = s;
        }
        ctx.Add(s, row.vid, row.pid);
    }
}
