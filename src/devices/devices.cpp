// Runs every driver in order. Vendor drivers go first and claim the devices they handle; the
// generic fallbacks then only look at what is left.
#include "devices.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <iterator>

#include "drivers/drivers.h"
#include "hid.h"

namespace {

std::set<std::wstring> g_remembered;

// HKCU\Software\DeviceControl\IgnoreDevices (REG_SZ): "VID:PID" pairs in hex, separated by spaces,
// commas or semicolons (e.g. "28BD:0947, 046D:C547"). No driver ever opens those devices (issue #232).
std::vector<std::pair<USHORT, USHORT>> IgnoredDevices() {
    std::vector<std::pair<USHORT, USHORT>> out;
    wchar_t buf[1024];
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\DeviceControl", L"IgnoreDevices", RRF_RT_REG_SZ, nullptr, buf, &size) !=
        ERROR_SUCCESS)
        return out;
    for (const wchar_t* p = buf; *p;) {
        unsigned vid = 0, pid = 0;
        int used = 0;
        if (swscanf(p, L" %x:%x%n", &vid, &pid, &used) == 2 && used > 0) {
            out.push_back({ (USHORT)vid, (USHORT)pid });
            p += used;
        } else {
            p++;
        }
        while (*p == L',' || *p == L';' || *p == L' ') p++;
    }
    return out;
}

}  // namespace

void RememberDevices(std::set<std::wstring> keys) { g_remembered = std::move(keys); }

using Product = std::pair<unsigned short, unsigned short>;

// Every driver, in order. `elsewhere`: it reads through Bluetooth, Windows or a service, not from a USB receiver.
struct Driver {
    void (*poll)(PollContext&);
    bool elsewhere = false;
};
static const Driver kDrivers[] = {
    { PollSinowealthReceiver },
    { PollGlorious },
    { PollGloriousModelI2 },  // Model I 2 Wireless: passive frames on 093A:821D, no query
    { PollAula },  // before Kysona (shares the 3554 vendor id) and SONiX (shares 05AC:024F)
    { PollAulaMouse },
    { PollAulaHeadset },
    { PollEweadn },  // BeiYing mice: EWEADN S9 on 372E:1026/1033/103D/1055 receivers or 1027/1029/105E/108D cables, RK M3 on 1019 / 102A, RK MG5 on 103F (AULA keeps 106C)
    { PollDareu },
    { PollPiao },  // IPI PIAO mouse on 372E:1014 receiver (and wired 1015/1028/1056)
    { PollZenith },
    { PollDarmoshark },
    { PollDarmosharkNrf },
    { PollWaizowlOgm },
    { PollAtkSerial },  // before Kysona, which shares the ATK vendor id
    { PollAtkMercury },  // before Kysona, which must not send mouse queries to the Mercury receiver
    { PollAtkKeyboard },
    { PollRedragonEvision },
    { PollPulsar },  // before Kysona, which also scans the 3710 vendor id
    { PollAtkBitmouse },  // before Kysona, which would probe the NK dongle with the wrong protocol
    { PollChimera },  // Chimera V2 mouse (3554:F512), before Kysona which shares the 3554 vendor id
    { PollHub5565Headsets },  // ATK N9 V2 headsets (373B), before Kysona, which would send them mouse frames
    { PollHecateG5mPro },
    { PollKysona },
    { PollKeychron },
    { PollIChipKeyboard },
    { PollCherry },
    { PollNuphy },
    { PollWobkey },
    { PollNuphyHalo96 },
    { PollCrociris },
    { PollXiberia },
    { PollArbiter },  // before Lamzu, which shares the 373E vendor id
    { PollLamzu },
    { PollEndgame },
    { PollEndgameWe },
    { PollVaxee },
    { PollWlmouse },
    { PollFinalmouse },
    { PollScyrox },
    { PollPwnage },  // PUC Pro Symm 3 Wireless Mouse (3662:2012), read-only report 08 battery query
    { PollNinjutso },
    { PollSprime },
    { PollRawm },
    { PollBloody },
    { PollAkko },
    { PollAkkoKeyboard },
    { PollRongyuan },
    { PollVgnTurbo },  // VGN Dragonfly Turbo (391D kc2), before the VGN client
    { PollVgnClient },  // VGN: after the drivers that already claim VGN ids (320F ATK keyboards, 3554 Kysona/AULA, 3151 Rongyuan)
    { PollAulaF99Max },  // before SONiX: the F99 MAX shares 05AC:024F but answers a different query
    { PollSonix },
    { PollSonixFefc },
    { PollAjazzAj200p },
    { PollHecateG5 },
    { PollFnatic },
    { PollAkkoHeadset },
    { PollEweadnX23 },
    { PollViaDongle },
    { PollSemico },
    { PollAjazzAk992 },
    { PollSonyInzone },
    { PollPlayStationLink },
    { PollFractal },
    { PollJabra },
    { PollJbl },
    { PollIkf },
    { PollRog },
    { PollZowie },
    { PollRoyalKludge },
    { PollMchose },
    { PollMchoseA5 },
    { PollRapoo },
    { PollAreson },
    { PollMchoseG3 },
    { PollMsi },
    { PollMachenike },  // before Ajazz in PollMiscMice, which shares the L7's 248A vendor id
    { PollNiceboy },  // exact 248A:FA02 match, also before the Ajazz / Delux pollers
    { PollMchoseModern },
    { PollXiaomi },  // exact Xiaomi 2717:50FC match
    { PollMchoseHeadset },
    { PollMchoseV9Pro },
    { PollMchoseV9Turbo },  // V9 Turbo family: bare frame, not the MC one above
    { PollVgn },
    { PollMchoseKeyboard },  // 3837:3033 receiver, before the generic fallbacks
    { PollMiscMice },
    { PollFantech },
    { PollRaigor },
    { PollDexp },  // exact 32C2:0027 match
    { PollGamebooster },  // exact 36A4 / B6A4:4000 / 4001 match
    { PollSolakaka },  // exact ELAN 04F3:026E / 026F match
    { PollRazerHeadsets },  // before the generic Razer driver, which shares the vendor id
    { PollRazerKrakenV3Pro },  // likewise
    { PollBarracudaPro },  // before the generic Razer driver as well
    { PollHyperX },
    { PollMoreHeadsets },  // before the HID++ driver
    { PollLogitechG435 },  // before the HID++ driver, which shares the vendor id
    { PollLogitechG435Acb },  // likewise
    { PollGraphite },  // same 4C4A:4155 receiver as the G435; claims only when the headset answers
    { PollLogitechG435Jieli },
    { PollLogitechG735 },  // likewise
    { PollLogitechCenturion },  // likewise
    { PollLogitechG321 },  // likewise
    { PollAstro },
    { PollLogitech },
    { PollRazer },
    { PollSteelSeriesElite },
    { PollSteelSeriesOmni },
    { PollSteelSeries },
    { PollAudeze },
    { PollEndorfy },
    { PollTurtleBeach },
    { PollRoccat },
    { PollAkg },
    { PollNzxt },
    { PollPlantronics },
    { PollScuf },
    { PollCorsair },
    { PollCoolerMaster },
    { PollPlayStation },
    { PollSwitchPro },
    { PollSteamController },
    { PollGameSir },
    { PollFlydigi },
    { PollGameSirCyclone },
    { PollGameSirSapjoy },  // Tarantula Pro / NovaPro: SAPJoy device info on FF A0 (Nova and Cyclone 2 above keep their ids)
    { PollGameSirBle, true },  // Cyclone Pro: battery over BLE; claims its dongle before the XInput fallback
    { Poll8BitDo },
    { PollBeitong },  // before the XInput fallback, which only sees the receiver as wired
    { PollMojhon },  // likewise
    { PollSonyPulse3d },
    { PollAirPods, true },  // before the Bluetooth fallback, which has no level for AirPods
    { PollPhoneLink, true },
    { PollGalaxyBuds, true },  // before the Bluetooth fallback, which skips devices already listed by name
    { PollNothingEar, true },  // before the Bluetooth fallback, which skips devices already listed by name
    { PollSonyHeadphones, true },  // before the Bluetooth fallback, which skips devices already listed by name
    { PollMotoBuds, true },  // likewise
    { PollMarshall, true },  // EMBERTON II: Windows has no level for it; before the Bluetooth fallback as well
    { PollSoundcore, true },  // before the Bluetooth fallback: works even with Hands-Free AG disabled
    { PollMoondrop, true },
    { PollDarkrim, true },
    { PollZhuAudio, true },
    { PollAlienware },
    { PollMaono },  // MAONO PD200W receiver (352F:040E), experimental battery query
    { PollPressPlayIcarus },
    { PollMl903Nearlink },
    { PollMoreReceivers },
    { PollKnownReceivers },  // after the vendor drivers: exact ids that use a shared protocol
    { PollHidBatteryClass },
    { PollJblSpeaker, true },  // before the Bluetooth fallback, which skips devices already listed by name
    { PollBluetooth, true },  // before the generic HID check: Windows' own level wins for the same device
    { PollGenericHid, true },
    { PollAutoDetect, true },  // after every vendor driver and the standard battery check: shared protocol families
    { PollArmorX, true },  // claims 045E:0B12 so the Xbox fallback skips the dongle's fake "Full" (PR #145)
    { PollXInput, true },
    { PollUnsupported, true },  // menu only: "No battery info"
    { TagBluetoothControllers, true },  // for "Disconnect idle Bluetooth controllers"
};

static std::atomic<bool> g_changed{ true };
static std::map<Product, std::set<size_t>> g_readBy;  // which drivers have read each receiver

void DevicesChanged() { g_changed = true; }

// ---- those better left alone --------------------------------------------------------------------------------------
// Many take a question as a key press: it lights them up or restarts their sleep timer, so asking every minute drains
// them (issues #191 and #315, HaloBattery #884). They are not asked while nobody touches the computer, and no more than
// every few minutes otherwise. Their last reading is repeated meanwhile.
// The sound of the Arctis Nova 5 crackles at every question (issue #4416, HeadsetControl #452): the same goes for it.
namespace {
struct Kept {
    std::vector<DeviceStatus> readings;
    ULONGLONG at = 0;
};
std::map<Product, Kept> g_kept;
constexpr ULONGLONG kKeyboardMs = 5 * 60 * 1000, kCracklingMs = 3 * 60 * 1000;

bool Crackles(const Product& id) { return id.first == 0x1038 && (id.second == 0x2232 || id.second == 0x2253 || id.second == 0x2255 || id.second == 0x2264); }

bool TouchedSince(ULONGLONG at) {
    LASTINPUTINFO last{ sizeof(last) };
    if (!GetLastInputInfo(&last)) return true;
    const ULONGLONG now = GetTickCount64();
    return now - (DWORD)((DWORD)now - last.dwTime) >= at;
}

// These answer from the receiver itself, or are known to go on sleeping.
bool Undisturbed(unsigned short vid) { return vid == 0x046D || vid == 0x1532 || vid == 0x1B1C || vid == 0x1038 || vid == 0x0B05; }

void RepeatKept(PollContext& ctx) {
    const ULONGLONG now = GetTickCount64();
    for (auto it = g_kept.begin(); it != g_kept.end();) {
        const Product id = it->first;
        const Kept& kept = it->second;
        const bool present = std::any_of(ctx.colls.begin(), ctx.colls.end(), [&](const HidColl& c) { return Product{ c.vid, c.pid } == id; });
        const bool awake = std::none_of(kept.readings.begin(), kept.readings.end(), [](const DeviceStatus& s) { return s.asleep; });
        const bool wait = Crackles(id) ? now - kept.at < kCracklingMs : !TouchedSince(kept.at) || (awake && !Undisturbed(id.first) && now - kept.at < kKeyboardMs);
        if (!present || !wait) { it = g_kept.erase(it); continue; }
        for (const auto& s : kept.readings) ctx.Add(s, id.first, id.second);
        ++it;
    }
}

void Keep(const std::vector<DeviceStatus>& devices, ULONGLONG at) {
    std::map<Product, Kept> found;
    std::set<Product> others;
    for (const auto& s : devices) {
        const Product id{ s.vid, s.pid };
        const bool still = (s.kind == DeviceKind::Keyboard || Crackles(id)) && s.connected && s.percent >= 0 && !s.OnExternalPower() && !s.retryAfterMs &&
                           s.via.find(L"Bluetooth") == std::wstring::npos;
        if (!s.vid || !s.pid || !still) { others.insert(id); continue; }
        found[id].readings.push_back(s);
        found[id].at = at;
    }
    for (auto& [id, kept] : found)
        if (!others.count(id)) g_kept.emplace(id, std::move(kept));  // one that was repeated keeps its own time
}
}  // namespace

// With `only`, asks just those receivers: Bluetooth and the generic fallbacks are left out.
static DevicePollSnapshot Poll(const std::set<Product>* only) {
    DevicePollSnapshot snapshot;
    PollContext ctx;
    ctx.seenBefore = &g_remembered;
    // Listing the devices opens every one of them, which can be felt in a game (HaloBattery issue #848): between full
    // readings the last list is good until something is plugged in or out.
    static HidInventory inventory;
    const bool changed = g_changed.exchange(false);
    if (!only || changed || !inventory.complete) inventory = EnumHidInventory();
    if (only && changed) g_changed = true;  // the full reading has to know too
    if (!only && changed) g_kept.clear();
    ctx.colls = inventory.colls;
    snapshot.presentTransports = inventory.presentTransports;
    snapshot.inventoryComplete = inventory.complete;
    auto ignored = IgnoredDevices();
    snapshot.ignoredProducts.insert(ignored.begin(), ignored.end());
    if (!ignored.empty())
        ctx.colls.erase(std::remove_if(ctx.colls.begin(), ctx.colls.end(), [&](const HidColl& c) {
                            return std::find(ignored.begin(), ignored.end(), std::make_pair(c.vid, c.pid)) != ignored.end();
                        }),
                        ctx.colls.end());
    // The others stay on the list, already claimed: taking them out would look like unplugging them, and the drivers
    // would forget what they know about them.
    std::set<size_t> wanted;
    bool every = false;
    if (only) {
        for (const auto& c : ctx.colls)
            if (!only->count({ c.vid, c.pid })) ctx.Claim(c.vid, c.pid);
        for (const Product& id : *only) {
            const auto by = g_readBy.find(id);
            if (by == g_readBy.end()) every = true;
            else wanted.insert(by->second.begin(), by->second.end());
        }
    } else {
        RepeatKept(ctx);
    }
    const ULONGLONG asked = GetTickCount64();
    HidDev::Only(only);
    for (size_t i = 0; i < std::size(kDrivers); i++) {
        if (only && (kDrivers[i].elsewhere || (!every && !wanted.count(i)))) continue;
        const auto claimed = ctx.claimed;
        const size_t before = ctx.out.size();
        kDrivers[i].poll(ctx);
        if (kDrivers[i].elsewhere || ctx.out.size() == before) continue;
        // Some drivers do not say which receiver a reading comes from. When they took just one, it is that one.
        std::vector<Product> taken;
        std::set_difference(ctx.claimed.begin(), ctx.claimed.end(), claimed.begin(), claimed.end(), std::back_inserter(taken));
        for (size_t n = before; n < ctx.out.size(); n++) {
            DeviceStatus& s = ctx.out[n];
            if (!s.vid && !s.pid && taken.size() == 1) s.vid = taken[0].first, s.pid = taken[0].second;
            if (s.vid && s.pid) g_readBy[{ s.vid, s.pid }].insert(i);
        }
    }
    HidDev::Only(nullptr);
    // One that was read before and now misses an answer is no stranger: it would be shown twice.
    ctx.out.erase(std::remove_if(ctx.out.begin(), ctx.out.end(), [](const DeviceStatus& s) {
                      return s.unsupported && std::any_of(g_readBy.begin(), g_readBy.end(), [&](const auto& known) {
                                 wchar_t key[32];
                                 swprintf(key, 32, L"unsupported:%04X:%04X", known.first.first, known.first.second);
                                 return s.key == key;
                             });
                  }),
                  ctx.out.end());
    if (!only) Keep(ctx.out, asked);
    snapshot.transportOutcomes = std::move(ctx.transportOutcomes);
    snapshot.slotOutcomes = std::move(ctx.slotOutcomes);
    snapshot.devices = DedupeByKey(std::move(ctx.out));
    return snapshot;
}

DevicePollSnapshot PollDevicesSnapshot() { return Poll(nullptr); }

std::vector<DeviceStatus> PollReceivers(const std::set<std::pair<unsigned short, unsigned short>>& ids) {
    std::set<Product> asked;
    std::remove_copy_if(ids.begin(), ids.end(), std::inserter(asked, asked.end()), Crackles);
    if (asked.empty()) return {};
    auto devices = Poll(&asked).devices;
    devices.erase(std::remove_if(devices.begin(), devices.end(), [&](const DeviceStatus& d) { return !ids.count({ d.vid, d.pid }); }), devices.end());
    return devices;
}

std::vector<DeviceStatus> PollAllDevices() {
    return PollDevicesSnapshot().devices;
}

void ShutdownDevices() {
    ShutdownAirPods();
}

std::wstring DescribeReceiver(unsigned short vid, unsigned short pid) {
    std::wstring out;
    for (const auto& c : EnumHidInventory().colls) {
        if (c.vid != vid || c.pid != pid) continue;
        wchar_t line[160];
        swprintf(line, 160, L"HID: interface %d, %04X:%04X, in %d, out %d, feature %d\r\n", c.iface, c.page(), c.usage(), c.inLen(), c.outLen(), c.featLen());
        out += line;
    }
    return out;
}
