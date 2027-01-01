// Panel with the look and motion of the Windows 11 quick settings ones.
//
// It is a single layered window composed whole in every frame: shadow, acrylic background, content and border.
// The DWM acrylic is of no use here: it paints outside the clip (over the taskbar) and forces replacing an image
// with the real window when the animation ends, and that switch is noticeable.
#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <utility>

#include "acrylic.h"
#include "app.h"
#include "canvas.h"
#include "history.h"
#include "language.h"
#include "narration.h"
#include "update.h"

namespace {

// Measurements of the Bluetooth page of quick settings.
constexpr int kWidth = 360, kMargin = 12, kHalo = 24, kPad = 17, kText = 53, kHeader = 48, kDevice = 60, kRow = 48, kSection = 40,
              kOutput = 44, kSlide = 64, kSupply = 48, kLine = 36, kKey = 16, kPeriod = 36, kChart = 128, kFooter = 49, kRadius = 8;
// How tall the panel can get, if the screen allows it: beyond that, its list scrolls, unless it is only for a little. The bar is the WinUI one: 12 px lane,
// 6 px thumb that is left in 2 at rest, 30 px high at least.
constexpr int kTallest = 480, kSpare = 24, kLane = 12, kThumb = 6, kThin = 2, kThumbMin = 30, kArrow = 16;
constexpr UINT_PTR kBarTimer = 1, kCopiedTimer = 2;
constexpr double kCore = 10.32, kCoreHover = 14, kCorePressed = 8.52;  // the centre of the thumb of a slider
constexpr UINT kTell = WM_APP + 1, kAct = WM_APP + 2;

struct Hit {
    RECT rect;
    std::function<void()> action;
    std::wstring drag;  // device key, if the row can be dragged
    wchar_t spin = 0;   // icon that spins when pressed
    std::wstring id;    // to recognise it from one drawing to the next
    RECT ring{};        // where the focus frame goes
    std::function<void(int)> slide, step;  // slider: go to that x, or move one mark
    bool scrolls = false;                  // it is in the part that scrolls; `rect` is only what can be seen of it
    RECT place{};                          // and this, all of it
    std::function<void(int)> set;          // slider: put it at that value
};

struct Ease {
    double from = 0, to = 0, value = 0, ms = 0;
    LONGLONG start = 0;
    bool leaving = false, soft = false;  // `soft`: starts slowly, for what is already in view
};

HWND g_wnd;
enum class Wipe { No, Asked, Done } g_wipe;  // of the battery history: the first click only asks
bool g_copied;  // the information of the device, a moment ago
flyout::Page g_page = flyout::Page::Devices;
std::vector<Item> g_items;
std::vector<Output> g_outputs;
std::vector<narration::Element> g_told;  // the page, in words, for screen readers
std::vector<std::wstring> g_asks;     // what they have asked to press
std::wstring g_title;
std::wstring g_input;  // the microphone in use
std::vector<Printer> g_printers;
std::wstring g_printer;  // the one being viewed
std::wstring g_device;   // the key of the device being viewed
std::map<std::wstring, noise::State> g_noise;  // of the headsets that have noise control
ULONGLONG g_readAt, g_closedAt;
std::vector<Hit> g_hits;
int g_hover = -1, g_pressed = -1;
bool g_tracking, g_open, g_animating;
flyout::Page g_beforeAbout = flyout::Page::Settings;  // it can be reached from any page with the version in the footer

// Reordering by dragging: the lifted row follows the mouse and the others move aside. The mouse only notes where it is;
// drawing happens once per frame. The order is saved on release.
std::wstring g_dragKey, g_lifted;  // `g_lifted` stays above the others until it reaches its place
bool g_dragging, g_moved, g_dirty;  // `g_dirty`: the next frame has to draw the whole content
int g_grab, g_pressY, g_mouseY, g_dragY;
std::map<std::wstring, Ease> g_rows;  // how far each row is from its place

RECT g_column;        // the strip of screen the panel lives in, down to the edge of the taskbar
int g_bottom;         // bottom edge of the panel at rest
Ease g_offset, g_height;
std::unique_ptr<Canvas> g_content, g_shadow, g_frame;
bool g_shadowDark, g_shadowContrast;  // the theme `g_shadow` was drawn for
RECT g_damage;             // what the next frame has to draw when it is not everything
bool g_whole;              // the content was drawn whole and has not been shown yet
int g_shownTop, g_shownHeight = -1;  // where the frame in view was composed
Acrylic g_acrylic;
std::function<void(int)> g_slide;     // the slider being dragged
int g_slideX;                         // and where the mouse has it
std::map<std::wstring, Ease> g_cores;  // the centre of each thumb, while it is not at rest
Ease g_bubble;                         // the value above the thumb being moved: 1 when it is up
std::wstring g_bubbleOf;               // the slider it belongs to

// The part of the page that scrolls when not everything fits: its list or, if that is not enough, all but title and footer.
struct Zone {
    int top = 0, view = 0, whole = 0;  // `whole`: what it would take; 0 if everything fits
    bool list = false;
    int most() const { return whole - view; }
};
Zone g_zone;
Ease g_scroll, g_bar;                    // `g_bar`: from thin line, 0, to scroll bar, 1
bool g_overBar;
POINT g_mouse{ -1, -1 };
std::function<void(int)> g_pull;         // the thumb being dragged, given the y
std::map<flyout::Page, double> g_scrolls;  // where each page was when entering another

// Keyboard focus, only visible when the keyboard is used.
bool g_keys;
std::wstring g_focus;                     // the `id` of the control that has it
int g_focusAt = -1;                       // and its position, in case it disappears
std::map<flyout::Page, std::wstring> g_left;  // where it was in each page when entering another

std::map<wchar_t, LONGLONG> g_spins;  // the icons that are spinning, and since when
bool g_reopen;
flyout::Page g_next;  // the page to reopen with

bool g_recording;       // the shortcut keys are being chosen
std::wstring g_advice;  // and what is wrong with the ones pressed

int g_dpi = 96;  // of the display the panel is on
int Dpi() { return g_dpi; }
int Px(int v) { return MulDiv(v, Dpi(), 96); }

LONGLONG Now() {
    LARGE_INTEGER frequency, now;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&now);
    return now.QuadPart * 1000000 / frequency.QuadPart;
}

// ---- content ------------------------------------------------------------------------------------------------

// Only what has a level can appear on the taskbar.
bool HasLevel(const Item& i) { return !i.value.empty(); }

const Printer* Shown() {
    const auto at = std::find_if(g_printers.begin(), g_printers.end(), [](const Printer& p) { return p.queue == g_printer; });
    return at == g_printers.end() ? nullptr : &*at;
}

const Item* ShownDevice() {
    const auto at = std::find_if(g_items.begin(), g_items.end(), [](const Item& i) { return i.key == g_device; });
    return at == g_items.end() ? nullptr : &*at;
}

const noise::State* ShownNoise() {
    const auto at = g_noise.find(g_device);
    return at == g_noise.end() ? nullptr : &at->second;
}

std::vector<std::wstring> Keys(int keys) {
    std::vector<std::wstring> out;
    if (keys >> 16 & MOD_CONTROL) out.push_back(L"Ctrl");
    if (keys >> 16 & MOD_ALT) out.push_back(L"Alt");
    if (keys >> 16 & MOD_SHIFT) out.push_back(T(L"Mayús", L"Shift"));
    const UINT scan = MapVirtualKeyW(keys & 0xFFFF, MAPVK_VK_TO_VSC_EX);
    wchar_t name[64] = L"?";
    GetKeyNameTextW((LONG)((scan & 0xFF) << 16 | (scan >> 8 ? 1 << 24 : 0)), name, 64);
    out.push_back(name);
    return out;
}

std::wstring KeysText(int keys) {
    std::wstring text;
    for (const auto& key : Keys(keys)) text += (text.empty() ? L"" : L" + ") + key;
    return text;
}

std::wstring AlertsText(const settings::Alerts& a) {
    const std::wstring low = std::to_wstring(a.lowAt) + T(L" %", L"%"), full = std::to_wstring(a.fullAt) + T(L" %", L"%");
    return a.low && a.full ? T(L"Al bajar al ", L"When down to ") + low + T(L" y al cargar al ", L" and charged to ") + full : a.low ? T(L"Al bajar al ", L"When down to ") + low : a.full ? T(L"Al cargar al ", L"When charged to ") + full : T(L"Desactivados", L"Off");
}

struct Period {
    const wchar_t *name, *since;
    int hours, bars;
};
const Period kPeriods[] = { { T(L"24 horas", L"24 hours"), T(L"Hace 24 horas", L"24 hours ago"), 24, 24 }, { T(L"7 días", L"7 days"), T(L"Hace 7 días", L"7 days ago"), 168, 28 }, { T(L"30 días", L"30 days"), T(L"Hace 30 días", L"30 days ago"), 720, 30 } };

bool SoundRow() { return !g_outputs.empty() && settings::Get(L"Sound", true); }

std::wstring Jobs(int n) { return n == 1 ? T(L"1 documento", L"1 document") : std::to_wstring(n) + T(L" documentos", L" documents"); }

// The page, if everything fitted.
int FullPx() {
    if (g_page == flyout::Page::Devices)
        return Px(kHeader + std::max(1, (int)g_items.size()) * kDevice + (g_printers.empty() && !SoundRow() ? 0 : 8) +
                  (!g_printers.empty() + SoundRow()) * kDevice + 8 + kFooter);
    if (g_page == flyout::Page::Sound) return Px(kHeader + std::max(1, (int)g_outputs.size()) * kOutput + 8 + kDevice + 8 + kFooter);
    if (g_page == flyout::Page::SoundOptions) return Px(kHeader + 3 * kDevice + 8 + kFooter);
    const int modes = ShownNoise() ? kSection + kPeriod + 8 : 0;
    if (g_page == flyout::Page::Device && ShownDevice() && !HasLevel(*ShownDevice())) return Px(kHeader + 2 * kLine + modes + 8 + kFooter);
    if (g_page == flyout::Page::Device) return Px(kHeader + 2 * kLine + modes + 8 + kPeriod + kChart + 8 + kDevice + 8 + kFooter);
    if (g_page == flyout::Page::DeviceAlerts) return Px(kHeader + kRow + 8 + 2 * (kRow + kSlide) + 8 + kFooter);
    if (g_page == flyout::Page::Shortcut) return Px(kHeader + kRow + kDevice + (g_outputs.empty() ? 0 : 8 + kSection + (int)g_outputs.size() * kRow) + 8 + kFooter);
    if (g_page == flyout::Page::Printers) return Px(kHeader + (int)g_printers.size() * kDevice + 8 + kFooter);
    if (g_page == flyout::Page::Printer) {
        const Printer* p = Shown();
        return Px(kHeader + (p ? (int)p->supplies.size() * kSupply + (p->supplies.empty() ? 0 : 8) + kLine * (p->link.empty() ? 2 : 3) : 0) + 8 + kFooter);
    }
    if (g_page == flyout::Page::Settings) return Px(kHeader + kRow + 4 * kDevice + 8 + kFooter);
    if (g_page == flyout::Page::About) return Px(kHeader + kLine + 8 + 2 * kDevice + 8 + kDevice + 8 + kFooter);
    if (g_page == flyout::Page::Advanced) return Px(kHeader + 2 * kDevice + 8 + kFooter);
    if (g_page == flyout::Page::Panel) return Px(kHeader + 2 * kRow + 8 + kFooter);
    if (g_page == flyout::Page::Alerts) return Px(kHeader + 2 * (kRow + kSlide) + 8 + kFooter);
    const int n = (int)std::count_if(g_items.begin(), g_items.end(), HasLevel);
    return Px(kHeader + (2 + strip::Several()) * kRow + (n ? 8 + kSection + n * kRow : 0) + 8 + kFooter);
}

int HeightPx() {
    const int room = g_column.bottom - g_column.top - 2 * Px(kMargin);
    const int full = FullPx(), most = full <= Px(kTallest + kSpare) ? full : Px(kTallest);
    return room > 0 ? std::min(room, most) : most;
}

// The list each page has, which is what can grow.
int ListPx() {
    switch (g_page) {
        case flyout::Page::Devices: return (int)g_items.size() * Px(kDevice);
        case flyout::Page::Sound: return (int)g_outputs.size() * Px(kOutput);
        case flyout::Page::Shortcut: return (int)g_outputs.size() * Px(kRow);
        case flyout::Page::Printers: return (int)g_printers.size() * Px(kDevice);
        case flyout::Page::Printer: return Shown() ? (int)Shown()->supplies.size() * Px(kSupply) : 0;
        case flyout::Page::Taskbar: return (int)std::count_if(g_items.begin(), g_items.end(), HasLevel) * Px(kRow);
        default: return 0;
    }
}

Zone Scrolled() {
    const int over = FullPx() - HeightPx(), list = ListPx(), body = FullPx() - Px(kHeader) - Px(kFooter);
    if (over <= 0) return {};
    if (list - over >= 2 * Px(kDevice)) return { Px(kHeader), list - over, list, true };
    return { Px(kHeader), body - over, body, false };
}

int Offset() { return g_zone.whole ? (int)std::lround(g_scroll.value) : 0; }

// The thumb of the scroll bar: where it starts and how long it is.
std::pair<int, int> Thumb() {
    const int track = g_zone.view - 2 * Px(kArrow), size = std::min(track, std::max(Px(kThumbMin), MulDiv(track, g_zone.view, g_zone.whole)));
    return { g_zone.top + Px(kArrow) + (int)std::lround((track - size) * g_scroll.value / std::max(1, g_zone.most())), size };
}

flyout::Page Parent(flyout::Page page) {
    if (page == flyout::Page::Printer) return flyout::Page::Printers;
    if (page == flyout::Page::DeviceAlerts) return flyout::Page::Device;
    if (page == flyout::Page::Shortcut) return flyout::Page::SoundOptions;
    if (page == flyout::Page::About) return g_beforeAbout;
    if (page == flyout::Page::SoundOptions) return flyout::Page::Sound;
    return page == flyout::Page::Panel || page == flyout::Page::Taskbar || page == flyout::Page::Alerts || page == flyout::Page::Advanced ? flyout::Page::Settings : flyout::Page::Devices;
}

void CopyReport() {
    const std::wstring text = app::Report(g_device);
    if (text.empty() || !OpenClipboard(g_wnd)) return;
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(memory), text.c_str(), bytes);
        GlobalUnlock(memory);
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, memory)) g_copied = true;
        else GlobalFree(memory);
    }
    CloseClipboard();
    if (g_copied) SetTimer(g_wnd, kCopiedTimer, 2000, nullptr);
    flyout::Repaint();
}

std::wstring ReadAge() {
    if (!g_readAt) return T(L"Buscando dispositivos…", L"Looking for devices…");
    const ULONGLONG minutes = (GetTickCount64() - g_readAt) / 60000;
    return minutes == 0 ? T(L"Actualizado ahora", L"Updated just now") : T(L"Actualizado hace ", L"Updated ") + std::to_wstring(minutes) + T(L" min", L" min ago");
}

void StopRecording() {
    g_recording = false;
    g_advice.clear();
    app::BindShortcut();
    flyout::Repaint();
}

// The keys pressed while the shortcut is being chosen.
void Record(WPARAM key) {
    const int with = (GetKeyState(VK_CONTROL) < 0 ? MOD_CONTROL : 0) | (GetKeyState(VK_MENU) < 0 ? MOD_ALT : 0) | (GetKeyState(VK_SHIFT) < 0 ? MOD_SHIFT : 0);
    for (int modifier : { VK_CONTROL, VK_MENU, VK_SHIFT, VK_LWIN, VK_RWIN, VK_CAPITAL })
        if ((int)key == modifier) return;
    if (key == VK_ESCAPE) return StopRecording();
    if (!(with & (MOD_CONTROL | MOD_ALT))) {
        g_advice = T(L"Tiene que llevar Ctrl o Alt", L"It must include Ctrl or Alt");
    } else {
        const int before = app::Shortcut();
        settings::SetNumber(L"ShortcutKeys", with << 16 | (int)key);
        if (app::BindShortcut()) return StopRecording();
        settings::SetNumber(L"ShortcutKeys", before);
        g_advice = KeysText(with << 16 | (int)key) + T(L" ya lo usa otra aplicación", L" is used by another app");
    }
    flyout::Repaint();
}

// Measured on the gear of the Windows panel: it starts on press, eases in and out, and turns 240 degrees. The refresh
// arrow, which is not symmetrical, makes the full turn.
constexpr wchar_t kGear = 0xE713, kReload = 0xE72C;
constexpr double kSpinMs = 660;

// cubic-bezier(x1, 0, x2, 1)
double Curve(double x1, double x2, double t) {
    double low = 0, high = 1;
    for (int i = 0; i < 24; i++) {
        const double s = (low + high) / 2;
        (3 * (1 - s) * (1 - s) * s * x1 + 3 * (1 - s) * s * s * x2 + s * s * s < t ? low : high) = s;
    }
    return 3 * low * low - 2 * low * low * low;
}

double Angle(wchar_t glyph) {
    const auto spin = g_spins.find(glyph);
    if (spin == g_spins.end()) return 0;
    return (glyph == kGear ? 240 : 360) * Curve(0.7, 0.3, std::min(1.0, (Now() - spin->second) / 1000.0 / kSpinMs));
}

void Spin(wchar_t glyph) {
    BOOL enabled = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
    if (enabled) g_spins.try_emplace(glyph, Now());  // if it is already spinning, let it finish the turn
}

// The focus frame, and also which control has it now: if its own has disappeared, the one in its position.
void Ring(Canvas& c, const Theme& t) {
    if (g_focusAt < 0 || g_hits.empty()) return;
    int at = 0;
    while (at < (int)g_hits.size() && g_hits[at].id != g_focus) at++;
    if (at == (int)g_hits.size()) at = std::min(g_focusAt, at - 1);
    g_focusAt = at, g_focus = g_hits[at].id;
    if (!g_keys) return;
    const RECT before = c.Narrow(g_hits[at].scrolls ? RECT{ 0, g_zone.top, c.width(), g_zone.top + g_zone.view } : RECT{ 0, 0, c.width(), c.height() });
    c.Stroke(g_hits[at].ring, 4, { 0, 0, 0, 0 }, t.text, (float)Px(2));
    c.Clip(before);
}

void Render(Canvas& c) {
    const Theme plain = AppTheme();
    Theme t = plain;  // with a contrast theme, the control under the mouse changes its colours
    auto px = [&](int v) { return c.Px((float)v); };
    const int w = c.width(), pad = px(kPad);
    g_hits.clear();
    g_told.clear();
    c.Clear({ 0, 0, 0, 0 });
    c.RoundRect({ 0, 0, w, c.height() - px(kFooter) }, 0, t.body);

    int y = px(kHeader);
    g_zone = Scrolled();
    RECT unscrolled{};
    bool within = false;
    // Between these two, everything is drawn shifted and only its part is touched. Each page marks its list; the rest, all.
    auto scroll = [&](bool list) {
        if (!g_zone.whole || g_zone.list != list) return;
        g_zone.top = y;
        g_scroll.value = std::clamp(g_scroll.value, 0.0, (double)g_zone.most());
        unscrolled = c.Narrow({ 0, y, w, y + g_zone.view });
        within = true;
        y -= Offset();
    };
    auto settle = [&](bool list) {
        t = plain;
        if (!within || g_zone.list != list) return;
        c.Clip(unscrolled);
        within = false;
        y = g_zone.top + g_zone.view;
    };

    // The same, in words. Controls are told right after `state`, which gives them their place.
    using narration::Role;
    auto say = [&](RECT r, const std::wstring& name, const std::wstring& help = {}) -> narration::Element& {
        t = plain;
        if (within) {
            const RECT zone{ 0, g_zone.top, w, g_zone.top + g_zone.view };
            const RECT whole = r;
            IntersectRect(&r, &whole, &zone);
        }
        g_told.push_back({ L"text " + std::to_wstring(g_told.size()), name, help, Role::Text, r });
        return g_told.back();
    };
    auto tell = [&](Role role, const std::wstring& name, const std::wstring& help = {}, bool on = false) -> narration::Element& {
        g_told.push_back({ {}, name, help, role, g_hits.back().rect, on });
        g_told.back().hit = (int)g_hits.size() - 1;
        return g_told.back();
    };
    auto joined = [](std::initializer_list<std::wstring> parts) {
        std::wstring all;
        for (const auto& part : parts)
            if (!part.empty()) all += (all.empty() ? L"" : L", ") + part;
        return all;
    };

    auto finish = [&] {
        Ring(c, t);
        for (auto& e : g_told) {
            if (e.hit >= 0) e.id = g_hits[e.hit].id;  // some get theirs after being drawn
            if (!IsRectEmpty(&e.rect)) OffsetRect(&e.rect, px(kHalo), px(kHalo));
        }
        if (narration::Asked()) PostMessageW(g_wnd, kTell, 0, 0);
    };

    // What the mouse is over, or chosen. A contrast theme fills it with its highlight colour, and what goes on top changes
    // too, until the next control; the buttons, the other way round.
    auto glow = [&](const RECT& r, bool pressed) {
        c.RoundRect(r, 4, t.contrast ? plain.accent : pressed ? t.subtlePressed : t.subtleHover);
        if (t.contrast) t.text = t.secondary = t.disabled = t.key = plain.onAccent;
    };
    auto glowButton = [&](const RECT& r, bool pressed) {
        if (!t.contrast) return glow(r, pressed);
        c.Stroke(r, 4, plain.onAccent, plain.accent);
        t.text = t.secondary = plain.accent;
    };

    // State of the control being drawn; it is registered as it is painted.
    auto state = [&](const RECT& r, std::function<void()> action, const std::wstring& id) {
        t = plain;
        const int index = (int)g_hits.size();
        RECT seen = r;
        if (within) {
            const RECT zone{ 0, g_zone.top, w, g_zone.top + g_zone.view };
            IntersectRect(&seen, &r, &zone);
        }
        g_hits.push_back({ seen, std::move(action), {}, 0, id, r, {}, {}, within, r, {} });
        return index == g_pressed && index == g_hover ? 2 : index == g_hover ? 1 : 0;
    };
    auto button = [&](const RECT& r, wchar_t glyph, const wchar_t* name, std::function<void()> action, Font font = Font::Icon) {
        const int s = state(r, std::move(action), std::wstring(1, glyph));
        tell(Role::Button, name);
        if (s) glowButton(r, s == 2);
        c.Icon(glyph, r, s == 2 ? t.secondary : t.text, font);
    };
    auto spinner = [&](const RECT& r, wchar_t glyph, const wchar_t* name, std::function<void()> action) {
        const int s = state(r, std::move(action), std::wstring(1, glyph));
        g_hits.back().spin = glyph;
        tell(Role::Button, name);
        if (s) glowButton(r, s == 2);
        c.Spin(glyph, r, s == 2 ? t.secondary : t.text, Angle(glyph));
    };
    auto toggle = [&](int y, wchar_t glyph, const std::wstring& label, bool on, std::function<void()> action, const wchar_t* detail = nullptr,
                      const wchar_t* blocked = nullptr) {
        const RECT row{ 0, y, w, y + px(detail ? kDevice : kRow) };
        const RECT inner{ px(5), y + px(2), w - px(5), row.bottom - px(2) };
        const int s = blocked ? 0 : state(row, std::move(action), label);
        if (!blocked) g_hits.back().ring = inner;
        if (blocked && *blocked) detail = blocked;
        if (blocked) {
            auto& e = say(row, label, detail ? detail : L"");
            e.role = Role::Toggle, e.on = on;
        } else {
            tell(Role::Toggle, label, detail ? detail : L"", on);
        }
        if (s) glow(inner, s == 2);
        const Color main = blocked ? t.disabled : t.text;
        const int middle = (row.top + row.bottom) / 2;
        const RECT sw{ w - pad - px(40), middle - px(10), w - pad, middle + px(10) };
        if (glyph) c.Icon(glyph, { pad, y, pad + px(16), row.bottom }, t.text);
        const int left = glyph ? px(kText) : pad;
        if (detail) {
            c.Text(label, Font::Body, { left, middle - px(19), sw.left - px(12), middle + px(1) }, main);
            c.Text(detail, Font::Caption, { left, middle + px(1), sw.left - px(12), middle + px(17) }, blocked ? t.disabled : t.secondary);
        } else {
            c.Text(label, Font::Body, { left, y, sw.left - px(12), row.bottom }, main);
        }
        const int knob = px(s ? 14 : 12), inset = (sw.bottom - sw.top - knob) / 2;
        Color fill = on ? t.accent : s ? t.altHover : t.alt, edge = on ? Color{ 0, 0, 0, 0 } : t.track, dot = on ? t.onAccent : t.secondary;
        if (blocked) fill = on ? t.off : Color{ 0, 0, 0, 0 }, edge = on ? edge : t.off, dot = on ? t.onAccent : t.disabled;
        else if (on && s && !t.contrast) fill.a = s == 2 ? 204 : 230;
        if (t.contrast && blocked) fill = plain.window, edge = dot = plain.disabled;
        else if (t.contrast && s) fill = on ? plain.window : plain.onAccent, edge = dot = on ? plain.text : plain.accent;
        c.Stroke(sw, 10, fill, edge);
        const int kx = on ? sw.right - inset - knob : sw.left + inset;
        c.RoundRect({ kx, sw.top + inset, kx + knob, sw.top + inset + knob }, 10, dot);
        return row.bottom;
    };
    // One option out of a few, side by side from `x`; with a negative `x`, against the right.
    auto choice = [&](int x, int y, const std::vector<std::wstring>& names, int chosen, std::function<void(int)> choose) {
        int texts = 0;
        for (const auto& name : names) texts += Canvas::Measure(name, Font::Caption, Dpi());
        const int count = std::max(1, (int)names.size()), room = std::clamp((w - 2 * pad - texts - (count - 1) * px(4)) / count, px(8), px(22));  // four of them do not fit with the usual one
        auto width = [&](const std::wstring& name) { return Canvas::Measure(name, Font::Caption, Dpi()) + room; };
        if (x < 0) {
            x = w - pad + px(4);
            for (const auto& name : names) x -= width(name) + px(4);
        }
        for (int n = 0; n < (int)names.size(); n++) {
            const RECT r{ x, y, x + width(names[n]), y + px(28) };
            const int s = state(r, [choose, n] { choose(n); }, names[n]);
            tell(Role::Option, names[n], {}, n == chosen);
            if (s || n == chosen) glow(r, s == 2);
            c.Text(names[n], Font::Caption, r, n == chosen ? t.text : t.secondary, DT_CENTER);
            x = r.right + px(4);
        }
    };
    auto divider = [&](int y) {
        t = plain;
        c.RoundRect({ 0, y + px(4), w, y + px(4) + 1 }, 0, t.divider);
        return y + px(8);
    };
    // A fact: what it is on the left and how much on the right.
    auto line = [&](int y, const wchar_t* label, const std::wstring& value) {
        say({ 0, y, w, y + px(kLine) }, joined({ label, value }));
        c.Text(label, Font::Body, { pad, y, pad + px(110), y + px(kLine) }, t.text);
        c.Text(value, Font::Body, { pad + px(110), y, w - pad, y + px(kLine) }, t.secondary, DT_RIGHT);
        return y + px(kLine);
    };
    // The Windows slider: 4 px track and 20 px thumb with a coloured centre, which grows on hover and shrinks when pressed.
    // While it is dragged, the thumb goes with the mouse and not from mark to mark.
    auto slider = [&](int y, const wchar_t* label, int value, int low, int high, bool enabled, const wchar_t* id, std::function<void(int)> change) {
        const int knob = px(20), from = pad + knob / 2, to = w - pad - knob / 2, line = y + px(44), step = settings::kAlertStep;
        int s = 0;
        if (enabled) {
            // Shared, as a drag keeps what it was pressed with: comparing with the value of then would skip it on the way back.
            const auto last = std::make_shared<int>(value);
            auto set = [=](int next) {
                next = std::clamp(next, low, high);
                if (next != std::exchange(*last, next)) change(next);
            };
            const RECT area{ pad - px(7), line - px(16), w - pad + px(7), line + px(16) };
            s = state(area, {}, id);
            g_hits.back().slide = [=](int x) { set(low + step * (int)std::lround((double)(std::clamp(x, from, to) - from) * ((high - low) / step) / (to - from))); };
            g_hits.back().step = [=](int marks) { set(*last + marks * step); };
            g_hits.back().set = set;
        }
        auto& told = enabled ? tell(Role::Slider, label) : say({ 0, y, w, y + px(kSlide) }, label);
        told.role = Role::Slider, told.value = value, told.low = low, told.high = high, told.step = step;
        c.Text(label, Font::Body, { pad, y + px(8), w - px(80), y + px(28) }, enabled ? t.text : t.disabled);
        c.Text(std::to_wstring(value) + T(L" %", L"%"), Font::Body, { w - px(80), y + px(8), w - pad, y + px(28) }, enabled ? t.text : t.disabled, DT_RIGHT);
        const bool held = s == 2 || (g_slide && g_pressed >= 0 && enabled && g_pressed == (int)g_hits.size() - 1);
        const int at = held && g_slide ? std::clamp(g_slideX, from, to) : from + MulDiv(to - from, value - low, high - low);
        const auto core = g_cores.find(id);
        Color fill = enabled ? t.accent : t.off;
        if (enabled && !t.contrast) fill.a = held ? 204 : s ? 230 : 255;
        const int half = px(t.contrast ? 1 : 2);
        c.RoundRect({ at, line - half, w - pad, line + half }, 2, enabled ? t.track : t.trackOff);
        c.RoundRect({ pad, line - half, at, line + half }, 2, fill);
        const RECT thumb{ at - knob / 2, line - knob / 2, at + knob / 2, line + knob / 2 };
        if (t.dark || t.contrast) {
            c.RoundRect(thumb, 10, !t.contrast ? t.knob : enabled && !s && !held ? t.track : fill);  // a plain disc in the contrast themes
        } else {  // in light mode the edge goes around the white, darker below
            c.Disc((float)at, (float)line, knob / 2.0f - 1, t.knob);
            c.Edge(thumb, 10, t.key, t.divider, true);
        }
        if (!t.contrast) c.Disc((float)at, (float)line, (float)((core == g_cores.end() || !enabled ? kCore : core->second.value) * Dpi() / 96 / 2), fill);
        if (g_bubbleOf == id && g_bubble.value > 0) {  // the value above the thumb, measured on the volume slider of Windows
            auto faded = [&](Color color) { color.a = (BYTE)std::lround(color.a * g_bubble.value); return color; };
            const std::wstring number = std::to_wstring(value);
            const int wide = Canvas::Measure(number, Font::Value, Dpi()) + px(18), foot = line - knob / 2 - px(11);
            const int x = std::clamp(at - (wide + 1) / 2, px(5), w - px(5) - wide);
            const RECT box{ x, foot - px(30), x + wide, foot }, inner{ box.left + 1, box.top + 1, box.right - 1, box.bottom - 1 };
            if (!t.contrast) c.Shadow({ box.left, box.top + px(4), box.right, box.bottom + px(4) }, 5, 3.6f, faded({ 0, 0, 0, (BYTE)(t.dark ? 54 : 28) }));
            c.Stroke(box, 5, { 0, 0, 0, 0 }, faded(t.tipLine));
            c.RoundRect(inner, 4, faded(t.tip));
            c.Text(number, Font::Value, { box.left, box.top, box.right, box.bottom - px(1) }, faded(plain.text), DT_CENTER);
        }
        return y + px(kSlide);
    };
    // Row that leads to another page; `value`, what is seen on the right without entering.
    auto link = [&](int y, wchar_t glyph, const std::wstring& label, const std::wstring& detail, flyout::Page page, const std::wstring& value = {}) {
        const int edge = w - px(45) - (value.empty() ? 0 : px(74));
        const RECT row{ px(5), y + px(2), w - px(5), y + px(kDevice - 2) };
        const int s = state(row, [page] { flyout::Open(page); }, label);
        tell(Role::Button, joined({ label, detail, value }));
        if (s) glow(row, s == 2);
        c.Icon(glyph, { pad, y + px(12), pad + px(16), y + px(32) }, t.text);
        c.Text(label, Font::Body, { px(kText), y + px(11), edge, y + px(31) }, t.text);
        c.Text(detail, Font::Caption, { px(kText), y + px(31), edge, y + px(47) }, t.secondary);
        c.Text(value, Font::Caption, { edge, y, w - px(45), y + px(kDevice) }, t.secondary, DT_RIGHT);
        c.Icon(0xE76C, { w - pad - px(16), y, w - pad, y + px(kDevice) }, t.secondary, Font::IconSmall);
        return y + px(kDevice);
    };
    // Does something here, or on the web, instead of leading to another page.
    auto action = [&](int y, wchar_t glyph, const std::wstring& label, const std::wstring& detail, std::function<void()> does, bool web = false) {
        const RECT row{ px(5), y + px(2), w - px(5), y + px(kDevice - 2) };
        const int s = state(row, std::move(does), label), edge = web ? w - px(45) : w - pad;
        tell(Role::Button, joined({ label, detail }));
        if (s) glow(row, s == 2);
        c.Icon(glyph, { pad, y + px(12), pad + px(16), y + px(32) }, t.text);
        c.Text(label, Font::Body, { px(kText), y + px(11), edge, y + px(31) }, t.text);
        c.Text(detail, Font::Caption, { px(kText), y + px(31), edge, y + px(47) }, t.secondary);
        if (web) c.Icon(0xE8A7, { w - pad - px(16), y, w - pad, y + px(kDevice) }, t.secondary, Font::IconSmall);
        return y + px(kDevice);
    };
    auto heading = [&](const wchar_t* title) {
        button({ px(5), px(5), px(45), px(45) }, 0xE72B, T(L"Atrás", L"Back"), [] { flyout::Open(Parent(g_page)); }, Font::IconSmall);
        g_title = title;
        say({ px(49), 0, w - pad, px(kHeader) }, title);
        c.Text(title, Font::Body, { px(49), px(1), w - pad, px(kHeader + 1) }, t.text);
        if (t.contrast) c.RoundRect({ 0, px(kHeader), w, px(kHeader) + 1 }, 0, t.divider);
        scroll(false);
    };

    // The shortcut, key by key, as Windows shows it next to its page titles. It ends at `right`, if given, or starts at
    // `left`; returns where it starts.
    auto keys = [&](int left, int right, int middle, Color color) {
        std::vector<std::pair<std::wstring, int>> caps;
        int whole = -px(4);
        for (std::wstring key : Keys(app::Shortcut())) {
            CharUpperW(key.data());
            const int wide = std::max(px(kKey), Canvas::Measure(key, Font::Key, Dpi()) + px(7));
            caps.push_back({ key, wide });
            whole += wide + px(4);
        }
        if (right) left = right - whole;
        else if (left + whole > w - pad) return left;  // does not fit
        int x = left;
        for (const auto& [key, wide] : caps) {
            const RECT cap{ x, middle - px(kKey) / 2, x + wide, middle - px(kKey) / 2 + px(kKey) };
            c.Stroke(cap, 3, { 0, 0, 0, 0 }, t.key);
            c.Text(key, Font::Key, cap, color, DT_CENTER);
            x += wide + px(4);
        }
        return left;
    };

    // The four alert settings: the general ones (empty key) or those of a device.
    auto alerts = [&](const std::wstring& key) {
        const settings::Alerts now = settings::AlertsFor(key);
        const wchar_t* blocked = key.empty() || settings::HasOwnAlerts(key) ? nullptr : L"";
        auto change = [key](settings::Alerts next) {
            settings::SetAlerts(key, next);
            if (!g_slide) app::SettingsChanged();  // while dragging, on release
        };
        auto with = [now](auto set) { settings::Alerts next = now; set(next); return next; };
        y = toggle(y, 0, T(L"Batería baja", L"Low battery"), now.low, [=] { change(with([](auto& a) { a.low = !a.low; })); }, nullptr, blocked);
        y = slider(y, T(L"Avisar al bajar al", L"Alert when down to"), now.lowAt, settings::kLowMin, settings::kLowMax, now.low && !blocked, L"LowLevel",
                   [=](int v) { change(with([v](auto& a) { a.lowAt = v; })); });
        y = toggle(y, 0, T(L"Carga completa", L"Fully charged"), now.full, [=] { change(with([](auto& a) { a.full = !a.full; })); }, nullptr, blocked);
        slider(y, T(L"Avisar al cargar al", L"Alert when charged to"), now.fullAt, settings::kFullMin, settings::kFullMax, now.full && !blocked, L"FullLevel",
               [=](int v) { change(with([v](auto& a) { a.fullAt = v; })); });
    };
    if (g_page == flyout::Page::Devices) {
        g_title = T(L"Dispositivos", L"Devices");
        say({ pad, 0, w - pad, y }, g_title);
        c.Text(g_title, Font::Body, { pad, px(1), w - pad, y + px(1) }, t.text);
        scroll(false);
        if (g_items.empty()) {
            const wchar_t* none = g_readAt ? T(L"No hay dispositivos inalámbricos conectados", L"No wireless devices connected") : T(L"Buscando…", L"Looking…");
            say({ pad, y, w - pad, y + px(kDevice) }, none);
            c.Text(none, Font::Body, { pad, y, w - pad, y + px(kDevice) }, t.secondary);
        }
        auto device = [&](const Item& i, int y) {
            const Color main = i.dim ? t.disabled : t.text, second = i.dim ? t.disabled : t.secondary;
            const int right = w - px(45);  // the arrow of its page
            c.Icon(0xE76C, { w - pad - px(16), y, w - pad, y + px(kDevice) }, second, Font::IconSmall);
            int edge = right;
            if (!i.value.empty()) {
                // Battery and percentage, as Windows gives them for Bluetooth devices.
                edge = right - px(i.percent >= 0 ? 16 + 6 + 34 : 60);
                if (i.percent >= 0) {
                    const int step = std::clamp((i.percent + 5) / 10, 0, 10);
                    c.Icon((wchar_t)((i.charging ? 0xEBAB : 0xEBA0) + step), { right - px(16), y, right, y + px(kDevice) }, second);
                    c.Text(i.value, Font::Caption, { edge, y, right - px(16 + 6), y + px(kDevice) }, second, DT_RIGHT);
                } else {
                    c.Text(i.value, Font::Caption, { edge, y, right, y + px(kDevice) }, second, DT_RIGHT);
                }
                edge -= px(12);
            }
            c.Icon(Glyph(i.kind, i.bluetooth), { pad, y + px(12), pad + px(16), y + px(32) }, main);
            c.Text(i.name, Font::Body, { px(kText), y + px(11), edge, y + px(31) }, main);
            c.Text(i.status, Font::Caption, { px(kText), y + px(31), edge, y + px(47) }, second);
        };
        scroll(true);
        const Item* lifted = nullptr;
        int liftedAt = 0;
        double card = 1;  // its background fades as it settles, when it no longer covers any text
        for (const auto& i : g_items) {
            const RECT row{ px(5), y + px(2), w - px(5), y + px(kDevice - 2) };
            const std::wstring words = joined({ i.name, i.value, i.status });
            {
                const int s = state(row, [key = i.key] { flyout::OpenDevice(key); }, i.key);
                if (g_items.size() > 1) g_hits.back().drag = i.key;
                tell(Role::Button, words, g_items.size() > 1 ? T(L"Alt, Mayús y flechas para moverlo", L"Alt, Shift and arrows to move it") : L"");
                if (s && !g_dragging && i.key != g_lifted) {
                    glow(row, s == 2);
                    for (int dot = 0; dot < 6 && g_items.size() > 1; dot++) {  // grip
                        const int dx = px(9 + dot % 2 * 3), dy = y + px(18 + dot / 2 * 3);
                        c.RoundRect({ dx, dy, dx + px(1), dy + px(1) }, 0, t.secondary);
                    }
                }
            }
            const auto shift = g_rows.find(i.key);
            const int at = y + (shift == g_rows.end() ? 0 : (int)std::lround(shift->second.value));
            if (i.key == g_lifted && (g_dragging || shift != g_rows.end())) {
                lifted = &i, liftedAt = g_dragging ? g_dragY - Offset() : at;
                if (!g_dragging) card = std::min(1.0, std::fabs(shift->second.value) / px(24));
            } else {
                device(i, at);
            }
            y += px(kDevice);
        }
        if (lifted) {
            Color fill = t.lifted, line = t.divider;
            fill.a = (BYTE)(fill.a * card), line.a = (BYTE)(line.a * card);
            c.Stroke({ px(5), liftedAt + px(2), w - px(5), liftedAt + px(kDevice - 2) }, 4, fill, line);
            device(*lifted, liftedAt);
        }
        settle(true);
        if (!g_printers.empty() || SoundRow()) {
            y = divider(y);
        }
        if (!g_printers.empty()) {
            // If something is wrong with one of them, it shows without entering.
            const auto busy = std::find_if(g_printers.begin(), g_printers.end(), [](const Printer& p) { return p.status != printers::Ready(); });
            y = link(y, 0xE749, T(L"Impresoras", L"Printers"), busy != g_printers.end() ? busy->status + L" · " + busy->name : g_printers.size() == 1 ? g_printers[0].name
                     : std::to_wstring(g_printers.size()) + T(L" encendidas", L" on"), flyout::Page::Printers);
        }
        if (SoundRow()) {
            const auto active = std::find_if(g_outputs.begin(), g_outputs.end(), [](const Output& o) { return o.active; });
            const bool none = active == g_outputs.end();
            link(y, none ? kSpeakerGlyph : active->glyph, T(L"Salida de sonido", L"Sound output"), none ? T(L"Ninguna", L"None") : active->name, flyout::Page::Sound);
        }
    } else if (g_page == flyout::Page::Device) {
        const Item* i = ShownDevice();
        heading(i ? i->name.c_str() : L"");
        auto modes = [&](int y) {
            const noise::State* now = ShownNoise();
            if (!now) return y;
            const wchar_t* title = T(L"Control de ruido", L"Noise control");
            y = divider(y);
            say({ pad, y, w - pad, y + px(kSection) }, title);
            c.Text(title, Font::Body, { pad, y, w - pad, y + px(kSection) }, t.text);
            const std::pair<unsigned, const wchar_t*> all[] = { { noise::Off, T(L"Desactivado", L"Off") }, { noise::Transparency, T(L"Transparencia", L"Transparency") },
                                                                       { noise::Adaptive, T(L"Adaptable", L"Adaptive") }, { noise::Cancelling, T(L"Cancelación", L"Noise cancelling") } };
            std::vector<std::wstring> names;
            std::vector<unsigned> which;
            int chosen = -1;
            for (const auto& [mode, name] : all) {
                if (!(now->modes & mode)) continue;
                if (mode == now->mode) chosen = (int)names.size();
                names.push_back(name), which.push_back(mode);
            }
            choice(pad, y + px(kSection), names, chosen, [which](int n) {
                const auto at = g_noise.find(g_device);
                if (at == g_noise.end() || at->second.mode == which[n]) return;
                at->second.mode = which[n];  // shown at once; if it is not taken, it goes back
                app::AskNoise(g_device, which[n]);
                flyout::Repaint();
            });
            return y + px(kSection + kPeriod);
        };
        if (i && !HasLevel(*i)) {
            y = line(y, T(L"Batería", L"Battery"), i->charging ? T(L"Cargando", L"Charging") : T(L"No disponible", L"Not available"));
            modes(line(y, T(L"Conexión", L"Connection"), i->link.empty() ? T(L"2,4 GHz", L"2.4 GHz") : i->link));
        } else if (i) {
            y = line(y, T(L"Batería", L"Battery"), i->value + (i->dim ? T(L" · En reposo", L" · Asleep") : i->charging ? T(L" · Cargando", L" · Charging") : L""));
            y = divider(modes(line(y, T(L"Tiempo restante", L"Time left"), i->charging ? T(L"Cargando", L"Charging") : !i->left.empty() ? i->left : i->percent < 0 ? T(L"Este modelo no lo permite", L"Not available on this model") : T(L"Enchufado", L"Plugged in"))));
            const int chosen = std::clamp(settings::Number(L"Period", 0), 0, 2);
            const Period& period = kPeriods[chosen];
            choice(pad, y + px(4), { kPeriods[0].name, kPeriods[1].name, kPeriods[2].name }, chosen, [](int n) { settings::SetNumber(L"Period", n); flyout::Repaint(); });
            y += px(kPeriod);
            // Bars, like the battery chart in Windows Settings.
            const std::vector<int> levels = history::Levels(i->key, period.hours, period.bars);
            int least = 101, most = -1;
            for (int level : levels)
                if (level >= 0) least = std::min(least, level), most = std::max(most, level);
            say({ 0, y, w, y + px(kChart) }, joined({ T(L"Batería a lo largo del tiempo", L"Battery over time"), most < 0 ? T(L"aún sin datos", L"no data yet")
                : T(L"entre el ", L"between ") + std::to_wstring(least) + T(L" % y el ", L"% and ") + std::to_wstring(most) + T(L" %", L"%") }));
            const int top = y + px(12), base = y + px(100), right = w - pad - px(40);
            auto edge = [&](int n) { return pad + MulDiv(right - pad, n, period.bars); };
            for (int mark = 0; mark <= 100; mark += 50) {
                const int at = base - (base - top) * mark / 100;
                c.RoundRect({ pad, at, right, at + 1 }, 0, t.divider);
                c.Text(std::to_wstring(mark) + T(L" %", L"%"), Font::Caption, { right, at - px(8), w - pad, at + px(8) }, t.secondary, DT_RIGHT);
            }
            for (int n = 0; n < period.bars; n++)
                if (levels[n] >= 0) c.RoundRect({ edge(n), base - std::max(px(2), (base - top) * levels[n] / 100), edge(n + 1) - px(2), base }, 2, t.secondary);
            c.Text(period.since, Font::Caption, { pad, base + px(6), right, base + px(24) }, t.secondary);
            c.Text(T(L"Ahora", L"Now"), Font::Caption, { pad, base + px(6), right, base + px(24) }, t.secondary, DT_RIGHT);
            y = divider(y + px(kChart));
            link(y, 0xEA8F, T(L"Avisos", L"Alerts"), settings::HasOwnAlerts(i->key) ? AlertsText(settings::AlertsFor(i->key)) : T(L"Los generales", L"Same as the rest"), flyout::Page::DeviceAlerts);
        }
    } else if (g_page == flyout::Page::DeviceAlerts) {
        const Item* i = ShownDevice();
        heading((T(L"Avisos de ", L"Alerts for ") + (i ? i->name : L"")).c_str());
        const bool own = settings::HasOwnAlerts(g_device);
        y = divider(toggle(y, 0, T(L"Usar los avisos generales", L"Use the general alerts"), !own, [own] {
            if (own) settings::ForgetAlerts(g_device);
            else settings::SetAlerts(g_device, settings::AlertsFor(L""));  // starts from what it already had
            app::SettingsChanged();
        }));
        alerts(g_device);
    } else if (g_page == flyout::Page::Shortcut) {
        heading(T(L"Atajo de teclado", L"Keyboard shortcut"));
        const bool on = settings::Get(L"Shortcut", true);
        y = toggle(y, 0, T(L"Cambiar de salida con el teclado", L"Switch output with the keyboard"), on, [on] {
            settings::Set(L"Shortcut", !on);
            StopRecording();
            flyout::Repaint();
        });
        const RECT row{ px(5), y + px(2), w - px(5), y + px(kDevice - 2) };
        const int s = on ? state(row, [] {
            if (g_recording) return StopRecording();
            g_recording = true, g_advice.clear();
            app::ReleaseShortcut();
            flyout::Repaint();
        }, L"Keys") : 0;
        if (on) tell(Role::Button, {});
        else say(row, {});
        narration::Element& told = g_told.back();
        if (s || g_recording) glow(row, s == 2);
        const int edge = g_recording ? w - pad : keys(0, w - pad, y + px(kDevice / 2), on ? t.secondary : t.disabled) - px(12);
        const std::wstring under = !g_recording ? app::ShortcutTaken() ? T(L"Las usa otra aplicación", L"Used by another app") : T(L"Pulsa para elegir otras", L"Click to choose others")
                                   : g_advice.empty() ? T(L"Esc para dejarlo como estaba", L"Esc to leave it as it was") : g_advice;
        told.name = g_recording ? T(L"Pulsa las teclas…", L"Press the keys…") : joined({ T(L"Teclas", L"Keys"), KeysText(app::Shortcut()) });
        told.help = under;
        c.Text(g_recording ? T(L"Pulsa las teclas…", L"Press the keys…") : T(L"Teclas", L"Keys"), Font::Body, { pad, y + px(11), edge, y + px(31) }, on ? t.text : t.disabled);
        c.Text(under, Font::Caption, { pad, y + px(31), edge, y + px(47) }, on ? t.secondary : t.disabled);
        y += px(kDevice);
        if (!g_outputs.empty()) {
            y = divider(y);
            say({ pad, y, w - pad, y + px(kSection) }, T(L"Salidas que recorre", L"Outputs it goes through"));
            c.Text(T(L"Salidas que recorre", L"Outputs it goes through"), Font::BodyStrong, { pad, y, w - pad, y + px(kSection) }, on ? t.text : t.disabled);
            y += px(kSection);
            scroll(true);
            for (const auto& o : g_outputs) {
                const bool in = settings::InCycle(o);
                y = toggle(y, o.glyph, o.name, in, [o, in] { settings::SetInCycle(o, !in); flyout::Repaint(); }, nullptr, on ? nullptr : L"");
                if (on) g_hits.back().id = o.id;
            }
            settle(true);
        }
    } else if (g_page == flyout::Page::Sound) {
        heading(T(L"Salida de sonido", L"Sound output"));
        if (settings::Get(L"Shortcut", true) && !app::ShortcutTaken())
            keys(px(49 + 8) + Canvas::Measure(T(L"Salida de sonido", L"Sound output"), Font::Body, Dpi()), 0, px(kHeader / 2 + 1), t.secondary);
        if (g_outputs.empty()) say({ pad, y, w - pad, y + px(kOutput) }, T(L"No hay ninguna salida de sonido", L"There is no sound output"));
        if (g_outputs.empty()) c.Text(T(L"No hay ninguna salida de sonido", L"There is no sound output"), Font::Body, { pad, y, w - pad, y + px(kOutput) }, t.secondary);
        scroll(true);
        for (const auto& o : g_outputs) {
            const RECT row{ px(5), y + px(2), w - px(5), y + px(kOutput - 2) };
            const int s = state(row, [id = o.id] {
                for (auto& each : g_outputs) each.active = each.id == id;  // without waiting for Windows, which confirms it later
                flyout::Repaint();
                app::SelectOutput(id);
            }, o.id);
            tell(Role::Option, o.name, {}, o.active);
            if (s || o.active) glow(row, s == 2);
            if (o.active) c.RoundRect({ row.left, y + px(kOutput / 2 - 8), row.left + px(3), y + px(kOutput / 2 + 8) }, 2, t.contrast ? t.text : t.accent);
            c.Icon(o.glyph, { px(15), y, px(31), y + px(kOutput) }, t.text);
            c.Text(o.name, Font::Body, { px(39), y, w - px(12), y + px(kOutput) }, t.text);
            y += px(kOutput);
        }
        settle(true);
        if (g_outputs.empty()) y += px(kOutput);
        link(divider(y), 0xE9E9, T(L"Opciones", L"Options"), T(L"Cambio automático, micrófono y atajo", L"Automatic switching, microphone and shortcut"), flyout::Page::SoundOptions);
    } else if (g_page == flyout::Page::SoundOptions) {
        heading(T(L"Opciones de sonido", L"Sound options"));
        const bool automatic = settings::Get(L"AutoOutput", false);
        y = toggle(y, 0, T(L"Cambiar automáticamente", L"Switch automatically"), automatic, [=] { settings::Set(L"AutoOutput", !automatic); app::SettingsChanged(); },
                   T(L"Al encender unos cascos, y de vuelta al apagarlos", L"When a headset turns on, and back when it's off"));
        const bool input = settings::Get(L"AutoInput", true);
        const std::wstring current = g_input.empty() ? T(L"No hay ninguno", L"There is none") : T(L"En uso: ", L"In use: ") + g_input;
        y = toggle(y, 0, T(L"Cambiar también el micrófono", L"Switch the microphone too"), input, [=] { settings::Set(L"AutoInput", !input); app::SettingsChanged(); }, current.c_str());
        link(y, 0xE765, T(L"Atajo de teclado", L"Keyboard shortcut"), !settings::Get(L"Shortcut", true) ? T(L"Desactivado", L"Off") : app::ShortcutTaken() ? T(L"Lo usa otra aplicación", L"Used by another app") : KeysText(app::Shortcut()),
             flyout::Page::Shortcut);
    } else if (g_page == flyout::Page::Printers) {
        heading(T(L"Impresoras", L"Printers"));
        scroll(true);
        for (const auto& p : g_printers) {
            const int level = p.Lowest();
            y = link(y, 0xE749, p.name, p.jobs ? p.status + L" · " + Jobs(p.jobs) : p.status, flyout::Page::Printer, level < 0 ? L"" : p.LowestKind() + L" " + std::to_wstring(level) + L"%");
            g_hits.back().id = p.queue;
            g_hits.back().action = [queue = p.queue] { g_printer = queue; flyout::Open(flyout::Page::Printer); };
        }
        settle(true);
    } else if (g_page == flyout::Page::Printer) {
        const Printer* p = Shown();
        heading(p ? p->name.c_str() : L"");
        if (p) {
            scroll(true);
            for (const auto& s : p->supplies) {
                const int line = y + px(35);
                say({ 0, y, w, y + px(kSupply) }, joined({ s.name, s.percent < 0 ? T(L"Sin datos", L"No data") : std::to_wstring(s.percent) + L"%" }));
                c.Text(s.name, Font::Body, { pad, y + px(6), w - px(90), y + px(26) }, t.text);
                c.Text(s.percent < 0 ? T(L"Sin datos", L"No data") : std::to_wstring(s.percent) + L"%", Font::Caption, { w - px(90), y + px(6), w - pad, y + px(26) }, t.secondary, DT_RIGHT);
                c.RoundRect({ pad, line, w - pad, line + px(4) }, 2, t.divider);
                if (s.percent > 0) c.RoundRect({ pad, line, pad + std::max(px(4), MulDiv(w - 2 * pad, s.percent, 100)), line + px(4) }, 2, t.secondary);
                y += px(kSupply);
            }
            settle(true);
            if (!p->supplies.empty()) {
                y = divider(y);
            }
            y = line(y, T(L"Estado", L"Status"), p->standard ? p->status + T(L" · Predeterminada", L" · Default") : p->status);
            y = line(y, T(L"En cola", L"In queue"), p->jobs ? Jobs(p->jobs) : T(L"Nada", L"Nothing"));
            if (!p->link.empty()) line(y, T(L"Conexión", L"Connection"), p->link);
        }
    } else if (g_page == flyout::Page::Settings) {
        heading(T(L"Configuración", L"Settings"));
        const bool autostart = settings::Autostart();
        y = toggle(y, 0xE770, T(L"Iniciar con Windows", L"Start with Windows"), autostart, [=] { settings::SetAutostart(!autostart); flyout::Repaint(); });
        y = link(y, 0xE8FD, L"Panel", T(L"Impresoras y salida de sonido", L"Printers and sound output"), flyout::Page::Panel);
        y = link(y, 0xE90E, T(L"Barra de tareas", L"Taskbar"), T(L"Batería, posición y dispositivos", L"Battery, position and devices"), flyout::Page::Taskbar);
        y = link(y, 0xEA8F, T(L"Avisos", L"Alerts"), AlertsText(settings::AlertsFor(L"")), flyout::Page::Alerts);
        link(y, 0xE90F, T(L"Avanzado", L"Advanced"), T(L"Dispositivos desconocidos e historial", L"Unknown devices and history"), flyout::Page::Advanced);
    } else if (g_page == flyout::Page::Advanced) {
        heading(T(L"Avanzado", L"Advanced"));
        const bool unknown = app::AsksUnknown();
        y = toggle(y, 0xE9CE, T(L"Dispositivos desconocidos", L"Unknown devices"), unknown, [=] { app::AskUnknown(!unknown); flyout::Repaint(); },
               T(L"Intentar leer su batería", L"Try to read their battery"));
        action(y, 0xE74D, T(L"Borrar historial de batería", L"Clear battery history"),
               g_wipe == Wipe::Asked ? T(L"Pulsa otra vez para borrarlo", L"Click again to clear it") : g_wipe == Wipe::Done ? T(L"Borrado", L"Cleared")
                   : T(L"El tiempo restante empieza de cero", L"The time left starts from scratch"), [] {
                   g_wipe = g_wipe == Wipe::Asked ? Wipe::Done : Wipe::Asked;
                   if (g_wipe == Wipe::Done) app::ClearHistory();
                   flyout::Repaint();
               });
    } else if (g_page == flyout::Page::Panel) {
        heading(L"Panel");
        const bool printers = settings::Get(L"Printers", true), sound = settings::Get(L"Sound", true);
        y = toggle(y, 0xE749, T(L"Mostrar impresoras", L"Show printers"), printers, [=] {
            settings::Set(L"Printers", !printers);
            if (printers) flyout::UpdatePrinters({});
            app::RefreshPrinters();
            flyout::Repaint();
        });
        toggle(y, kSpeakerGlyph, T(L"Mostrar salida de sonido", L"Show sound output"), sound, [=] { settings::Set(L"Sound", !sound); flyout::Repaint(); });
    } else if (g_page == flyout::Page::Alerts) {
        heading(T(L"Avisos", L"Alerts"));
        alerts(L"");
    } else if (g_page == flyout::Page::About) {
        using update::State;
        heading(T(L"Acerca de", L"About"));
        y = divider(line(y, T(L"Versión", L"Version"), APP_VERSION));
        const update::Status& now = update::Now();
        const bool busy = now.state == State::Checking || now.state == State::Downloading || now.state == State::Installing, fresh = !now.version.empty();
        const int days = update::DaysSinceCheck();
        const std::wstring title = now.state == State::Checking ? T(L"Buscando actualizaciones…", L"Checking for updates…") : now.state == State::Downloading ? T(L"Descargando la versión ", L"Downloading version ") + now.version
                                   : now.state == State::Installing ? T(L"Instalando la versión ", L"Installing version ") + now.version : fresh ? T(L"Instalar la versión ", L"Install version ") + now.version : T(L"Buscar actualizaciones", L"Check for updates");
        const std::wstring under = now.state == State::Checking ? T(L"Un momento", L"One moment") : now.state == State::Downloading ? std::to_wstring(now.percent) + T(L" %", L"%")
                                   : now.state == State::Failed ? fresh ? T(L"No se ha podido instalar. Pulsa para repetirlo", L"Could not install it. Click to try again") : T(L"No se ha podido comprobar. Pulsa para repetirlo", L"Could not check. Click to try again")
                                   : now.state == State::Current ? T(L"Ya tienes la última versión", L"You have the latest version") : fresh ? T(L"La aplicación se cierra y vuelve sola", L"The app closes and comes back by itself")
                                   : days < 0 ? T(L"Aún no se ha comprobado", L"Not checked yet") : days == 0 ? T(L"Comprobado hoy", L"Checked today") : days == 1 ? T(L"Comprobado ayer", L"Checked yesterday") : T(L"Comprobado hace ", L"Checked ") + std::to_wstring(days) + T(L" días", L" days ago");
        const RECT row{ px(5), y + px(2), w - px(5), y + px(kDevice - 2) };
        // While busy it is still a control, even if it does nothing: that way it does not lose the focus.
        const int s = state(row, busy ? std::function<void()>() : [fresh] { fresh ? update::Install() : update::Check(); }, L"Update");
        tell(Role::Button, joined({ title, under }));
        if (s && !busy) glow(row, s == 2);
        c.Icon(fresh ? 0xE896 : 0xE895, { pad, y + px(12), pad + px(16), y + px(32) }, t.text);
        c.Text(title, Font::Body, { px(kText), y + px(11), w - pad, y + px(31) }, t.text);
        c.Text(under, Font::Caption, { px(kText), y + px(31), w - pad, y + px(47) }, t.secondary);
        const bool daily = settings::Get(L"UpdateCheck", true);
        y = toggle(y + px(kDevice), 0, T(L"Buscar automáticamente", L"Check automatically"), daily, [=] { settings::Set(L"UpdateCheck", !daily); flyout::Repaint(); }, T(L"Una vez al día, en GitHub", L"Once a day, on GitHub"));
        y = divider(y);
        action(y, 0xE8A5, T(L"Créditos y licencia", L"Credits and license"), T(L"GPLv3 · Lectura basada en BatteryHub", L"GPLv3 · Reading based on BatteryHub"), [] {
            flyout::Close();
            ShellExecuteW(nullptr, L"open", (update::Home() + L"#credits-and-license").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }, true);
    } else {
        heading(T(L"Barra de tareas", L"Taskbar"));
        const bool left = strip::Where() == Side::Left;
        say({ pad, y, pad + px(110), y + px(kRow) }, T(L"Batería", L"Battery"));
        c.Text(T(L"Batería", L"Battery"), Font::Body, { pad, y, pad + px(110), y + px(kRow) }, t.text);
        choice(-1, y + px(10), { T(L"Nada", L"Nothing"), T(L"Porcentaje", L"Percentage"), T(L"Barra", L"Bar") }, (int)strip::Shows(), [](int n) { settings::SetNumber(L"BarLevel", n); app::SettingsChanged(); });
        y += px(kRow);
        y = toggle(y, 0, T(L"Alinear a la izquierda", L"Align to the left"), left, [=] {
            settings::SetNumber(L"BarSide", (int)(left ? Side::Right : Side::Left));
            strip::Repaint();
            flyout::Reopen();
        }, nullptr, strip::LeftTaken());
        if (strip::Several()) {
            const bool all = settings::Get(L"AllBars", true);
            y = toggle(y, 0, T(L"En todas las pantallas", L"On every display"), all, [=] {
                RECT before{}, after{};
                strip::ScreenRect(before);
                settings::Set(L"AllBars", !all);
                strip::Tick();
                strip::ScreenRect(after);
                if (EqualRect(&before, &after)) flyout::Repaint();
                else flyout::Reopen();  // the panel was next to one that is gone
            });
        }
        if (std::any_of(g_items.begin(), g_items.end(), HasLevel)) {
            y = divider(y);
            say({ pad, y, w - pad, y + px(kSection) }, T(L"Dispositivos a la vista", L"Visible devices"));
            c.Text(T(L"Dispositivos a la vista", L"Visible devices"), Font::BodyStrong, { pad, y, w - pad, y + px(kSection) }, t.text);
            y += px(kSection);
            scroll(true);
            for (const auto& i : g_items) {
                if (!HasLevel(i)) continue;
                y = toggle(y, Glyph(i.kind, i.bluetooth), i.name, !i.hidden,
                           [key = i.key, hidden = i.hidden] { settings::SetHidden(key, !hidden); app::SettingsChanged(); });
                g_hits.back().id = i.key;
            }
            settle(true);
        }
    }
    settle(false);
    if (g_zone.whole) {
        const double open = g_bar.value;
        const RECT lane{ w - px(kLane), g_zone.top, w, g_zone.top + g_zone.view };
        auto faded = [&](Color color) { color.a = (BYTE)(color.a * open); return color; };
        c.RoundRect(lane, 6, faded(t.lifted));
        c.Icon(0xEDDB, { lane.left, lane.top + px(2), lane.right, lane.top + px(kArrow - 2) }, faded(t.track), Font::IconTiny);
        c.Icon(0xEDDC, { lane.left, lane.bottom - px(kArrow - 2), lane.right, lane.bottom - px(2) }, faded(t.track), Font::IconTiny);
        const auto [from, size] = Thumb();
        const int right = w - px(3), wide = (int)std::lround(px(kThin) + (px(kThumb) - px(kThin)) * open);
        c.RoundRect({ right - wide, from, right, from + size }, 3, t.track);
    }

    const int top = c.height() - px(kFooter);
    c.RoundRect({ 0, top, w, c.height() }, 0, t.footer);
    c.RoundRect({ 0, top, w, top + 1 }, 0, t.footerLine);
    auto web = [&](int state) { return t.contrast ? state ? t.accent : t.hot : state ? t.text : t.secondary; };  // what looks like a link
    const bool root = g_page <= flyout::Page::DeviceAlerts, sound = g_page == flyout::Page::Sound, queue = g_page == flyout::Page::Printer,
               versions = g_page == flyout::Page::About;
    const int by = top + px(6), size = px(36), step = px(40), edge = w - px(13);
    if (sound || queue || versions || g_page == flyout::Page::Printers) {
        const std::wstring more = versions ? T(L"Ver las versiones en GitHub", L"See the versions on GitHub") : sound ? T(L"Más opciones de configuración del volumen", L"More volume settings") : queue ? T(L"Abrir la cola de impresión", L"Open the print queue") : T(L"Más opciones de impresoras", L"More printer settings");
        const int s = state({ pad - px(2), top + px(8), pad + Canvas::Measure(more, Font::Caption, Dpi()) + px(2), c.height() - px(8) }, [queue, sound, versions] {
            flyout::Close();
            if (versions) ShellExecuteW(nullptr, L"open", update::Page().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            else if (!queue) ShellExecuteW(nullptr, L"open", sound ? L"ms-settings:sound" : L"ms-settings:printers", nullptr, nullptr, SW_SHOWNORMAL);
            else ShellExecuteW(nullptr, L"open", L"rundll32.exe", (L"printui.dll,PrintUIEntry /o /n \"" + g_printer + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
        }, more);
        tell(Role::Button, more);
        c.Text(more, Font::Caption, { pad - px(1), top - px(1), w - pad, c.height() - px(3) }, web(s));
        return finish();
    }
    // The version leads to the updates, and if there is a new one, that is the one announced.
    const bool fresh = !root && !update::Now().version.empty();
    const std::wstring foot = root ? ReadAge() : fresh ? T(L"Versión ", L"Version ") + update::Now().version + T(L" disponible", L" available") : T(L"Versión " APP_VERSION, L"Version " APP_VERSION);
    int touched = 0;
    if (g_page == flyout::Page::Device) {
        const std::wstring copy = g_copied ? T(L"Copiado", L"Copied") : T(L"Copiar información", L"Copy information");
        const int s = state({ pad - px(2), top + px(8), pad + Canvas::Measure(copy, Font::Caption, Dpi()) + px(2), c.height() - px(8) }, CopyReport, L"Copy");
        tell(Role::Button, copy, T(L"Para avisar de un fallo en GitHub", L"To report a fault on GitHub"));
        c.Text(copy, Font::Caption, { pad - px(1), top - px(1), w - px(96), c.height() - px(3) }, web(s));
    }
    if (!root && update::Enabled())
        touched = state({ pad, top + px(8), pad + Canvas::Measure(foot, Font::Caption, Dpi()) + px(2), c.height() - px(8) }, [] {
            g_beforeAbout = g_page;
            flyout::Open(flyout::Page::About);
        }, L"Version");
    if (!root && update::Enabled()) tell(Role::Button, foot, T(L"Acerca de", L"About"));
    else if (g_page != flyout::Page::Device) say({ pad, top, w - px(96), c.height() }, foot);
    if (g_page != flyout::Page::Device) c.Text(foot, Font::Caption, { pad, top - px(1), w - px(96), c.height() - px(3) }, !root && update::Enabled() && t.contrast ? web(touched) : touched || fresh ? t.text : t.secondary);
    const RECT second{ edge - step - size, by, edge - step, by + size };
    if (root) spinner(second, kReload, T(L"Actualizar", L"Refresh"), [] { app::Refresh(); app::RefreshPrinters(); });
    else button(second, 0xE7E8, T(L"Salir de la aplicación", L"Exit the app"), [] { app::Quit(); });
    // The gear is always in the same place, so that it finishes spinning even if the page has already changed.
    spinner({ edge - size, by, edge, by + size }, kGear, root ? T(L"Configuración", L"Settings") : T(L"Volver a los dispositivos", L"Back to the devices"), [root] { flyout::Open(root ? flyout::Page::Settings : flyout::Page::Devices); });
    finish();
}

void RenderContent() {
    g_damage = {}, g_whole = true;
    auto id = [](int at) { return at >= 0 && at < (int)g_hits.size() ? g_hits[at].id : std::wstring(); };
    const std::wstring hover = id(g_hover), pressed = id(g_pressed);
    g_content = std::make_unique<Canvas>(Px(kWidth), HeightPx(), Dpi());
    Render(*g_content);
    if (g_dragging || (id(g_hover) == hover && id(g_pressed) == pressed)) return;
    // Controls were added or removed: the one under the mouse is no longer in the same position, and another would light up.
    auto find = [](const std::wstring& id) {
        const auto at = std::find_if(g_hits.begin(), g_hits.end(), [&](const Hit& h) { return h.id == id; });
        return id.empty() || at == g_hits.end() ? -1 : (int)(at - g_hits.begin());
    };
    g_hover = find(hover), g_pressed = find(pressed);
    Render(*g_content);
}

void DamageZone() {
    const RECT zone{ 0, g_zone.top, Px(kWidth), g_zone.top + g_zone.view };
    UnionRect(&g_damage, &g_damage, &zone);
}

void Damage(int hit) {
    if (hit < 0 || hit >= (int)g_hits.size()) return;
    RECT r = g_hits[hit].rect;
    if (g_hits[hit].slide) r = { 0, r.top - Px(48), Px(kWidth), r.bottom };  // with the value above
    UnionRect(&g_damage, &g_damage, &r);
}

// The same drawing, but touching only `g_damage`, which stays noted for `Present`. False if it has to be whole after all.
bool RenderPart() {
    const size_t before = g_hits.size();
    if (g_content->height() != HeightPx()) return false;
    g_content->Clip(g_damage);
    Render(*g_content);
    g_content->Unclip();
    return g_hits.size() == before;
}

// In dark mode it reproduces what was measured over eight background colours with an error under 2 levels.
void Tint() {
    const Theme t = AppTheme();
    if (t.contrast) return g_acrylic.Fill(0xFF000000 | t.window.r << 16 | t.window.g << 8 | t.window.b);
    g_acrylic.Tint(t.dark ? Acrylic::Recipe{ 31, 0.92f, 0.52f, 36.2f, 36.2f } : Acrylic::Recipe{ 242.3f, 0.8947f, 0.106f, 223.4f, 238 });
}

// ---- composition and motion ---------------------------------------------------------------------------------

// Everything changes at once (position, size and pixels), so no frame is left half done. With `part`, only `g_damage` has
// changed since the previous one.
void Present(bool part = false) {
    const Theme t = AppTheme();
    const bool dark = t.dark;
    const int w = Px(kWidth), h = (int)std::lround(g_height.value), m = Px(kHalo);
    const int top = g_bottom - h + (int)std::lround(g_offset.value);
    const int whole = h + 2 * m;
    const bool redrawn = std::exchange(g_whole, false);
    part &= !redrawn && g_shadow && g_shownTop == top && g_shownHeight == h && h == g_content->height();
    if (!g_shadow || g_shadow->height() < whole || g_shadowDark != dark || g_shadowContrast != t.contrast) {
        g_shadowDark = dark, g_shadowContrast = t.contrast;
        const int tall = std::max(h, HeightPx());  // also valid for smaller heights: rebuilding it costs a frame
        g_shadow = std::make_unique<Canvas>(w + 2 * m, tall + 2 * m, Dpi());
        // Fitted to the one of the Windows panels: a short one that marks the edge and a long one, further down.
        if (!t.contrast) g_shadow->Shadow({ m, m + Px(2), m + w, m + tall + Px(2) }, kRadius, 2.1f, { 0, 0, 0, (BYTE)(dark ? 37 : 20) });
        if (!t.contrast) g_shadow->Shadow({ m, m + Px(8), m + w, m + tall + Px(8) }, kRadius, 8.5f, { 0, 0, 0, (BYTE)(dark ? 93 : 49) });
        g_frame = std::make_unique<Canvas>(w + 2 * m, tall + 2 * m, Dpi());
    }
    RECT dirty = std::exchange(g_damage, {});
    if (part) {
        OffsetRect(&dirty, m, m);
        if (IsRectEmpty(&dirty)) return;
        g_frame->Clip(dirty);
    }
    g_frame->Copy(*g_shadow, whole);
    g_frame->Panel(*g_content, m, m, h, Px(kFooter), g_acrylic.pixels(), g_acrylic.height(), top - g_column.top, kRadius,
                   t.frame, Px(t.contrast ? 2 : 1));
    g_frame->Unclip();
    g_shownTop = top, g_shownHeight = h;
    POINT at{ g_column.left - m, top - m }, from{};
    SIZE size{ g_frame->width(), std::clamp<int>(g_column.bottom - at.y, 1, whole) };  // down to the edge of the taskbar
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UPDATELAYEREDWINDOWINFO info{ sizeof(info), nullptr, &at, &size, g_frame->dc(), &from, 0, &blend, ULW_ALPHA, part ? &dirty : nullptr };
    UpdateLayeredWindowIndirect(g_wnd, &info);
}

// Curve of the Windows panels, cubic-bezier(0, 0, 0, 1): 1 at the start, 0 on arrival.
double Remaining(double t) {
    const double s = std::cbrt(std::clamp(t, 0.0, 1.0));
    return 1 - (3 * s * s - 2 * s * s * s);
}

void Aim(Ease& e, double to, double ms, bool leaving = false) {
    BOOL enabled = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
    e.from = e.value, e.to = to, e.ms = enabled ? ms : 0, e.leaving = leaving, e.start = Now();
}

bool Step(Ease& e) {
    const double t = e.ms > 0 ? std::min(1.0, (Now() - e.start) / 1000.0 / e.ms) : 1;
    e.value = e.to + (e.from - e.to) * (e.leaving ? 1 - Remaining(1 - t) : e.soft ? 1 - Curve(0.3, 0, t) : Remaining(t));
    return t >= 1;
}

bool Drag();
int HitAt(POINT p);

// What is under the mouse changes without it moving.
void Follow() {
    const int hover = g_tracking && !g_dragging && !g_pull ? HitAt(g_mouse) : g_hover;
    if (hover == g_hover) return;
    g_hover = hover;
    RenderPart();
}

// A single loop for everything: if something changes destination midway, it continues from where it is.
void Run() {
    if (g_animating) return;
    g_animating = true;
    bool still = false;
    for (;;) {
        const bool dragged = g_dragging && Drag();
        bool done = Step(g_offset);
        done &= Step(g_height);
        const double scrolled = g_scroll.value, opened = g_bar.value;
        done &= Step(g_scroll);
        done &= Step(g_bar);
        for (int n = 0; n < (int)g_hits.size(); n++)
            if (const auto core = g_cores.find(g_hits[n].id); core != g_cores.end()) {
                const double size = core->second.value;
                done &= Step(core->second);
                if (size != core->second.value) Damage(n);
            }
        const double shown = g_bubble.value;
        done &= Step(g_bubble);
        for (int n = 0; shown != g_bubble.value && n < (int)g_hits.size(); n++)
            if (g_hits[n].id == g_bubbleOf) Damage(n);
        const bool moved = scrolled != g_scroll.value;
        if (g_zone.whole && (moved || opened != g_bar.value)) DamageZone();
        const bool all = std::exchange(g_dirty, false) || dragged || !g_rows.empty();
        const bool changed = all || !g_spins.empty() || !IsRectEmpty(&g_damage);
        if (changed) {
            for (int n = 0; n < (int)g_hits.size(); n++)
                if (g_hits[n].spin && g_spins.count(g_hits[n].spin)) Damage(n);
            for (auto spin = g_spins.begin(); spin != g_spins.end();)
                spin = Now() - spin->second >= kSpinMs * 1000 ? g_spins.erase(spin) : std::next(spin);
            done &= g_spins.empty();
            for (auto row = g_rows.begin(); row != g_rows.end();) row = Step(row->second) ? g_rows.erase(row) : std::next(row);
            done &= g_rows.empty();
            if (all || !RenderPart()) RenderContent();
            if (moved) Follow();
        }
        // Showing the same thing again would make Windows repeat the mouse position, and that, another turn of the loop.
        if (!done || changed || !still) Present(changed);
        still = done && !changed;
        if (done && !g_dragging) break;
        if (done && !dragged) WaitMessage();  // row in the air and mouse still: nothing to draw
        else DwmFlush();
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return PostQuitMessage((int)msg.wParam);
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    g_animating = false;
    if (g_open) return;
    ShowWindow(g_wnd, SW_HIDE);
    g_content.reset(), g_shadow.reset(), g_frame.reset();
    g_damage = {}, g_shownHeight = -1;
    g_zone = {}, g_bar = {};
    g_cores.clear(), g_bubble = {};
    g_acrylic.Clear();
    g_spins.clear();
    Canvas::Forget();
    if (std::exchange(g_reopen, false)) flyout::Open(g_next);
}

void Redraw() {
    if (!g_content) return;
    g_dirty = g_animating;  // the next frame will draw it
    if (g_animating) return;
    RenderContent();
    Present();
}

// Only the controls that have changed: moving the mouse from one row to another does not redraw the panel.
void RedrawPart() {
    if (!g_content) return;
    if (g_animating) return;  // the next frame will draw it
    if (!RenderPart()) return Redraw();
    Present(true);
}

// The content has changed: it appears already in place and, if the height changes, the top edge slides to its spot.
void Relayout() {
    if (!g_content) return;
    RenderContent();
    if (g_open && g_height.to != HeightPx()) Aim(g_height, HeightPx(), 200);
    if (!g_animating) Run();
}

// ---- scrolling ----------------------------------------------------------------------------------------------

void ScrollTo(double to, double ms = 200) {
    if (!g_zone.whole) return;
    to = std::clamp(to, 0.0, (double)g_zone.most());
    if (to == g_scroll.to && g_scroll.value == to) return;
    Aim(g_scroll, to, ms);
    if (!g_animating) Run();
}

// So that the control with the focus can be seen.
void Reveal() {
    if (!g_zone.whole || g_focusAt < 0 || g_focusAt >= (int)g_hits.size() || !g_hits[g_focusAt].scrolls) return;
    const RECT r = g_hits[g_focusAt].place;
    const int up = g_zone.top - r.top + Px(2), down = r.bottom + Px(2) - g_zone.top - g_zone.view;
    if (up > 0) ScrollTo(Offset() - up);
    else if (down > 0) ScrollTo(Offset() + down);
}

bool OverBar(POINT p) { return g_zone.whole && p.x >= Px(kWidth - kLane) && p.x < Px(kWidth) && p.y >= g_zone.top && p.y < g_zone.top + g_zone.view; }

void OpenBar(bool open) {
    KillTimer(g_wnd, kBarTimer);
    if (g_bar.to == open) return;
    Aim(g_bar, open, 167);
    if (g_content && !g_animating) Run();
}

// The arrows move a little; the rest of the lane, a page; and the thumb follows the mouse.
void PressBar(int y) {
    const auto [from, size] = Thumb();
    const int top = g_zone.top, bottom = top + g_zone.view;
    KillTimer(g_wnd, kBarTimer);
    Aim(g_bar, 1, 167);
    if (y < top + Px(kArrow)) ScrollTo(g_scroll.to - Px(kRow));
    else if (y >= bottom - Px(kArrow)) ScrollTo(g_scroll.to + Px(kRow));
    else if (y < from) ScrollTo(g_scroll.to - g_zone.view);
    else if (y >= from + size) ScrollTo(g_scroll.to + g_zone.view);
    else {
        g_pull = [grab = y - from, size = size](int at) {
            const int track = g_zone.view - 2 * Px(kArrow) - size;
            if (track > 0) ScrollTo((double)(at - grab - g_zone.top - Px(kArrow)) * g_zone.most() / track, 0);
        };
        SetCapture(g_wnd);
    }
    if (!g_animating) Run();  // last: meanwhile it already attends to the mouse
}

// ---- dragging -----------------------------------------------------------------------------------------------

int IndexOf(const std::wstring& key) {
    for (int i = 0; i < (int)g_items.size(); i++)
        if (g_items[i].key == key) return i;
    return -1;
}

void Shift(const std::wstring& key, double from) {
    Ease& row = g_rows[key];
    row.value += from;
    row.soft = true;
    Aim(row, 0, 240);
}

// Takes the row to the mouse; false if nothing has moved since the previous frame.
bool Drag() {
    const int height = Px(kDevice), first = Px(kHeader), last = (int)g_items.size() - 1;
    int at = IndexOf(g_dragKey);
    if (g_zone.whole) {  // near an end, the list goes on under the row
        const int margin = Px(kDevice / 2), above = g_zone.top + margin - g_mouseY, below = g_mouseY - (g_zone.top + g_zone.view - margin);
        const double by = above > 0 ? -above / 4.0 : below > 0 ? below / 4.0 : 0;
        g_scroll.value = g_scroll.to = std::clamp(g_scroll.value + std::clamp(by, -12.0, 12.0), 0.0, (double)g_zone.most());
    }
    const int y = std::clamp(g_mouseY + Offset() - g_grab, first, first + last * height);
    if (at < 0 || y == g_dragY) return false;
    g_dragY = y;
    for (;;) {
        // It changes a little past the middle, so that it does not flicker between two places.
        const int off = y - (first + at * height), step = off > height * 11 / 20 ? 1 : off < -height * 11 / 20 ? -1 : 0;
        if (!step) return true;
        Shift(g_items[at + step].key, step * height);
        std::swap(g_items[at], g_items[at + step]);
        at += step;
        g_moved = true;
    }
}

// The same with the keyboard: one position up or down.
void Move(int step) {
    const int at = IndexOf(g_focus), to = at + step;
    if (g_page != flyout::Page::Devices || at < 0 || to < 0 || to >= (int)g_items.size()) return;
    std::vector<std::wstring> keys;
    for (auto& i : g_items) keys.push_back(i.key);
    std::swap(keys[at], keys[to]);
    g_lifted = g_focus;
    Shift(keys[at], step * Px(kDevice));
    Shift(keys[to], -step * Px(kDevice));
    app::Reorder(keys);
    Reveal();
}

void Drop() {
    g_pull = nullptr;
    const bool slid = (bool)std::exchange(g_slide, nullptr);
    const std::wstring key = std::move(g_dragKey);
    g_dragKey.clear();
    const bool held = std::exchange(g_dragging, false), moved = std::exchange(g_moved, false);  // before releasing the mouse, which re-enters here
    if (GetCapture() == g_wnd) ReleaseCapture();
    if (slid) app::SettingsChanged();  // what it changes outside the panel
    if (!held) return;
    const int at = IndexOf(key);
    if (at >= 0) Shift(key, g_dragY - (Px(kHeader) + at * Px(kDevice)));
    if (moved) {
        std::vector<std::wstring> keys;
        for (auto& i : g_items) keys.push_back(i.key);
        app::Reorder(keys);  // comes back through Update
    }
    g_dirty = true;
    if (g_content && !g_animating) Run();
}

void Place() {
    g_dpi = strip::Dpi();
    // Where Windows opens its own: at the bottom, 12 px from the screen and the taskbar, on the side where the icon is.
    RECT anchor{};
    if (!strip::ScreenRect(anchor)) GetWindowRect(GetDesktopWindow(), &anchor);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromRect(&anchor, MONITOR_DEFAULTTOPRIMARY), &mi);
    const RECT& work = mi.rcWork;
    const int width = Px(kWidth), left = strip::Where() == Side::Left ? work.left + Px(kMargin) : work.right - Px(kMargin) - width;
    g_column = { left, work.top, left + width, work.bottom };
    g_bottom = g_column.bottom - Px(kMargin);
}

// ---- window -------------------------------------------------------------------------------------------------

POINT Local(LPARAM lp) { return { GET_X_LPARAM(lp) - Px(kHalo), GET_Y_LPARAM(lp) - Px(kHalo) }; }

int HitAt(POINT p) {
    if (OverBar(p)) return -1;
    for (int i = 0; i < (int)g_hits.size(); i++)
        if (PtInRect(&g_hits[i].rect, p)) return i;
    return -1;
}

// The centre of the thumbs, towards the size it should have now.
void Swell() {
    bool any = false;
    for (int n = 0; n < (int)g_hits.size(); n++) {
        if (!g_hits[n].slide) continue;
        const double to = n == g_pressed && g_slide ? kCorePressed : n == g_hover ? kCoreHover : kCore;
        auto [core, fresh] = g_cores.try_emplace(g_hits[n].id);
        if (fresh) core->second.value = core->second.to = kCore;
        if (core->second.to == to) continue;
        Aim(core->second, to, to == kCore ? 167 : 250);
        any = true;
    }
    // Up while it is dragged, or while the keyboard is on it.
    const int on = g_slide ? g_pressed : g_keys ? g_focusAt : -1;
    const std::wstring moving = on >= 0 && on < (int)g_hits.size() && g_hits[on].slide ? g_hits[on].id : L"";
    if (!moving.empty()) g_bubbleOf = moving;
    if (g_bubble.to != (moving.empty() ? 0 : 1)) Aim(g_bubble, moving.empty() ? 0 : 1, 83), any = true;
    if (any && g_content && !g_animating) Run();
}

void SetHover(int hover) {
    if (hover == g_hover) return;
    Damage(g_hover);
    Damage(hover);
    g_hover = hover;
    RedrawPart();
    Swell();
}

void Activate() {
    if (g_focusAt < 0 || g_focusAt >= (int)g_hits.size()) return;
    const Hit hit = g_hits[g_focusAt];  // the action may rebuild g_hits
    if (hit.spin) Spin(hit.spin);
    if (hit.action) hit.action();
    if (g_open && !g_spins.empty()) Run();
}

// As in the Windows panels: Tab and the arrows go through the controls; Enter and Space press them.
bool Key(WPARAM key, bool repeated) {
    const bool shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
    if (alt && shift && (key == VK_UP || key == VK_DOWN)) return Move(key == VK_UP ? -1 : 1), true;
    if (key == VK_BACK || (alt && key == VK_LEFT)) {
        if (!repeated && g_page != flyout::Page::Devices) flyout::Open(Parent(g_page));
        return true;
    }
    if (alt) return false;
    const int count = (int)g_hits.size(), side = key == VK_LEFT ? -1 : key == VK_RIGHT ? 1 : 0;
    int to = 0;
    switch (key) {
        case VK_ESCAPE: flyout::Close(); return true;
        case VK_F5: app::Refresh(); app::RefreshPrinters(); return true;
        case VK_RETURN: case VK_SPACE:
            if (g_keys && !repeated) Activate();
            return true;
        case VK_LEFT: case VK_RIGHT:
            if (g_keys && g_focusAt >= 0 && g_focusAt < count && g_hits[g_focusAt].step) {
                const auto step = g_hits[g_focusAt].step;
                step(side);
                return true;
            }
            to = g_focusAt + side;
            break;
        case VK_TAB: to = g_focusAt + (shift ? -1 : 1); break;
        case VK_UP: to = g_focusAt - 1; break;
        case VK_DOWN: to = g_focusAt + 1; break;
        case VK_HOME: break;
        case VK_END: to = count - 1; break;
        case VK_PRIOR: case VK_NEXT: ScrollTo(g_scroll.to + (key == VK_NEXT ? 1 : -1) * g_zone.view); return true;
        default: return false;
    }
    if (!count) return true;
    if (!g_keys && g_focusAt >= 0 && key != VK_HOME && key != VK_END) to = g_focusAt;  // the first key press only shows where it is
    else if (g_focusAt < 0) to = key == VK_END || to < -1 ? count - 1 : 0;
    g_keys = true;
    g_focusAt = (to + count) % count;
    g_focus = g_hits[g_focusAt].id;
    Redraw();
    Reveal();
    Swell();
    return true;
}

// ---- screen readers -------------------------------------------------------------------------------------------

bool FocusOn(const std::wstring& id) {
    const auto at = std::find_if(g_hits.begin(), g_hits.end(), [&](const Hit& h) { return h.id == id; });
    if (!g_open || at == g_hits.end()) return false;
    g_keys = true, g_focusAt = (int)(at - g_hits.begin()), g_focus = id;
    Redraw();
    Reveal();
    return true;
}

const narration::Source& Told() {
    static const std::vector<narration::Element> none;
    static const narration::Source source{
        [](HWND) { return AppName() + L", " + g_title; },
        nullptr,
        []() -> const std::vector<narration::Element>& { return g_open ? g_told : none; },
        [] { return g_focusAt < 0 ? std::wstring() : g_focus; },
        [](const std::wstring& id) { FocusOn(id); },
        [](const std::wstring& id) {  // not right now: they wait for the answer, and it can take a while or close the panel
            g_asks.push_back(id);
            PostMessageW(g_wnd, kAct, 0, 0);
        },
        [](const std::wstring& id) { FocusOn(id); },
        [](const std::wstring& id, int value) {
            for (const auto& h : g_hits)
                if (h.id == id && h.set) return std::function<void(int)>(h.set)(value);
        },
    };
    return source;
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) flyout::Close();
            else SetFocus(h);
            return 0;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (g_open && g_recording && !(msg == WM_SYSKEYDOWN && wp == VK_F4)) {
                Record(wp);
                return 0;
            }
            if (g_open && Key(wp, lp & (1 << 30))) return 0;
            break;
        case WM_CLOSE:  // Alt+F4
            flyout::Close();
            return 0;
        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) == SC_KEYMENU) return 0;  // releasing Alt opens no menu
            break;
        case WM_MOUSEMOVE:
            if (!g_tracking) {
                TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, h, 0 };
                g_tracking = TrackMouseEvent(&track);
            }
            if (const auto slide = g_slide) {
                g_slideX = Local(lp).x;
                slide(g_slideX);
                Redraw();
                return 0;
            }
            if (const auto pull = g_pull) {
                pull(Local(lp).y);
                return 0;
            }
            if (!g_dragKey.empty()) {
                g_mouseY = Local(lp).y;
                if (g_dragging || std::abs(g_mouseY - g_pressY) <= Px(4)) return 0;
                g_dragging = g_dirty = true;
                g_lifted = g_dragKey;
                g_rows.erase(g_dragKey);
                g_grab += std::clamp(g_mouseY - g_pressY, -Px(5), Px(5));  // starts from where it is, without jumping
                g_dragY = Px(kHeader) + IndexOf(g_dragKey) * Px(kDevice);
                Run();
                return 0;
            }
            g_mouse = Local(lp);
            if (const bool over = OverBar(g_mouse); over != std::exchange(g_overBar, over)) SetTimer(h, kBarTimer, over ? 400 : 500, nullptr);
            SetHover(HitAt(g_mouse));
            return 0;
        case WM_GETOBJECT:
            return narration::Answer(h, wp, lp, Told());
        case kTell: {
            MSG more;
            while (PeekMessageW(&more, h, kTell, kTell, PM_REMOVE)) {}  // one for each drawing: once is enough
            if (g_open) narration::Changed(h, Told(), (int)g_page);
            return 0;
        }
        case kAct:
            for (const auto& id : std::exchange(g_asks, {}))
                if (FocusOn(id)) Activate();
            return 0;
        case WM_DESTROY:
            narration::Gone(h);
            break;
        case WM_MOUSEWHEEL: {
            UINT lines = 3;
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
            const double step = lines == WHEEL_PAGESCROLL ? g_zone.view : (double)lines * Px(kDevice / 3);  // by default, a device per notch
            if (g_open && !g_dragging && !g_pull) ScrollTo(g_scroll.to - GET_WHEEL_DELTA_WPARAM(wp) * step / WHEEL_DELTA);
            return 0;
        }
        case WM_TIMER:
            if (wp == kBarTimer) OpenBar(g_overBar || g_pull);
            if (wp == kCopiedTimer) {
                KillTimer(h, kCopiedTimer);
                g_copied = false;
                flyout::Repaint();
            }
            return 0;
        case WM_CAPTURECHANGED:
            if ((HWND)lp != h) Drop();
            return 0;
        case WM_MOUSELEAVE:
            g_tracking = false;
            if (std::exchange(g_overBar, false)) SetTimer(h, kBarTimer, 500, nullptr);
            SetHover(-1);
            return 0;
        case WM_LBUTTONDOWN: {
            const POINT p = Local(lp);
            const RECT panel{ 0, 0, Px(kWidth), (LONG)g_height.value };
            if (!PtInRect(&panel, p)) {  // on the shadow, which for the user is already outside
                flyout::Close();
                return 0;
            }
            if (OverBar(p)) {
                PressBar(p.y);
                return 0;
            }
            g_pressed = HitAt(p);
            g_keys = false;
            if (g_pressed >= 0) g_focusAt = g_pressed, g_focus = g_hits[g_pressed].id;  // the keyboard continues from here
            if (g_pressed >= 0 && g_hits[g_pressed].slide) {
                const auto slide = g_slide = g_hits[g_pressed].slide;
                g_slideX = p.x;
                SetCapture(h);
                slide(p.x);
                Redraw();
                Swell();
                return 0;
            }
            if (g_pressed >= 0 && !g_hits[g_pressed].drag.empty()) {
                g_dragKey = g_hits[g_pressed].drag;
                g_pressY = p.y;
                g_grab = p.y + Offset() - (Px(kHeader) + IndexOf(g_dragKey) * Px(kDevice));
                SetCapture(h);
            }
            if (g_pressed >= 0 && g_hits[g_pressed].spin) {
                Spin(g_hits[g_pressed].spin);
                if (!g_animating && !g_spins.empty()) {
                    Run();
                    return 0;
                }
            }
            Redraw();
            return 0;
        }
        case WM_LBUTTONUP: {
            if (g_dragging || g_slide || g_pull) {
                g_pressed = -1;
                g_hover = HitAt(Local(lp));
                Drop();
                Redraw();
                Swell();
                return 0;
            }
            Drop();  // it could be dragged, but it was only clicked
            const int hit = HitAt(Local(lp));
            const bool click = hit >= 0 && hit == g_pressed;
            g_pressed = -1;
            auto action = click ? g_hits[hit].action : std::function<void()>();  // the action may rebuild g_hits
            Redraw();
            if (action) action();
            return 0;
        }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

namespace flyout {

void Create(HINSTANCE inst) {
    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = APP_ID L"Flyout";
    RegisterClassExW(&wc);
    g_wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, T(L"Dispositivos", L"Devices"), WS_POPUP, 0, 0, 1, 1,
                            nullptr, nullptr, inst, nullptr);
    const BOOL still = TRUE;  // without the DWM animation, which would add up to ours
    DwmSetWindowAttribute(g_wnd, 3 /* TRANSITIONS_FORCEDISABLED */, &still, sizeof(still));
}

void Update(const std::vector<Item>& items, ULONGLONG readAt) {
    const std::vector<Item> before = std::exchange(g_items, items);
    g_readAt = readAt;
    if (g_open && (g_page == Page::Device || g_page == Page::DeviceAlerts) && !ShownDevice()) return Open(Page::Devices);  // it was switched off
    if (g_dragging) {  // the order being chosen prevails
        auto rank = [&](const Item& i) { return std::find_if(before.begin(), before.end(), [&](const Item& b) { return b.key == i.key; }) - before.begin(); };
        std::stable_sort(g_items.begin(), g_items.end(), [&](const Item& a, const Item& b) { return rank(a) < rank(b); });
        if (IndexOf(g_dragKey) < 0) Drop();
    }
    Relayout();
}

void UpdateOutputs(const std::vector<Output>& outputs, const std::wstring& input) {
    g_outputs = outputs;
    g_input = input;
    Relayout();
}

void UpdatePrinters(const std::vector<Printer>& found, bool partial) {
    std::vector<Printer> printers = found;
    if (partial)  // the ones in view stay until it is known whether they answer
        for (const Printer& old : g_printers)
            if (std::none_of(found.begin(), found.end(), [&](const Printer& p) { return p.queue == old.queue; })) printers.push_back(old);
    std::stable_sort(printers.begin(), printers.end(), [](const Printer& a, const Printer& b) { return a.standard > b.standard; });
    g_printers = printers;
    // It was switched off while being viewed.
    if (g_open && g_page == Page::Printer && !Shown()) return Open(printers.empty() ? Page::Devices : Page::Printers);
    if (g_open && g_page == Page::Printers && printers.empty()) return Open(Page::Devices);
    Relayout();
}

void UpdateNoise(const std::wstring& key, const noise::State& state) {
    if (state.modes) g_noise[key] = state;
    else g_noise.erase(key);
    if (g_page == Page::Device && key == g_device) Relayout();
}

void OpenUpdates() {
    g_beforeAbout = Page::Settings;
    Open(Page::About);
}

void OpenHere() {
    if (!g_content) return Open(Page::Devices);
    g_reopen = true;  // first it finishes leaving the other display
    g_next = Page::Devices;
    Close();
}

void OpenDevice(const std::wstring& key) {
    g_device = key;
    const Item* i = ShownDevice();
    if (i) app::AskNoise(key);
    Open(i ? Page::Device : Page::Devices);
}

void Open(Page page) {
    Drop();
    if (g_recording) StopRecording();
    if (page != g_page) {
        // On entering, the focus goes to the first control after the arrow; on going back, to where it was.
        const bool deeper = page > g_page;
        if (deeper) g_left[g_page] = g_focus;
        g_focus = deeper ? L"" : g_left[page];
        g_focusAt = deeper ? 1 : g_focus.empty() ? -1 : 0;
        if (deeper) g_scrolls[g_page] = g_scroll.value;
        g_scroll = {};
        g_scroll.value = g_scroll.to = deeper ? 0 : g_scrolls[page];
    }
    if (page != g_page) g_wipe = Wipe::No;
    g_page = page;
    g_hover = g_pressed = -1;
    if (g_open) return Relayout();
    g_open = true;
    if (narration::Reader()) g_keys = true;  // it goes with the keyboard: no first key press just to show where it is
    const bool fresh = !g_content;  // otherwise it was closing: it turns around
    if (fresh) {
        Place();
        g_acrylic.Capture(g_column);
        Tint();
        g_height.value = HeightPx();
        g_offset.value = g_height.value + Px(kMargin);
    }
    RenderContent();
    Aim(g_height, HeightPx(), fresh ? 0 : 200);
    if (fresh) {
        Step(g_height);
        Present();
        SetWindowPos(g_wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    SetForegroundWindow(g_wnd);
    strip::Repaint();
    app::Refresh();
    app::RefreshOutputs();
    app::RefreshPrinters();
    Aim(g_offset, 0, 265);
    Run();
}

void Close() {
    if (!g_open) return;
    Drop();
    if (g_recording) StopRecording();
    g_open = false;
    if (!g_reopen) g_scrolls.clear(), g_keys = false, g_focusAt = -1, g_focus.clear(), g_left.clear();
    g_closedAt = GetTickCount64();
    strip::Repaint();
    Aim(g_offset, g_height.value + Px(kMargin), 167, true);
    Run();
}

void Reopen() {
    if (!g_open) return;
    g_reopen = true;
    g_next = g_page;
    Close();
}

bool IsOpen() { return g_open; }
ULONGLONG ClosedAt() { return g_closedAt; }

void Repaint() {
    if (!g_content) return;
    Tint();
    Redraw();
}

}  // namespace flyout
