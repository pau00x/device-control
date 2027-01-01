// Battery of wireless devices on the Windows 11 taskbar.
#include <windows.h>
#include <dbt.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <initguid.h>
#include <hidclass.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <set>

#include "activity.h"
#include "app.h"
#include "canvas.h"
#include "history.h"
#include "install.h"
#include "language.h"
#include "readings.h"
#include "toast.h"
#include "update.h"

namespace {

constexpr wchar_t kClass[] = APP_ID L"Main";
constexpr wchar_t kSettings[] = L"Software\\" APP_ID, kHidden[] = L"Software\\" APP_ID L"\\Hidden", kAlerts[] = L"Software\\" APP_ID L"\\Alerts";
constexpr UINT kResults = WM_APP + 1, kOpen = WM_APP + 2, kTestAlert = WM_APP + 3, kNotice = WM_APP + 4, kOutputs = WM_APP + 5,
               kLinks = WM_APP + 6, kSoundChanged = WM_APP + 7, kPrinters = WM_APP + 8, kPressed = WM_APP + 9, kUpdate = WM_APP + 10, kNoise = WM_APP + 11;
#ifdef TEST_COPY
constexpr DWORD kFirstCheckMs = 3000;
#else
constexpr DWORD kFirstCheckMs = 60000;
#endif
constexpr DWORD kPollMs = 60000, kLinkMs = 3000;
enum Timer : UINT_PTR { kPlaceTimer = 1, kNoticeTimer, kTrimTimer, kSoundTimer, kUpdateTimer, kMiceTimer };
// An `echo` mouse that has been still for this long is taken for asleep; what is asleep for this long, for switched off.
constexpr ULONGLONG kStillMs = 3 * 60000, kGoneMs = 10 * 60000;

HWND g_wnd;
HANDLE g_stop, g_refresh;
UINT g_taskbarCreated;
volatile LONG g_settle = 3;  // consecutive polls left after starting up or plugging something in

struct Entry {
    DeviceStatus status;
    int lastPercent = -1;
    std::wstring lastText;
    ULONGLONG lastSeen = 0;
    int misses = 0;
    ULONGLONG dimSince = 0;  // asleep or silent since then; 0: awake
    bool doubtful = false;  // it has said once that it is off: it has to repeat it
    bool warned = false;
    int lowReads = 0;      // consecutive low readings
    bool rising = false;   // it has been seen charging without reaching the charge alert
    int fullReads = 0;     // and consecutive readings having reached it
    bool suspect = false;  // the last one dropped too suddenly: it has to be repeated
};
std::map<std::wstring, Entry> g_entries;
readings::Charge g_charge;
std::vector<Item> g_items;
ULONGLONG g_readAt;

// Receivers watched closely: those of headsets, to change the sound output as soon as they are switched on or off, and
// those that know at once when their device is switched off.
using Receivers = std::set<std::pair<unsigned short, unsigned short>>;
SRWLOCK g_watchLock = SRWLOCK_INIT;
Receivers g_watched;

// ---- background reading -------------------------------------------------------------------------------------

DWORD WINAPI Worker(LPVOID) {
    HANDLE events[] = { g_stop, g_refresh };
    // Between full readings, it only asks the watched receivers (about 50 ms each time).
    auto pause = [&](DWORD wait) {
        const ULONGLONG end = GetTickCount64() + wait;
        for (;;) {
            AcquireSRWLockShared(&g_watchLock);
            const Receivers watched = g_watched;
            ReleaseSRWLockShared(&g_watchLock);
            const ULONGLONG now = GetTickCount64();
            if (now >= end) return (DWORD)WAIT_TIMEOUT;
            const DWORD left = (DWORD)(end - now), slice = watched.empty() ? left : std::min(left, kLinkMs);
            const DWORD woken = WaitForMultipleObjects(2, events, FALSE, slice);
            if (woken != WAIT_TIMEOUT) return woken;
            if (watched.empty() || left <= kLinkMs) continue;
            auto* devices = new std::vector<DeviceStatus>(PollReceivers(watched));
            if (!PostMessageW(g_wnd, kLinks, 0, (LPARAM)devices)) delete devices;
        }
    };
    for (;;) {
        auto* devices = new std::vector<DeviceStatus>(PollAllDevices());
        DWORD wait = kPollMs;
        // Right after starting, resuming or connecting, the wireless link takes a while to be ready.
        if (InterlockedCompareExchange(&g_settle, 0, 0) > 0) wait = InterlockedDecrement(&g_settle) >= 1 ? 3000 : 8000;
        for (const auto& d : *devices)
            if (d.retryAfterMs) wait = std::min<DWORD>(wait, d.retryAfterMs);
        if (!PostMessageW(g_wnd, kResults, 0, (LPARAM)devices)) delete devices;
        if (pause(wait) == WAIT_OBJECT_0) return 0;
    }
}

// ---- noise control ------------------------------------------------------------------------------------------

struct Noise {
    std::wstring key, name;
    unsigned want = noise::None;
    noise::State state;
    bool answered = false;
};
std::map<std::wstring, noise::State> g_noise;  // what each headset last said
std::map<std::wstring, Noise> g_noiseNext;     // still to be asked; the last thing the user chose replaces the previous one
bool g_noiseBusy;                              // one at a time: headphones take a single link

DWORD WINAPI AskHeadset(LPVOID param) {
    std::unique_ptr<Noise> ask((Noise*)param);
    ask->answered = noise::Control(ask->key, ask->name, ask->want, ask->state);
    if (PostMessageW(g_wnd, kNoise, 0, (LPARAM)ask.get())) ask.release();
    return 0;
}

void NextNoise() {
    if (g_noiseBusy || g_noiseNext.empty()) return;
    auto ask = std::make_unique<Noise>(std::move(g_noiseNext.begin()->second));
    g_noiseNext.erase(g_noiseNext.begin());
    if (HANDLE thread = CreateThread(nullptr, 0, AskHeadset, ask.get(), 0, nullptr)) {
        ask.release();
        g_noiseBusy = true;
        CloseHandle(thread);
    }
}

void NoiseArrived(const Noise& said) {
    g_noiseBusy = false;
    // Failing to change it does not mean it has none: the page goes back to the mode it was in.
    if (said.answered) g_noise[said.key] = said.state;
    else if (!said.want) g_noise.erase(said.key);
    if (!g_noiseNext.count(said.key)) {
        const auto now = g_noise.find(said.key);
        flyout::UpdateNoise(said.key, now == g_noise.end() ? noise::State{} : now->second);
    }
    NextNoise();
}

// ---- alerts -------------------------------------------------------------------------------------------------

NOTIFYICONDATAW NoticeIcon() {
    NOTIFYICONDATAW n{ sizeof(n) };
    n.hWnd = g_wnd;
    n.uID = 1;
    return n;
}

HICON g_noticeImage;  // Explorer reads it later: if destroyed earlier, the alert never shows

// Without installing there are no lasting notifications, so it uses the balloon of an icon that only exists meanwhile.
void Notify(const toast::Notice& notice) {
    if (toast::Show(notice)) return;
    NOTIFYICONDATAW n = NoticeIcon();
    n.uFlags = NIF_ICON | NIF_TIP | NIF_INFO | NIF_MESSAGE;
    n.uCallbackMessage = kNotice;
    n.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    wcsncpy_s(n.szTip, AppName().c_str(), _TRUNCATE);
    wcsncpy_s(n.szInfoTitle, notice.title.c_str(), _TRUNCATE);
    wcsncpy_s(n.szInfo, notice.text.c_str(), _TRUNCATE);
    const int size = GetSystemMetrics(SM_CXICON);
    Canvas image(size, size, 96 * size / 16 * 7 / 10);  // with padding around it, like the ones in Windows notifications
    image.Icon(notice.glyph, { 0, 0, size, size }, AppTheme().text);
    if (g_noticeImage) DestroyIcon(g_noticeImage);
    n.hBalloonIcon = g_noticeImage = image.ToIcon();
    n.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON;
    if (!Shell_NotifyIconW(NIM_ADD, &n)) Shell_NotifyIconW(NIM_MODIFY, &n);
    SetTimer(g_wnd, kNoticeTimer, 15000, nullptr);
}

void Warn(const Entry& e, const wchar_t* title, const std::wstring& text) {
    const DeviceStatus& s = e.status;
    Notify({ title, s.name + L": " + text, Glyph(s.kind, s.via.find(L"Bluetooth") != std::wstring::npos), L"battery-" + std::to_wstring(std::hash<std::wstring>()(s.key)), s.key });
}

// A single reading can be wrong, especially if another program asks at the same time: it alerts on the second one.
void WarnIfNeeded(Entry& e) {
    const DeviceStatus& s = e.status;
    if (s.percent < 0 || s.asleep) return;
    const settings::Alerts alerts = settings::AlertsFor(s.key);
    if (s.OnExternalPower() || s.percent > alerts.lowAt + 5) e.warned = false;
    e.lowReads = s.percent <= alerts.lowAt ? e.lowReads + 1 : 0;
    if (e.lowReads >= 2 && !s.OnExternalPower() && !e.warned) {
        e.warned = true;
        if (alerts.low) Warn(e, T(L"Batería baja", L"Low battery"), readings::Rough(s) ? T(L"hay que cargarla pronto", L"it needs charging soon") : T(L"queda un ", L"") + std::to_wstring(s.percent) + T(L" %", L"% left"));
    }
    // Once per charge, and only if it was seen charging: something already full is no news.
    if (s.percent < alerts.fullAt && !s.FullyCharged()) {
        e.rising = s.charging;
        e.fullReads = 0;
    } else if (!s.OnExternalPower() && s.percent < 100) {
        e.rising = false;  // unplugged right when it got there: it needs no telling
    } else if (e.rising && ++e.fullReads >= 2) {
        e.rising = false;
        const bool whole = s.percent >= 100 || s.FullyCharged();
        if (alerts.full) Warn(e, whole ? T(L"Carga completa", L"Fully charged") : T(L"Batería cargada", L"Battery charged"), (whole ? L"" : T(L"al ", L"at ") + std::to_wstring(s.percent) + T(L" %, ", L"%, ")) + std::wstring(T(L"ya se puede desenchufar", L"you can unplug it")));
    }
}

// ---- from readings to interface -----------------------------------------------------------------------------

std::wstring LinkText(const std::wstring& via) {
    if (via.find(L"2.4") != std::wstring::npos) return T(L"2,4 GHz", L"2.4 GHz");
    if (via.find(L"USB") != std::wstring::npos) return T(L"Cable USB", L"USB cable");
    if (via.find(L"Bluetooth") != std::wstring::npos) return L"Bluetooth";
    return via;
}

std::wstring LevelText(const std::wstring& text) {
    static const std::map<std::wstring, std::wstring> names = {
        { L"Full", T(L"Llena", L"Full") }, { L"High", T(L"Alta", L"High") }, { L"Medium", T(L"Media", L"Medium") }, { L"Low", T(L"Baja", L"Low") },
        { L"Critical", T(L"Crítica", L"Critical") }, { L"Empty", T(L"Vacía", L"Empty") }, { L"Good", T(L"Buena", L"Good") },
    };
    auto it = names.find(text);
    return it == names.end() ? text : it->second;
}

// What a reader suggests when it finds the device but not its level.
std::wstring Advice(const std::wstring& note) {
    if (note.find(L"Steam") != std::wstring::npos) return T(L"Se ve al jugar o con Steam", L"Shown while playing or with Steam");
    if (note.find(L"unplug the dongle") != std::wstring::npos) return T(L"Desenchufa y enchufa su receptor", L"Unplug its receiver and plug it back in");
    return T(L"Sin información de batería", L"No battery information");
}

// Few receivers tell a device that is asleep from one that is switched off, so after a while it stops being shown. It comes
// back as soon as it answers. A mouse that is moving is there, even if the program of its maker does not let it be read.
bool Gone(const Entry& e) {
    if (!e.dimSince || e.status.graceSec > 1800) return false;  // that long, it is one that speaks once an hour
    ULONGLONG alive = e.dimSince;
    if (e.status.kind == DeviceKind::Mouse) alive = std::max(alive, activity::HeardAt({ e.status.vid, e.status.pid }));
    return GetTickCount64() - alive >= kGoneMs;
}

bool Still(const DeviceStatus& s) {
    if (!s.echo || s.kind != DeviceKind::Mouse) return false;
    const ULONGLONG heard = activity::HeardAt({ s.vid, s.pid });
    return heard ? GetTickCount64() - heard >= kStillMs : !s.perhapsKeyboard;
}

void WatchMice() {
    std::set<activity::Id> mice;
    for (const auto& [key, e] : g_entries)
        if (e.status.kind == DeviceKind::Mouse && e.status.connected && e.status.vid && (e.status.echo || e.dimSince)) mice.insert({ e.status.vid, e.status.pid });
    activity::Watch(g_wnd, kMiceTimer, mice);
}

void Show() {
    g_items.clear();
    for (const auto& [key, e] : g_entries) {
        const DeviceStatus& s = e.status;
        if (!s.connected || Gone(e)) continue;  // disconnected devices are not shown
        Item i;
        i.key = key;
        i.name = s.name.substr(0, s.unsupported ? s.name.rfind(L" (") : std::wstring::npos);  // without the "(VID:PID)"
        i.kind = s.kind;
        i.bluetooth = s.via.find(L"Bluetooth") != std::wstring::npos;
        const bool answers = !s.asleep && e.misses < 2;
        // Some give no level while they charge: the last one is shown, and the charge is as real as ever.
        const bool live = answers && (s.percent >= 0 || !s.levelText.empty() || s.OnExternalPower());
        i.percent = s.percent >= 0 && !readings::Rough(s) ? s.percent : e.lastPercent;
        const std::wstring text = s.levelText.empty() ? e.lastText : s.levelText;
        i.value = i.percent >= 0 ? std::to_wstring(i.percent) + L"%" : LevelText(text);
        i.dim = !live && !i.value.empty();
        i.charging = live && s.charging && !s.FullyCharged();
        i.hidden = settings::IsHidden(key);
        i.status = i.value.empty() && !i.charging ? (s.asleep ? T(L"En reposo", L"Asleep") : s.note.empty() ? T(L"Sin información de batería", L"No battery information") : Advice(s.note))
                   : i.dim          ? (answers ? T(L"Último valor", L"Last value") : T(L"En reposo, último valor", L"Asleep, last value"))
                   : s.FullyCharged() ? T(L"Carga completa", L"Fully charged")
                   : i.charging     ? T(L"Cargando", L"Charging")
                                    : T(L"Conectado", L"Connected");
        if (key == L"unsupported:25A7:FA70") {
            // Receiver common to many keyboards. Its only readable report is a fixed block that identifies it: the battery
            // does not reach the PC (measured here and in BatteryHub, issues 4092 and 5066). Over Bluetooth it does.
            i.name = T(L"Teclado 2,4 GHz", L"2.4 GHz keyboard");
            i.kind = DeviceKind::Keyboard;
            i.status = T(L"Su receptor no transmite la batería", L"Its receiver does not send the battery");
        }
        const bool draining = live && i.percent >= 0 && !s.OnExternalPower();
        i.link = LinkText(s.via);
        std::wstring brief;
        if (i.percent >= 0 && !s.OnExternalPower()) {
            const estimate::Result left = history::Left(key, i.percent);
            i.left = history::LeftText(left);
            brief = i.left.empty() ? T(L"Calculando tiempo", L"Calculating time") : i.left;
            if (i.left.empty()) i.left = history::WaitText(left, i.percent);
        }
        if (!s.via.empty()) i.status = draining ? i.link + L" · " + brief : i.status + L" · " + i.link;
        g_items.push_back(std::move(i));
    }
    // First the ones placed by the user; the rest, after them and with those that report battery first.
    const std::vector<std::wstring> order = settings::List(L"Order");
    auto rank = [&](const Item& i) {
        const size_t at = std::find(order.begin(), order.end(), i.key) - order.begin();
        return at < order.size() ? at : order.size() + i.value.empty();
    };
    std::stable_sort(g_items.begin(), g_items.end(), [&](const Item& a, const Item& b) { return rank(a) < rank(b); });
    strip::Update(g_items);
    flyout::Update(g_items, g_readAt);
}

// ---- sound output -------------------------------------------------------------------------------------------

std::vector<Output> g_outputs;    // all the ones Windows considers active
std::set<std::wstring> g_ready;   // the ones that were on the last time it was checked
std::wstring g_active;            // and the one that was playing
std::vector<Output> g_inputs;     // the same with the microphones
std::set<std::wstring> g_heard;
std::wstring g_input;
bool g_taken;                     // another app holds the keyboard shortcut
bool g_routed;                    // there is already a first time to compare with

const Entry* ReceiverOf(const Output& o) {
    const Entry* found = nullptr;
    if (o.vid)
        for (const auto& [key, e] : g_entries)
            if (e.status.vid == o.vid && e.status.pid == o.pid && !e.status.unsupported && (e.status.kind == DeviceKind::Headset || e.status.kind == DeviceKind::Speaker)) {
                found = &e;
                if (e.status.connected) break;
            }
    return found;
}

// A USB receiver keeps its output alive with the headset off: only the receiver knows whether it is on.
bool IsOn(const Output& o) {
    const Entry* receiver = ReceiverOf(o);
    return !receiver || receiver->status.connected;
}

void ShowOutputs() {
    std::vector<Output> visible;  // what is off is not shown, as in the device list
    for (const auto& o : g_outputs)
        if (o.active || IsOn(o)) visible.push_back(o);
    const auto input = std::find_if(g_inputs.begin(), g_inputs.end(), [](const Output& i) { return i.active; });
    flyout::UpdateOutputs(visible, input == g_inputs.end() ? L"" : input->name);
}

size_t Position(const std::vector<std::wstring>& list, const std::wstring& id) { return std::find(list.begin(), list.end(), id) - list.begin(); }

void Remember(const wchar_t* name, const std::wstring& id) {
    std::vector<std::wstring> used = settings::List(name);
    if (!used.empty() && used.front() == id) return;
    used.erase(std::remove(used.begin(), used.end(), id), used.end());
    used.insert(used.begin(), id);
    if (used.size() > 8) used.resize(8);
    settings::SetList(name, used);
}

// The microphone that goes with that output, or empty if nothing has to change. When moving to a headset (`theirs`) it
// is its own. Otherwise the current one stays while it is on; once off, the last one used comes back.
std::wstring InputFor(const Output* output, bool theirs) {
    if (!settings::Get(L"AutoInput", true)) return {};
    const std::vector<std::wstring> used = settings::List(L"Inputs");
    const Output *own = nullptr, *last = nullptr, *active = nullptr;
    for (const auto& i : g_inputs) {
        if (!IsOn(i)) continue;
        if (output && !i.container.empty() && i.container == output->container) own = &i;
        if (i.active) active = &i;
        const size_t rank = Position(used, i.id);
        if (rank < used.size() && (!last || rank < Position(used, last->id))) last = &i;
    }
    const Output* pick = theirs && own ? own : active ? active : last ? last : own;
    return pick && !pick->active ? pick->id : L"";
}

void Switch(const std::wstring& output, const std::wstring& input) {
    // Without waiting for Windows, which confirms it later.
    if (!output.empty()) for (auto& o : g_outputs) o.active = o.id == output;
    if (!input.empty()) for (auto& i : g_inputs) i.active = i.id == input;
    audio::Select(output, input, g_wnd, kOutputs);
}

// Something was switched on or off, or the output changed: decides where the sound should go.
void Route() {
    if (!g_readAt || g_outputs.empty()) return;  // it is not known yet what is on
    const bool automatic = settings::Get(L"AutoOutput", false);
    std::set<std::wstring> ready;
    Receivers watched;
    const Output *active = nullptr, *arrived = nullptr;
    for (const auto& o : g_outputs) {
        if (IsOn(o)) ready.insert(o.id);
        if (automatic && ReceiverOf(o)) watched.insert({ o.vid, o.pid });
        if (o.active) active = &o;
        // A monitor waking up does not count: nobody expects the sound to go with it.
        if (g_routed && ready.count(o.id) && !g_ready.count(o.id) && o.glyph != kScreenGlyph) arrived = &o;
    }
    for (const auto& [key, e] : g_entries)
        if (e.status.watch) watched.insert({ e.status.vid, e.status.pid });
    AcquireSRWLockExclusive(&g_watchLock);
    const bool more = !std::includes(g_watched.begin(), g_watched.end(), watched.begin(), watched.end());
    g_watched = watched;
    ReleaseSRWLockExclusive(&g_watchLock);
    if (more) SetEvent(g_refresh);  // the reading thread may be in the middle of a long wait

    const std::vector<std::wstring> used = settings::List(L"Outputs");
    const Output* next = nullptr;
    const bool lost = g_routed ? g_ready.count(g_active) && !ready.count(g_active) : active && !ready.count(active->id);
    if (automatic && arrived) {
        next = arrived;
    } else if (automatic && lost) {
        // The last one used that is still on; if there is none, headsets before speakers and speakers before monitors.
        auto rank = [&](const Output& o) {
            const size_t at = Position(used, o.id);
            return at < used.size() ? at : used.size() + (o.glyph == kScreenGlyph ? 2 : o.glyph == kSpeakerGlyph ? 1 : 0);
        };
        for (const auto& o : g_outputs)
            if (ready.count(o.id) && (!next || rank(o) < rank(*next))) next = &o;
    }
    std::set<std::wstring> heard;
    for (const auto& i : g_inputs)
        if (IsOn(i)) heard.insert(i.id);
    auto input = std::find_if(g_inputs.begin(), g_inputs.end(), [](const Output& i) { return i.active; });
    // If the headset whose microphone is in use is switched off, another one is needed, wherever the sound goes.
    const bool mute = g_routed ? g_heard.count(g_input) && !heard.count(g_input) : input != g_inputs.end() && !heard.count(input->id);
    const std::wstring hear = automatic && (next || mute) ? InputFor(next ? next : active, arrived) : L"";
    const std::wstring play = next && !next->active ? next->id : L"";
    if (!play.empty() || !hear.empty()) Switch(play, hear);
    if (next) active = next;
    input = std::find_if(g_inputs.begin(), g_inputs.end(), [](const Output& i) { return i.active; });
    g_heard = std::move(heard);
    g_input = input == g_inputs.end() ? L"" : input->id;
    if (g_heard.count(g_input)) Remember(L"Inputs", g_input);
    g_ready = std::move(ready);
    g_active = active ? active->id : L"";
    g_routed = true;
    if (g_ready.count(g_active)) Remember(L"Outputs", g_active);
}

// The keyboard shortcut: the next one among those that are on.
void NextOutput() {
    std::vector<const Output*> turn;
    size_t at = 0;
    for (const auto& o : g_outputs) {
        if (!IsOn(o) || !settings::InCycle(o)) continue;
        turn.push_back(&o);
        if (o.active) at = turn.size();  // the position of the one after it
    }
    const Output* next = turn.empty() ? nullptr : turn[at % turn.size()];
    const bool other = next && !next->active;
    const toast::Notice notice{ T(L"Salida de sonido", L"Sound output"), other ? next->name : T(L"No hay otra a la que cambiar", L"There is no other one to switch to"), next ? next->glyph : kSpeakerGlyph, L"output", L"", true };
    if (other) app::SelectOutput(std::wstring(next->id));
    Notify(notice);
}

bool Guessed(const std::wstring& key) { return !key.compare(0, 5, L"auto:"); }  // read without knowing the model

// `partial`: only the watched receivers, so the others are not missing.
void Merge(const std::vector<DeviceStatus>& devices, bool partial = false) {
    const ULONGLONG now = GetTickCount64();
    std::set<std::wstring> seen, liveNames;
    const bool unknown = app::AsksUnknown();
    for (DeviceStatus s : devices) {
        if (!unknown && Guessed(s.key)) continue;  // it was turned off during the reading
        if (Still(s)) s.asleep = true;
        g_charge.Adjust(s, now);
        if (s.retryAfterMs) { seen.insert(s.key); continue; }  // provisional reading: it will be repeated right away
        Entry& e = g_entries[s.key];
        // A busy receiver can miss an answer: when watched, it waits for the next one.
        const bool doubt = !s.connected && e.status.connected && !e.doubtful && g_watched.count({ s.vid, s.pid });
        e.doubtful = doubt;
        const bool plunge = s.connected && e.status.connected && s.percent >= 0 && e.lastPercent - s.percent > 15 && !e.suspect;
        e.suspect = plunge;
        if (plunge) { seen.insert(s.key); continue; }
        if (doubt) { seen.insert(s.key); continue; }
        e.status = s;
        e.lastSeen = now;
        e.misses = 0;
        if (s.percent >= 0 && !readings::Rough(s)) e.lastPercent = s.percent, e.lastText.clear();
        else if (!s.levelText.empty()) e.lastText = s.levelText, e.lastPercent = -1;
        else if (s.connected && s.percent < 0 && e.lastPercent < 0 && e.lastText.empty()) e.lastPercent = history::Last(s.key);  // just switched on
        if (s.connected && !s.asleep && s.percent >= 0) liveNames.insert(s.name);
        seen.insert(s.key);
        if (s.connected && !s.asleep && s.percent >= 0 && !readings::Rough(s)) history::Record(s.key, s.percent, s.OnExternalPower());
        WarnIfNeeded(e);
    }
    for (auto it = g_entries.begin(); !partial && it != g_entries.end();) {
        Entry& e = it->second;
        if (seen.count(it->first)) { ++it; continue; }
        // A single failure is usually a busy receiver. The ones that sleep need more leeway, unless the same device already
        // answers some other way (cable or Bluetooth).
        const bool grace = now - e.lastSeen < (ULONGLONG)e.status.graceSec * 1000 && !liveNames.count(e.status.name);
        if (++e.misses < 2 || grace) ++it;
        else it = g_entries.erase(it);
    }
    for (auto& [key, e] : g_entries) {
        const bool dim = e.status.asleep || e.misses >= 2;
        e.dimSince = !dim ? 0 : e.dimSince ? e.dimSince : now;
    }
    WatchMice();
    if (!partial) g_readAt = now;
    if (!partial || g_readAt) Show();
    Route();
    ShowOutputs();
    if (!partial) SetTimer(g_wnd, kTrimTimer, 3000, nullptr);
}

// ---- main window, hidden ------------------------------------------------------------------------------------

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreated && msg) {
        strip::Destroy();
        strip::Tick();
        return 0;
    }
    switch (msg) {
        case kResults: {
            auto* devices = (std::vector<DeviceStatus>*)lp;
            Merge(*devices);
            delete devices;
            return 0;
        }
        case kLinks: {
            std::unique_ptr<std::vector<DeviceStatus>> devices((std::vector<DeviceStatus>*)lp);
            Merge(*devices, true);
            return 0;
        }
        case kSoundChanged:  // Windows notifies several times for each change
            SetTimer(h, kSoundTimer, 250, nullptr);
            return 0;
        case kOutputs: {
            std::unique_ptr<Sound> sound((Sound*)lp);
            g_outputs = std::move(sound->outputs);
            g_inputs = std::move(sound->inputs);
            Route();
            ShowOutputs();
            return 0;
        }
        case kPrinters: {
            std::unique_ptr<std::vector<Printer>> found((std::vector<Printer>*)lp);
            if (settings::Get(L"Printers", true)) flyout::UpdatePrinters(*found, wp == 1);  // it may have been removed while they were answering
            return 0;
        }
        case kPressed: {
            std::unique_ptr<std::wstring> key((std::wstring*)lp);
            if (*key == L"update") flyout::OpenUpdates();
            else flyout::OpenDevice(*key);
            return 0;
        }
        case kNoise: {
            std::unique_ptr<Noise> said((Noise*)lp);
            NoiseArrived(*said);
            return 0;
        }
        case kUpdate:
            if (update::Arrived(lp))
                Notify({ T(L"Actualización disponible", L"Update available"), T(L"Versión ", L"Version ") + update::Now().version + T(L". Pulsa para verla.", L". Click to see it."), 0xE896, L"update", L"update" });
            return 0;
        case WM_HOTKEY:
            NextOutput();
            return 0;
        case kTestAlert:  // `--test-alert`: the real alert, with the battery of a connected device faked at the limit
            for (auto& [key, e] : g_entries) {
                if (!e.status.connected || e.lastPercent < 0) continue;
                Entry copy = e;
                copy.warned = copy.status.asleep = copy.status.charging = false;
                copy.status.full = false;
                copy.lowReads = copy.fullReads = 1;
                copy.rising = wp;
                copy.status.percent = wp ? settings::AlertsFor(key).fullAt : settings::AlertsFor(key).lowAt;
                WarnIfNeeded(copy);
                break;
            }
            return 0;
        case kNotice:
            if (LOWORD(lp) != NIN_BALLOONUSERCLICK) return 0;
            [[fallthrough]];
        case kOpen:
            strip::UseMain();
            flyout::Open(flyout::Page::Devices);
            return 0;
        case WM_INPUT: {
            activity::Heard who;
            if (activity::Input(lp, who))
                for (const auto& [key, e] : g_entries)  // it has just woken up: there is no need to wait for the next reading
                    if (e.dimSince > who.before && activity::Id{ e.status.vid, e.status.pid } == who.id) SetEvent(g_refresh);
            break;  // Windows frees it
        }
        case WM_TIMER:
            if (wp == kPlaceTimer) strip::Tick();
            if (wp == kMiceTimer) activity::Tick();
            if (wp == kNoticeTimer) {
                KillTimer(h, wp);
                NOTIFYICONDATAW n = NoticeIcon();
                Shell_NotifyIconW(NIM_DELETE, &n);
            }
            if (wp == kUpdateTimer) {
                SetTimer(h, kUpdateTimer, 3600000, nullptr);
                update::Tick();
            }
            if (wp == kSoundTimer) {
                KillTimer(h, wp);
                app::RefreshOutputs();
            }
            if (wp == kTrimTimer) {  // none of that memory is needed until the next poll
                KillTimer(h, wp);
                HeapCompact(GetProcessHeap(), 0);
                SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
            }
            return 0;
        case WM_DEVICECHANGE:
            if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) {
                DevicesChanged();
                InterlockedExchange(&g_settle, 2);
                app::Refresh();
            }
            return TRUE;
        case WM_POWERBROADCAST:
            if (wp == PBT_APMRESUMEAUTOMATIC) {
                DevicesChanged();
                InterlockedExchange(&g_settle, 3);
                app::Refresh();
            }
            return TRUE;
        case WM_SYSCOLORCHANGE:
        case WM_SETTINGCHANGE:
            if (msg == WM_SYSCOLORCHANGE || wp == SPI_SETHIGHCONTRAST || (lp && !wcscmp((const wchar_t*)lp, L"ImmersiveColorSet"))) {
                strip::Repaint();
                flyout::Repaint();
            }
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// Classic menus only follow the dark theme if asked through this unnamed uxtheme function.
void AllowDarkMenus() {
    if (HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
        if (auto setMode = (int(WINAPI*)(int))(void*)GetProcAddress(ux, MAKEINTRESOURCEA(135))) setMode(1 /* AllowDark */);
}

int Dump() {
    // With redirected output (DeviceControl.exe --dump > list.txt) it writes there; otherwise, to the console that called it.
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) {
        AttachConsole(ATTACH_PARENT_PROCESS);
        out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    auto write = [&](const wchar_t* line) {
        char utf8[1024];
        const int n = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8), nullptr, nullptr);
        DWORD written;
        if (n > 1) WriteFile(out, utf8, n - 1, &written, nullptr);
    };
    for (const auto& s : PollAllDevices()) {
        wchar_t line[512];
        swprintf(line, 512, L"%ls | %ls | %ls | %d%% %ls| connected=%d charging=%d asleep=%d unsupported=%d\r\n", s.key.c_str(), s.name.c_str(),
                 s.via.c_str(), s.percent, s.levelText.c_str(), s.connected, s.charging, s.asleep, s.unsupported);
        write(line);
    }
    for (const auto& p : printers::Read()) {
        std::wstring line = L"printer | " + p.queue + L" | " + p.name + L" | " + p.status + L" | " + p.link + L" | jobs=" + std::to_wstring(p.jobs);
        for (const auto& s : p.supplies) line += L" | " + s.name + L" " + std::to_wstring(s.percent) + L"%";
        write((line + L"\r\n").c_str());
    }
    ShutdownDevices();
    return 0;
}

}  // namespace

namespace settings {

bool Get(const wchar_t* name, bool fallback) {
    DWORD value = fallback, size = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER, kSettings, name, RRF_RT_REG_DWORD, nullptr, &value, &size);
    return value != 0;
}

void Set(const wchar_t* name, bool on) {
    const DWORD value = on;
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettings, name, REG_DWORD, &value, sizeof(value));
}

bool IsHidden(const std::wstring& key) {
    return RegGetValueW(HKEY_CURRENT_USER, kHidden, key.c_str(), RRF_RT_REG_DWORD, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

void SetHidden(const std::wstring& key, bool hidden) {
    const DWORD one = 1;
    if (hidden) RegSetKeyValueW(HKEY_CURRENT_USER, kHidden, key.c_str(), REG_DWORD, &one, sizeof(one));
    else RegDeleteKeyValueW(HKEY_CURRENT_USER, kHidden, key.c_str());
}

int Number(const wchar_t* name, int fallback) {
    DWORD value = fallback, size = sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER, kSettings, name, RRF_RT_REG_DWORD, nullptr, &value, &size);
    return (int)value;
}

void SetNumber(const wchar_t* name, int value) { RegSetKeyValueW(HKEY_CURRENT_USER, kSettings, name, REG_DWORD, &value, sizeof(value)); }

std::vector<std::wstring> List(const wchar_t* name) {
    std::vector<std::wstring> items;
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettings, name, RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &bytes)) return items;
    std::vector<wchar_t> text(bytes / sizeof(wchar_t) + 2);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettings, name, RRF_RT_REG_MULTI_SZ, nullptr, text.data(), &bytes)) return items;
    for (const wchar_t* p = text.data(); *p; p += wcslen(p) + 1) items.push_back(p);
    return items;
}

void SetList(const wchar_t* name, const std::vector<std::wstring>& items) {
    std::wstring text;
    for (auto& i : items) text += i + L'\0';
    text += L'\0';
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettings, name, REG_MULTI_SZ, text.data(), (DWORD)(text.size() * sizeof(wchar_t)));
}

bool HasOwnAlerts(const std::wstring& key) { return RegGetValueW(HKEY_CURRENT_USER, kAlerts, key.c_str(), RRF_RT_REG_DWORD, nullptr, nullptr, nullptr) == ERROR_SUCCESS; }

Alerts AlertsFor(const std::wstring& key) {
    Alerts a;
    DWORD own = 0, size = sizeof(own);  // the four values in one
    if (!key.empty() && !RegGetValueW(HKEY_CURRENT_USER, kAlerts, key.c_str(), RRF_RT_REG_DWORD, nullptr, &own, &size))
        a = { (own & 1) != 0, (int)(own >> 8 & 255), (own & 2) != 0, (int)(own >> 16 & 255) };
    else
        a = { Get(L"LowAlert", a.low), Number(L"LowLevel", a.lowAt), Get(L"FullAlert", a.full), Number(L"FullLevel", a.fullAt) };
    a.lowAt = std::clamp(a.lowAt, kLowMin, kLowMax);
    a.fullAt = std::clamp(a.fullAt, kFullMin, kFullMax);
    return a;
}

void SetAlerts(const std::wstring& key, const Alerts& a) {
    if (key.empty()) {
        Set(L"LowAlert", a.low), SetNumber(L"LowLevel", a.lowAt);
        Set(L"FullAlert", a.full), SetNumber(L"FullLevel", a.fullAt);
        return;
    }
    const DWORD own = a.low | a.full << 1 | a.lowAt << 8 | a.fullAt << 16;
    RegSetKeyValueW(HKEY_CURRENT_USER, kAlerts, key.c_str(), REG_DWORD, &own, sizeof(own));
}

void ForgetAlerts(const std::wstring& key) { RegDeleteKeyValueW(HKEY_CURRENT_USER, kAlerts, key.c_str()); }

bool InCycle(const Output& o) {
    const std::vector<std::wstring> out = List(L"CycleOut");
    return std::find(out.begin(), out.end(), o.id) == out.end();
}

void SetInCycle(const Output& o, bool on) {
    std::vector<std::wstring> out = List(L"CycleOut");
    out.erase(std::remove(out.begin(), out.end(), o.id), out.end());
    if (!on) out.push_back(o.id);
    SetList(L"CycleOut", out);
}

bool Autostart() { return install::Autostart(); }

void SetAutostart(bool on) {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    install::SetAutostart(on, path);
}

}  // namespace settings

namespace app {

void Refresh() { SetEvent(g_refresh); }

bool AsksUnknown() { return settings::Get(L"Unknown", false); }
std::wstring Report(const std::wstring& key) {
    const auto found = g_entries.find(key);
    if (found == g_entries.end()) return {};
    const DeviceStatus& s = found->second.status;
    const bool bluetooth = s.via.find(L"Bluetooth") != std::wstring::npos;
    static const wchar_t* const kinds[] = { L"mouse", L"keyboard", L"headset" };
    const wchar_t* kind = s.kind == DeviceKind::Mouse ? kinds[0] : s.kind == DeviceKind::Keyboard ? kinds[1] : s.kind == DeviceKind::Headset ? kinds[2] : L"other";
    wchar_t line[256];
    std::wstring out = L"Device Control " APP_VERSION L"\r\n";
    // The name of a Bluetooth device is often that of its owner, and the key of others, a serial number.
    out += L"Device: " + (bluetooth ? std::wstring(L"Bluetooth") : s.name) + L" (" + kind + L")\r\n";
    swprintf(line, 256, L"ID: %04X:%04X, ", s.vid, s.pid);
    out += line + (bluetooth ? std::wstring() : L"read by " + key.substr(0, key.find(L':')) + L", ") + s.via + L"\r\n";
    swprintf(line, 256, L"Battery: %d%% %ls, %d mV%ls\r\n", s.percent, s.levelText.c_str(), s.millivolts, s.percentFromVoltage ? L" (from voltage)" : L"");
    out += line;
    swprintf(line, 256, L"State: connected %d, asleep %d, charging %d, full %d, supported %d, misses %d\r\n", s.connected, s.asleep, s.charging, s.full, !s.unsupported, found->second.misses);
    out += line;
    const estimate::Result left = history::Left(key, found->second.lastPercent);
    swprintf(line, 256, L"Time: %.1f h left, %.1f h a day, %.0f points to go\r\n", left.hours, left.perDay, left.missing);
    out += line;
    if (const auto noise = g_noise.find(key); noise != g_noise.end()) {
        swprintf(line, 256, L"Noise control: modes %u, now %u\r\n", noise->second.modes, noise->second.mode);
        out += line;
    }
    return out + (s.vid ? DescribeReceiver(s.vid, s.pid) : L"");
}

void AskNoise(const std::wstring& key, unsigned want) {
    const auto found = g_entries.find(key);
    if (found == g_entries.end() || found->second.status.kind != DeviceKind::Headset) return;
    Noise& next = g_noiseNext[key];
    if (!want && next.want) return;  // reading it is part of changing it
    next = { key, found->second.status.name, want, {}, false };
    NextNoise();
}

void ClearHistory() {
    history::Clear();
    Show();
}

void AskUnknown(bool on) {
    settings::Set(L"Unknown", on);
    SetAutoDetectEnabled(on);
    DevicesChanged();
    for (auto it = g_entries.begin(); !on && it != g_entries.end();) it = Guessed(it->first) ? g_entries.erase(it) : std::next(it);
    Show();
    Refresh();
}

void SettingsChanged() {
    for (auto& [key, e] : g_entries)  // with a lower limit, it will have to alert on reaching it
        if (e.status.percent > settings::AlertsFor(key).lowAt) e.warned = false;
    Show();
    strip::Repaint();  // what goes with each icon is a setting too
    Route();  // automatic switching may have just been turned on
}
void RefreshPrinters() {
    if (settings::Get(L"Printers", true)) printers::Refresh(g_wnd, kPrinters);
}
void RefreshOutputs() { audio::Refresh(g_wnd, kOutputs); }
void SelectOutput(const std::wstring& id) {
    const auto output = std::find_if(g_outputs.begin(), g_outputs.end(), [&](const Output& o) { return o.id == id; });
    if (output == g_outputs.end()) return;
    Switch(id, InputFor(&*output, true));
    ShowOutputs();
}

int Shortcut() { return settings::Number(L"ShortcutKeys", (MOD_CONTROL | MOD_ALT | MOD_SHIFT) << 16 | 'O'); }

bool BindShortcut() {
    UnregisterHotKey(g_wnd, 1);
    const int keys = Shortcut();
    g_taken = settings::Get(L"Shortcut", true) && !RegisterHotKey(g_wnd, 1, keys >> 16 | MOD_NOREPEAT, keys & 0xFFFF);
    return !g_taken;
}

void ReleaseShortcut() { UnregisterHotKey(g_wnd, 1); }
bool ShortcutTaken() { return g_taken; }

void Reorder(const std::vector<std::wstring>& keys) {
    // The ones not connected now keep their place: after the one they already had before them.
    std::vector<std::wstring> all = keys;
    std::wstring previous;
    for (auto& old : settings::List(L"Order")) {
        if (std::find(all.begin(), all.end(), old) == all.end()) {
            auto at = std::find(all.begin(), all.end(), previous);
            all.insert(at == all.end() ? all.begin() : at + 1, old);
        }
        previous = old;
    }
    settings::SetList(L"Order", all);
    Show();
}

void Quit() { DestroyWindow(g_wnd); }

void ShowMenu(POINT at) {
    enum { kRefresh = 1, kSettingsPage, kExit };
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kRefresh, T(L"Actualizar", L"Refresh"));
    AppendMenuW(menu, MF_STRING, kSettingsPage, T(L"Configuración", L"Settings"));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kExit, T(L"Salir", L"Exit"));
    SetForegroundWindow(g_wnd);  // so that it closes when clicking outside
    const int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, at.x, at.y, 0, g_wnd, nullptr);
    DestroyMenu(menu);
    if (choice == kRefresh) Refresh();
    if (choice == kSettingsPage) flyout::Open(flyout::Page::Settings);
    if (choice == kExit) Quit();
}

}  // namespace app

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR args, int) {
    SetAutoDetectEnabled(app::AsksUnknown());
    if (!wcscmp(args, L"--dump")) ExitProcess(Dump());  // some drivers still have a thread listening
    if (!wcsncmp(args, L"--uninstall", 11)) return install::Uninstall(wcsstr(args, L"--quiet") != nullptr);

    CreateMutexW(nullptr, FALSE, APP_ID L".SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {  // it is already running: shows its panel
        if (HWND running = FindWindowW(kClass, nullptr)) {
            AllowSetForegroundWindow(ASFW_ANY);
            PostMessageW(running, wcsncmp(args, L"--test-alert", 12) ? kOpen : kTestAlert, wcsstr(args, L"full") != nullptr, 0);
        }
        return 0;
    }

    SetCurrentProcessExplicitAppUserModelID(install::kIdentity);
    AllowDarkMenus();
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW, kClass, APP_NAME, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);

    DEV_BROADCAST_DEVICEINTERFACE_W filter{};
    filter.dbcc_size = sizeof(filter);
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = GUID_DEVINTERFACE_HID;
    RegisterDeviceNotificationW(g_wnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);

    g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_refresh = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    history::Load();
    RememberDevices(history::Known());
    toast::Start(g_wnd, kPressed);
    app::BindShortcut();
    strip::Tick();
    flyout::Create(inst);
    audio::Watch(g_wnd, kSoundChanged);
    app::RefreshOutputs();
    app::RefreshPrinters();
    SetTimer(g_wnd, kPlaceTimer, 1000, nullptr);
    update::Start(g_wnd, kUpdate);
    if (update::Enabled()) SetTimer(g_wnd, kUpdateTimer, kFirstCheckMs, nullptr);  // without getting in the way of Windows startup
    if (const std::wstring done = update::Finished(); !done.empty()) Notify({ T(L"Actualizaciones", L"Updates"), done, 0xE896, L"update", L"update" });
    HANDLE worker = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    strip::Destroy();
    toast::Stop();
    NOTIFYICONDATAW n = NoticeIcon();
    Shell_NotifyIconW(NIM_DELETE, &n);
    SetEvent(g_stop);
    if (WaitForSingleObject(worker, 5000) == WAIT_OBJECT_0) ShutdownDevices();
    ExitProcess(0);
}
