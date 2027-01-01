// Akko Verge S9 Ultra headset: dongle 36EB:1087, and 36EB:0087 on its USB cable.
// The dongle answers 64-byte reports on 008C:0001 (or 000C:0001):
//   request [02][cmd][01][00 ...][crc hi][crc lo]     cmd 10 = is the headset linked, 12 = battery
//   reply   [02][cmd][01][..][value]...[crc hi][crc lo]   value: 1 / 0 linked, or 1..100
//   crc = CRC-16 (reflected, polynomial 8005, start FFFF) of the first 62 bytes
// The dongle does not tell charging; the maker's program takes the cable's presence for it.
// Protocol from HaloBattery (AkkoS9Provider.cs, from an owner's USB capture); untested here.
#include "drivers.h"

#include <algorithm>

namespace {

constexpr USHORT kVid = 0x36EB, kDongle = 0x1087, kCable = 0x0087;

USHORT Crc(const std::vector<BYTE>& r) {
    unsigned crc = 0xFFFF;
    for (size_t i = 0; i < 62; i++) {
        crc ^= r[i];
        for (int bit = 0; bit < 8; bit++) crc = crc & 1 ? (crc >> 1) ^ 0x8005 : crc >> 1;
    }
    return (USHORT)crc;
}

// The value the dongle answers to `cmd`, or -1.
int Ask(HidDev& d, BYTE cmd) {
    std::vector<BYTE> req(64, 0), r;
    req[0] = 0x02;
    req[1] = cmd;
    req[2] = 0x01;
    const USHORT crc = Crc(req);
    req[62] = (BYTE)(crc >> 8);
    req[63] = (BYTE)crc;
    for (int attempt = 0; attempt < 2; attempt++) {
        d.Flush();
        if (!d.Write(req)) return -1;
        const ULONGLONG end = GetTickCount64() + 400;
        for (;;) {
            const int left = (int)((LONGLONG)end - (LONGLONG)GetTickCount64());
            if (left <= 0 || d.Read(r, left) < 0) break;
            if (r.size() >= 64 && r[0] == 0x02 && r[1] == cmd && r[2] == 0x01 && ((r[62] << 8) | r[63]) == Crc(r)) return r[4];
        }
    }
    return -1;
}

}  // namespace

void PollAkkoHeadset(PollContext& ctx) {
    static int last = -1;
    if (ctx.IsClaimed(kVid, kDongle)) return;
    DeviceStatus s;
    s.key = L"akko:1087";
    s.name = L"Akko Verge S9 Ultra";
    s.kind = DeviceKind::Headset;
    s.graceSec = 60;
    bool cable = false;
    for (const auto& c : ctx.colls) cable |= c.vid == kVid && c.pid == kCable;
    if (cable) {
        s.via = L"USB cable";
        s.percent = last;
        s.charging = true;
        ctx.Add(s, kVid, kCable);
        ctx.Claim(kVid, kDongle);
        return;
    }
    if (std::none_of(ctx.colls.begin(), ctx.colls.end(), [](const HidColl& c) { return c.vid == kVid && c.pid == kDongle; })) last = -1;
    s.via = L"2.4 GHz receiver";
    for (USHORT page : { (USHORT)0x008C, (USHORT)0x000C }) {
        for (const HidColl* c : ctx.Find(kVid, kDongle, [page](const HidColl& c) { return c.page() == page && c.usage() == 0x0001 && c.outLen() == 64 && c.inLen() == 64; })) {
            HidDev d;
            if (!d.Open(*c)) continue;
            const int linked = Ask(d, 0x10);
            if (linked != 0 && linked != 1) continue;
            s.connected = linked == 1;
            if (s.connected) {
                const int level = Ask(d, 0x12);
                if (level >= 1 && level <= 100) s.percent = last = level;
            }
            ctx.Add(s, kVid, kDongle);
            return;
        }
    }
}
