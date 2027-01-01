// FNATIC BOLT and EWEADN X23 Pro.
#include "drivers.h"

#include <algorithm>
#include <map>
#include <memory>

#include "ask.h"

// FNATIC BOLT on its wireless receiver (2F0E:0203) or USB cable (2F0E:0204); from USBPcap captures. A read-only 0C query on the receiver's interface 1 (vendor collection
// 00FF:0001, 65-byte reports) answers 0C LL (level %). The cable's own 0C reply can say 100 % all along, so it is
// never asked: with the cable plugged in the mouse is shown on the cable, charging (inferred, not a hardware flag),
// with the receiver's level, or the last receiver level for up to 15 minutes.
void PollFnatic(PollContext& ctx) {
    constexpr USHORT kVid = 0x2F0E, kReceiver = 0x0203, kCable = 0x0204;
    static int lastLevel = -1;
    static ULONGLONG lastAt = 0;
    auto any = [](const HidColl&) { return true; };
    bool cable = !ctx.Find(kVid, kCable, any).empty(), dongle = !ctx.Find(kVid, kReceiver, any).empty();
    if (!cable && !dongle) return;
    if ((cable && ctx.IsClaimed(kVid, kCable)) || (dongle && ctx.IsClaimed(kVid, kReceiver))) return;
    int level = -1;
    if (dongle) {
        for (const HidColl* c : ctx.Find(kVid, kReceiver, [](const HidColl& c) {
                 return c.iface == 1 && c.page() == 0x00FF && c.usage() == 0x0001 && c.inLen() == 65 && c.outLen() == 65;
             })) {
            HidDev d;
            if (!d.Open(*c)) continue;
            if (AskHid(d, { 0x00, 0x0C }, 1200, [&](const std::vector<BYTE>& r) {
                    if (r.size() != 64 || r[0] != 0x0C || r[1] > 100) return false;
                    level = r[1];
                    return true;
                }))
                break;
        }
    }
    ULONGLONG now = GetTickCount64();
    if (level >= 0) {
        lastLevel = level;
        lastAt = now;
    } else if (lastLevel >= 0 && now - lastAt <= 15 * 60 * 1000) {
        level = lastLevel;
    } else {
        lastLevel = -1;
    }
    DeviceStatus s;
    s.key = L"fnatic:bolt";
    s.name = L"FNATIC BOLT";
    s.kind = DeviceKind::Mouse;
    s.via = cable ? L"USB cable" : L"2.4 GHz receiver";
    s.graceSec = 60;
    s.percent = level;
    s.charging = cable && level != 100;
    if (!cable && level < 0) s.connected = false;
    ctx.Add(s, kVid, cable ? kCable : kReceiver);
    if (cable) ctx.Claim(kVid, kCable);
    if (dongle) ctx.Claim(kVid, kReceiver);
}

// EWEADN X23 Pro on its 2.4 GHz receiver (04F3:026F, "X23 Pro Receiver"). Protocol as documented by
// eweadn-battery-tray (MIT, github.com/17iii/eweadn-battery-tray, EweadnBattery.cs), verified on real 04F3:026F
// hardware: the 000A:0000 collection (32-byte input report) pushes
// 04 01 02 02 LL ... (LL = level %) about every 5 s with nothing written. No charging flag. The handle stays open
// between polls so the reports queue up.
static void PollX23(PollContext& ctx, USHORT kPid) {
    constexpr USHORT kVid = 0x04F3;
    static std::map<USHORT, std::map<std::wstring, std::unique_ptr<HidDev>>> handles;
    auto& open = handles[kPid];
    if (ctx.IsClaimed(kVid, kPid)) return;
    auto colls = ctx.Find(kVid, kPid, [](const HidColl& c) { return c.page() == 0x000A && c.inLen() == 32; });
    // The Solakaka SM809 Pro has the same id and collection (solakaka.cpp): its receiver is told apart by its name.
    colls.erase(std::remove_if(colls.begin(), colls.end(), [&](const HidColl* c) { return !open.count(c->path) && HidProduct(*c) == L"2.4G Wireless mouse"; }), colls.end());
    for (auto it = open.begin(); it != open.end();)
        it = std::any_of(colls.begin(), colls.end(), [&](const HidColl* c) { return c->path == it->first; }) ? std::next(it) : open.erase(it);
    if (colls.empty()) return;
    auto levelOf = [](const std::vector<BYTE>& r) {
        const bool ours = r.size() >= 5 && r[0] == 0x04 && (r[1] | r[2] | r[3]) && !(r[2] == 0x01 && r[3] == 0x01);  // 01 01: Solakaka's
        return ours && r[4] <= 100 ? (int)r[4] : -1;
    };
    DeviceStatus s;
    s.key = kPid == 0x026F ? L"eweadn:026f" : L"eweadn:026d";
    s.name = L"EWEADN X23 Pro";
    s.kind = DeviceKind::Mouse;
    s.via = L"2.4 GHz receiver";
    s.graceSec = 1800;
    s.connected = false;
    for (const HidColl* c : colls) {
        auto& d = open[c->path];
        bool fresh = !d;
        if (fresh) {
            d = std::make_unique<HidDev>();
            if (!d->OpenReadOnly(*c)) { open.erase(c->path); continue; }
        }
        // A handle open since the last poll has queued every report: nothing there means the mouse is off.
        ULONGLONG end = GetTickCount64() + (fresh ? 6000 : 0);
        std::vector<BYTE> r;
        int level = -1;
        // Drain what queued since the last poll (the newest counts), then wait for one if nothing was there.
        for (int i = 0; i < 64 && d->Read(r, 30) >= 0; i++)
            if (const int read = levelOf(r); read >= 0) level = read;
        while (level < 0) {
            int left = (int)((LONGLONG)end - (LONGLONG)GetTickCount64());
            if (left <= 0 || d->Read(r, left) < 0) break;
            level = levelOf(r);
        }
        // Silent: the mouse is off, or the receiver was taken out and put back and the handle is dead. A new one serves both.
        if (level < 0 && !fresh) {
            d->Close();
            if (!d->OpenReadOnly(*c)) open.erase(c->path);
        }
        if (level >= 0) {
            s.percent = level;
            s.connected = true;
            break;
        }
    }
    ctx.Add(s, kVid, kPid);
}

void PollEweadnX23(PollContext& ctx) {
    PollX23(ctx, 0x026F);
    PollX23(ctx, 0x026D);  // the same mouse's other receiver id (Octans), untested
}
