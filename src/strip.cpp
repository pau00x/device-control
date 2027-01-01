// Transparent strip inside the taskbar, to the left of the notification area. Each display with a taskbar has its own.
// The way it hooks into Shell_TrayWnd follows BatteryHub's (GPLv3).
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <uiautomationclient.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <thread>
#include <utility>

#include "acrylic.h"
#include "app.h"
#include "canvas.h"
#include "language.h"
#include "narration.h"

namespace {

constexpr const wchar_t* kClass = APP_ID L"Strip";
constexpr const wchar_t* kXamlBridge = L"Windows.UI.Composition.DesktopWindowContentBridge";

constexpr UINT kClock = WM_APP + 1, kPress = WM_APP + 2;
constexpr int kUnknown = -1;

struct Strip {
    HWND wnd, taskbar;
    bool first;            // the one of the main display, with the notification area
    SIZE size;
    double glow;           // 0..1: how visible the highlight is
    ULONGLONG glowAt;
    bool hover, pressed, wasOpen, beforeXaml, floating;
    int clock = kUnknown;  // on the other displays, where what is at the right end starts
    int wide;              // of the taskbar, when that was asked
    ULONGLONG askedAt;
    std::wstring told;  // its text
};

std::vector<std::unique_ptr<Strip>> g_strips;
Strip* g_anchor;  // the one the panel opens next to; null, the first
std::vector<Item> g_items;
HWND g_tip;
Strip* g_tipOf;
bool g_tipLeaving;
ULONGLONG g_tipAt;  // when the fade started
std::vector<std::wstring> g_tipText;
constexpr UINT_PTR kGlowTimer = 1, kTipTimer = 2, kTipFadeTimer = 3;

Strip* Of(HWND h) {
    for (auto& s : g_strips)
        if (h && s->wnd == h) return s.get();
    return nullptr;
}

Strip* Anchor() { return g_anchor ? g_anchor : g_strips.empty() ? nullptr : g_strips[0].get(); }
bool Lit(const Strip& s) { return s.hover || (flyout::IsOpen() && Anchor() == &s); }

HWND FindTaskbar() {
    for (HWND t = FindWindowExW(nullptr, nullptr, L"Shell_TrayWnd", nullptr); t; t = FindWindowExW(nullptr, t, L"Shell_TrayWnd", nullptr))
        if (FindWindowExW(t, nullptr, L"TrayNotifyWnd", nullptr)) return t;
    return nullptr;
}

void Paint(Strip& s) {
    if (!s.wnd) return;
    RECT bar;
    GetClientRect(s.taskbar, &bar);
    const int dpi = GetDpiForWindow(s.taskbar);
    auto px = [&](int v) { return MulDiv(v, dpi, 96); };
    const bool numbers = strip::Shows() == Level::Percent, bars = strip::Shows() == Level::Bar;
    const int pad = px(8), icon = px(16), gap = px(4), between = px(12), arrow = px(3);

    std::vector<const Item*> shown;
    for (const auto& i : g_items)
        if (!i.hidden && !i.value.empty()) shown.push_back(&i);

    // The icon stands out and the number goes with it: smaller and softer, and its % even more so.
    auto number = [](const Item& i) { return i.percent >= 0 ? std::to_wstring(i.percent) : i.value; };
    const int sign = Canvas::Measure(L"%", Font::Mark, dpi) + px(1);
    std::vector<int> widths;
    int width = 2 * pad;
    for (auto* i : shown) {
        int w = icon + ((numbers || bars) && i->charging ? arrow : 0);
        // Fixed width per number of digits: the strip does not jump when the value changes.
        if (numbers) w += gap + Canvas::Measure(number(*i), Font::Key, dpi) + (i->percent >= 0 ? sign : 0);
        widths.push_back(w);
        width += w + (widths.size() > 1 ? between : 0);
    }
    if (shown.empty()) width += icon;

    Theme t = TaskbarTheme();
    Canvas c(width, bar.bottom, dpi);
    c.Clear({ 0, 0, 0, 1 });  // almost invisible, but it receives clicks
    const int inset = std::max(0L, (bar.bottom - px(40)) / 2);
    // Like the system buttons: highlighted on hover and while its panel is open.
    if (t.contrast) {
        if (Lit(s)) {  // an outline and no fill, measured on the system buttons
            c.Stroke({ 0, inset, width, bar.bottom - inset }, 4, { 0, 0, 0, 0 }, t.accent);
            t.text = t.secondary = t.disabled = t.accent;
        }
    } else if (s.glow > 0) {
        const RECT box{ 0, inset, width, bar.bottom - inset };
        auto faded = [&](Color color) { color.a = (BYTE)(color.a * s.glow); return color; };
        const RECT inner{ box.left + 1, box.top + 1, box.right - 1, box.bottom - 1 };
        c.RoundRect(inner, 3, faded(s.pressed ? t.subtlePressed : t.subtleHover));
    }
    // Measured on the taskbar buttons: the edge switches on and off at once; only the fill fades.
    if (Lit(s) && !t.contrast) c.Edge({ 0, inset, width, bar.bottom - inset }, 4, t.edge, t.edgeRest, !t.dark);

    const Color text = s.pressed ? t.secondary : t.text;
    int x = pad;
    if (shown.empty()) c.Icon(0xE961 /* keyboard and mouse */, { x, 0, x + icon, bar.bottom }, text);
    for (size_t n = 0; n < shown.size(); n++) {
        const Item& i = *shown[n];
        const Color color = i.dim ? t.disabled : text;
        c.Icon(Glyph(i.kind, i.bluetooth), { x, 0, x + icon, bar.bottom }, color);
        if (bars && i.percent >= 0) {  // the ones that only say "Low" or "High" are not enough for a bar
            const int top = bar.bottom / 2 + px(11), high = px(2);
            Color rest = color;
            rest.a = (BYTE)(rest.a * 3 / 10);
            c.RoundRect({ x, top, x + icon, top + high }, 2, rest);
            if (i.percent > 0) c.RoundRect({ x, top, x + std::max(px(2), MulDiv(icon, std::min(i.percent, 100), 100)), top + high }, 2, color);
        }
        int at = x + icon;
        if ((numbers || bars) && i.charging) {  // charging: a small arrow pointing up, by the corner of the icon
            const int tip = at + px(1) + arrow - 1, top = bar.bottom / 2 - px(10);
            for (int row = 0; row < arrow; row++) c.RoundRect({ tip - row, top + row, tip + row + 1, top + row + 1 }, 0, color);
            at += arrow;
        }
        if (numbers) {
            const int end = x + widths[n], cut = end - (i.percent >= 0 ? sign : 0);
            Color soft = color, faint = color;
            if (!t.contrast) soft.a = (BYTE)(soft.a * (i.dim ? 90 : 85) / 100), faint.a = (BYTE)(faint.a * (i.dim ? 70 : 60) / 100);
            c.Text(number(i), Font::Key, { at + gap, 0, cut + px(3), bar.bottom }, soft);
            if (i.percent >= 0) c.Text(L"%", Font::Mark, { cut, px(1), end + px(2), bar.bottom + px(1) }, faint);
        }
        x += widths[n] + between;
    }

    g_tipText.clear();
    for (auto* i : shown) g_tipText.push_back(i->name + L": " + i->value + (i->charging ? T(L" (cargando)", L" (charging)") : L""));
    if (g_tipText.empty()) g_tipText.push_back(T(L"Dispositivos", L"Devices"));
    std::wstring summary = T(L"Batería de dispositivos", L"Device battery");
    for (auto* i : shown) summary += L"; " + i->name + L" " + i->value;
    if (summary != s.told) SetWindowTextW(s.wnd, (s.told = summary).c_str());  // for screen readers, which hear of every change

    s.size = { width, bar.bottom };
    POINT from{};
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(s.wnd, nullptr, nullptr, &s.size, c.dc(), &from, 0, &blend, ULW_ALPHA);
}

// 83 ms fade, the one the taskbar buttons use.
void Glow(Strip& s) {
    s.glowAt = GetTickCount64();
    SetTimer(s.wnd, kGlowTimer, USER_TIMER_MINIMUM, nullptr);
}

void StepGlow(Strip& s) {
    const double target = Lit(s) ? 1 : 0;
    const ULONGLONG now = GetTickCount64();
    const double step = (now - s.glowAt) / 83.0;
    s.glowAt = now;
    s.glow = target > s.glow ? std::min(target, s.glow + step) : std::max(target, s.glow - step);
    if (s.glow == target) KillTimer(s.wnd, kGlowTimer);
    Paint(s);
}

void HideTip() {
    if (g_tipOf) KillTimer(g_tipOf->wnd, kTipTimer), KillTimer(g_tipOf->wnd, kTipFadeTimer);
    g_tipOf = nullptr;
    if (g_tip) DestroyWindow(std::exchange(g_tip, nullptr));
}

// Linear 167 ms fade, the one of the Windows tooltips. On leaving, from wherever it was.
void FadeTip() {
    const double t = std::min(1.0, (GetTickCount64() - g_tipAt) / 167.0);
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, (BYTE)std::lround(255 * (g_tipLeaving ? 1 - t : t)), AC_SRC_ALPHA };
    if (g_tip) UpdateLayeredWindow(g_tip, nullptr, nullptr, nullptr, nullptr, nullptr, 0, &blend, ULW_ALPHA);
    if (t < 1) return;
    if (g_tipLeaving) HideTip();
    else KillTimer(g_tipOf->wnd, kTipFadeTimer);
}

void LeaveTip(Strip& s) {
    KillTimer(s.wnd, kTipTimer);
    if (!g_tip || g_tipLeaving || g_tipOf != &s) return;
    const ULONGLONG now = GetTickCount64(), shown = std::min<ULONGLONG>(167, now - g_tipAt);
    g_tipLeaving = true;
    g_tipAt = now - (167 - shown);
    SetTimer(s.wnd, kTipFadeTimer, USER_TIMER_MINIMUM, nullptr);
}

// Tooltip like those of the other icons, centred above the taskbar. Measured on the Wi-Fi one: acrylic, black outer
// border, short shadow and 12 px to the taskbar.
void ShowTip(Strip& s) {
    HideTip();
    if (!s.hover || flyout::IsOpen()) return;
    const int dpi = GetDpiForWindow(s.taskbar);
    auto px = [&](int v) { return MulDiv(v, dpi, 96); };
    const Theme t = TaskbarTheme();
    const int line = px(16), halo = px(14), gap = px(12);
    int text = 0;
    for (auto& l : g_tipText) text = std::max(text, Canvas::Measure(l, Font::Caption, dpi) + px(1));
    const int w = text + 2 * px(9), tall = line * (int)g_tipText.size() + px(14);

    RECT at, bar;
    GetWindowRect(s.wnd, &at);
    GetWindowRect(s.taskbar, &bar);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(s.wnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    const int x = std::clamp<int>((at.left + at.right - w) / 2, mi.rcWork.left + gap, mi.rcWork.right - gap - w), y = bar.top - gap - 1 - tall;

    Acrylic back;
    back.Capture({ x, y, x + w, y + tall });
    if (t.contrast) back.Fill(0xFF000000 | t.window.r << 16 | t.window.g << 8 | t.window.b);
    else back.Tint(t.dark ? Acrylic::Recipe{ 48, 0.95f, 0.24f, 38, 38 } : Acrylic::Recipe{ 249, 0.85f, 0, 249, 249 });
    Canvas content(w, tall, dpi), c(w + 2 * halo, tall + 2 * halo, dpi);
    for (int n = 0; n < (int)g_tipText.size(); n++)
        content.Text(g_tipText[n], Font::Caption, { px(9), px(6) + n * line, w, px(6) + (n + 1) * line }, t.text);
    const RECT outer{ halo - 1, halo - 1, halo + w + 1, halo + tall + 1 };
    RECT below = outer;
    OffsetRect(&below, 0, px(4));
    if (!t.contrast) c.Shadow(below, 5, 4, { 0, 0, 0, (BYTE)(t.dark ? 46 : 28) });
    c.Stroke(outer, 5, { 0, 0, 0, 0 }, t.contrast ? t.text : Color{ 0, 0, 0, (BYTE)(t.dark ? 51 : 22) });
    c.Panel(content, halo, halo, tall, 0, back.pixels(), tall, 0, 4, { 0, 0, 0, 0 });

    g_tip = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"Static", L"", WS_POPUP, 0, 0,
                            1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_tip) return;
    g_tipOf = &s;
    POINT to{ x - halo, y - halo }, from{};
    SIZE size{ c.width(), std::min<int>(c.height(), bar.top - to.y) };
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETTOOLTIPFADE, 0, &animate, 0);
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, (BYTE)(animate ? 0 : 255), AC_SRC_ALPHA };
    UpdateLayeredWindow(g_tip, nullptr, &to, &size, c.dc(), &from, 0, &blend, ULW_ALPHA);
    ShowWindow(g_tip, SW_SHOWNOACTIVATE);
    g_tipLeaving = false;
    g_tipAt = GetTickCount64() - (animate ? 0 : 167);
    SetTimer(s.wnd, kTipFadeTimer, USER_TIMER_MINIMUM, nullptr);
}

bool Covered(const Strip& s) {
    for (HWND above = GetWindow(s.wnd, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV))
        if (GetWindowThreadProcessId(above, nullptr) != GetCurrentThreadId()) return true;
    return false;
}

// The taskbars of the other displays have no window for the clock: where it starts can only be known through accessibility.
// Apart from the interface thread, because it asks Explorer and waits for the answer. 0 if there is nothing at that end.
int ClockLeft(HWND taskbar) {
    int left = 0;
    HWND content = FindWindowExW(taskbar, nullptr, kXamlBridge, nullptr);
    IUIAutomation* automation = nullptr;
    if (!content || FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&automation)))) return left;
    IUIAutomationElement* root = nullptr;
    IUIAutomationCondition* buttons = nullptr;
    IUIAutomationCacheRequest* wanted = nullptr;
    IUIAutomationElementArray* found = nullptr;
    VARIANT kind{};
    kind.vt = VT_I4, kind.lVal = UIA_ButtonControlTypeId;
    if (SUCCEEDED(automation->ElementFromHandle(content, &root)) && root &&
        SUCCEEDED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, kind, &buttons)) &&
        SUCCEEDED(automation->CreateCacheRequest(&wanted)) && SUCCEEDED(wanted->AddProperty(UIA_ClassNamePropertyId)) &&
        SUCCEEDED(wanted->AddProperty(UIA_BoundingRectanglePropertyId)) &&
        SUCCEEDED(root->FindAllBuildCache(TreeScope_Descendants, buttons, wanted, &found)) && found) {
        RECT bar;
        GetWindowRect(taskbar, &bar);
        int count = 0;
        found->get_Length(&count);
        for (int n = 0; n < count; n++) {
            IUIAutomationElement* button = nullptr;
            BSTR name = nullptr;
            RECT r{};
            if (FAILED(found->GetElement(n, &button))) continue;
            if (SUCCEEDED(button->get_CachedClassName(&name)) && name && !wcsncmp(name, L"SystemTray.", 11) &&
                SUCCEEDED(button->get_CachedBoundingRectangle(&r)) && r.right > r.left)
                left = left ? std::min<int>(left, r.left - bar.left) : r.left - bar.left;
            SysFreeString(name);
            button->Release();
        }
    }
    for (IUnknown* each : { (IUnknown*)found, (IUnknown*)wanted, (IUnknown*)buttons, (IUnknown*)root, (IUnknown*)automation })
        if (each) each->Release();
    return left;
}

void AskClock(Strip& s, int wide) {
    s.askedAt = GetTickCount64();
    s.wide = wide;
    std::thread([wnd = s.wnd, taskbar = s.taskbar] {
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return;
        const int left = ClockLeft(taskbar);
        CoUninitialize();
        PostMessageW(wnd, kClock, (WPARAM)left, 0);
    }).detach();
}

void Place(Strip& s) {
    RECT bar, tb, now;
    if (!GetClientRect(s.taskbar, &bar) || !GetWindowRect(s.taskbar, &tb)) return;
    const int edge = MulDiv(12, GetDpiForWindow(s.taskbar), 96);  // on the left, aligned with the panel
    int left = edge;
    if (strip::Where() != Side::Left) {
        int end = 0;  // where the notification area starts, or only the clock
        if (s.first) {
            RECT tr;
            HWND tray = FindWindowExW(s.taskbar, nullptr, L"TrayNotifyWnd", nullptr);
            if (!tray || !GetWindowRect(tray, &tr)) return;
            end = tr.left - tb.left;
        } else {
            // It is as wide as the date: it changes little, and only with the minute.
            if (!s.askedAt || s.wide != bar.right || GetTickCount64() - s.askedAt > 60000) AskClock(s, bar.right);
            if (s.clock == kUnknown) return;  // it appears once it knows where
            end = s.clock ? s.clock : bar.right - edge;
        }
        left = std::max(0L, end - s.size.cx - 2);
    }
    if (bar.bottom != s.size.cy) Paint(s);
    if (s.floating) {
        // Above the taskbar instead of inside: it must not show over something in full screen.
        QUERY_USER_NOTIFICATION_STATE state{};
        SHQueryUserNotificationState(&state);
        const bool full = state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE;
        SetWindowPos(s.wnd, HWND_TOPMOST, tb.left + left, tb.top, s.size.cx, s.size.cy,
                     SWP_NOACTIVATE | (full || !IsWindowVisible(s.taskbar) ? SWP_HIDEWINDOW : SWP_SHOWWINDOW));
        return;
    }
    GetWindowRect(s.wnd, &now);
    MapWindowPoints(nullptr, s.taskbar, (POINT*)&now, 2);
    if (now.left == left && now.right - now.left == s.size.cx && IsWindowVisible(s.wnd) && !Covered(s)) return;
    SetWindowPos(s.wnd, HWND_TOP, left, 0, s.size.cx, s.size.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void Press(Strip& s) {
    const bool moved = Anchor() != &s;
    g_anchor = &s;
    if (s.wasOpen) flyout::Close();
    else if (moved) flyout::OpenHere();
    else flyout::Open(flyout::Page::Devices);
}

// For screen readers it is a button, whose name is the text of the window.
const narration::Source& Told() {
    static const narration::Source source{
        [](HWND h) {
            wchar_t text[1024] = {};
            GetWindowTextW(h, text, 1024);
            return std::wstring(text);
        },
        [](HWND h) { PostMessageW(h, kPress, 0, 0); },
    };
    return source;
}

LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Strip* const found = Of(h);
    if (!found) return DefWindowProcW(h, msg, wp, lp);  // the window of a failed attempt to enter the taskbar
    Strip& s = *found;
    switch (msg) {
        case WM_MOUSEMOVE:
            if (!s.hover) {
                s.hover = true;
                TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, h, 0 };
                TrackMouseEvent(&track);
                Paint(s);
                Glow(s);
                SetTimer(h, kTipTimer, GetDoubleClickTime(), nullptr);
            }
            return 0;
        case WM_MOUSELEAVE:
            s.hover = s.pressed = false;
            LeaveTip(s);
            Paint(s);
            Glow(s);
            return 0;
        case WM_TIMER:
            if (wp == kGlowTimer) StepGlow(s);
            if (wp == kTipFadeTimer) FadeTip();
            if (wp == kTipTimer) {
                KillTimer(h, wp);
                ShowTip(s);
            }
            return 0;
        case kClock:
            s.clock = (int)wp;
            Place(s);
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_LBUTTONDOWN:
            // This same click may have already closed the panel by taking its focus: then it is not reopened.
            s.wasOpen = Anchor() == &s && (flyout::IsOpen() || GetTickCount64() - flyout::ClosedAt() < 300);
            s.pressed = true;
            HideTip();
            Paint(s);
            return 0;
        case WM_LBUTTONUP: {
            if (!s.pressed) return 0;
            s.pressed = false;
            Paint(s);
            Press(s);
            return 0;
        }
        case WM_RBUTTONUP: {
            HideTip();
            g_anchor = &s;
            POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ClientToScreen(h, &p);
            app::ShowMenu(p);
            return 0;
        }
        case WM_GETOBJECT:
            return narration::Answer(h, wp, lp, Told());
        case kPress:
            s.wasOpen = Anchor() == &s && flyout::IsOpen();
            Press(s);
            return 0;
        case WM_DESTROY:
            narration::Gone(h);
            break;
        case WM_NCDESTROY:
            if (g_tipOf == &s) HideTip();
            s.wnd = nullptr;
            break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

HWND CreateInside(HWND taskbar) {
    return CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE, kClass, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 1, 1, taskbar, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
}

void Remove(Strip& s) {
    if (s.wnd) DestroyWindow(s.wnd);
    if (g_anchor == &s) g_anchor = nullptr;
}

}  // namespace

namespace strip {

const wchar_t* LeftTaken() {
    auto on = [](const wchar_t* name) {
        DWORD value = 1, size = sizeof(value);
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced", name, RRF_RT_REG_DWORD, nullptr, &value, &size);
        return value != 0;
    };
    if (!on(L"TaskbarAl")) return T(L"Ocupada por Inicio", L"Taken by Start");
    if (on(L"TaskbarDa")) return T(L"Ocupada por los widgets", L"Taken by the widgets");
    return nullptr;
}

// It used to be possible only to remove the percentage.
Level Shows() { return (Level)std::clamp(settings::Number(L"BarLevel", settings::Get(L"ShowPercent", true)), 0, 2); }

Side Where() { return settings::Number(L"BarSide", 0) == (int)Side::Left && !LeftTaken() ? Side::Left : Side::Right; }

bool Several() { return FindWindowExW(nullptr, nullptr, L"Shell_SecondaryTrayWnd", nullptr); }

void Tick() {
    std::vector<HWND> taskbars;
    if (HWND main = FindTaskbar()) taskbars.push_back(main);
    for (HWND t = nullptr; !taskbars.empty() && settings::Get(L"AllBars", true) && (t = FindWindowExW(nullptr, t, L"Shell_SecondaryTrayWnd", nullptr));)
        taskbars.push_back(t);
    const auto gone = std::remove_if(g_strips.begin(), g_strips.end(), [&](const std::unique_ptr<Strip>& s) {
        // At sign-in the taskbar may not have its content yet, which would later end up on top.
        const bool stays = s->wnd && std::find(taskbars.begin(), taskbars.end(), s->taskbar) != taskbars.end() &&
                           !(s->beforeXaml && FindWindowExW(s->taskbar, nullptr, kXamlBridge, nullptr));
        if (!stays) Remove(*s);
        return !stays;
    });
    g_strips.erase(gone, g_strips.end());
    for (size_t n = 0; n < taskbars.size(); n++) {
        const HWND taskbar = taskbars[n];
        const auto at = std::find_if(g_strips.begin(), g_strips.end(), [&](const std::unique_ptr<Strip>& s) { return s->taskbar == taskbar; });
        if (at != g_strips.end()) {
            Strip& s = **at;
            // After opening Search or Start, the taskbar rejects new windows (access denied) until it is used again.
            // Meanwhile the strip floats above it, in the same place, and goes in as soon as it is allowed.
            if (s.floating)
                if (HWND inside = CreateInside(taskbar)) {
                    DestroyWindow(s.wnd);  // still its own: that is how it hides its tooltip and tells the screen readers
                    s.wnd = inside;
                    s.told.clear();
                    s.glow = 0;
                    s.floating = s.hover = s.pressed = false;
                    Paint(s);
                }
            Place(s);
            continue;
        }
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
        auto s = std::make_unique<Strip>();
        s->taskbar = taskbar;
        s->first = n == 0;
        s->beforeXaml = !FindWindowExW(taskbar, nullptr, kXamlBridge, nullptr);
        s->wnd = CreateInside(taskbar);
        s->floating = !s->wnd;
        if (s->floating)
            s->wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kClass, L"", WS_POPUP, 0, 0, 1, 1,
                                     nullptr, nullptr, wc.hInstance, nullptr);
        if (!s->wnd) continue;
        // The first one goes in front: it is the one the panel opens next to when nobody has clicked on any.
        Strip& added = **g_strips.insert(n == 0 ? g_strips.begin() : g_strips.end(), std::move(s));
        Paint(added);
        Place(added);
    }
}

void Update(const std::vector<Item>& items) {
    // With a watched receiver there is a reading every few seconds, almost always the same one.
    const bool same = std::equal(items.begin(), items.end(), g_items.begin(), g_items.end(), [](const Item& a, const Item& b) {
        return a.key == b.key && a.name == b.name && a.value == b.value && a.kind == b.kind && a.bluetooth == b.bluetooth && a.percent == b.percent &&
               a.charging == b.charging && a.dim == b.dim && a.hidden == b.hidden;
    });
    g_items = items;
    if (!same) Repaint();
}

void Repaint() {
    for (auto& s : g_strips) {
        if (!s->wnd) continue;
        if (s->glow != (Lit(*s) ? 1 : 0)) Glow(*s);
        Paint(*s);
        Place(*s);
    }
}

void Destroy() {
    for (auto& s : g_strips) Remove(*s);
    g_strips.clear();
}

void UseMain() {
    if (!flyout::IsOpen()) g_anchor = nullptr;
}

bool ScreenRect(RECT& out) { return Anchor() && Anchor()->wnd && GetWindowRect(Anchor()->wnd, &out); }

int Dpi() { return Anchor() ? GetDpiForWindow(Anchor()->taskbar) : GetDpiForSystem(); }

}  // namespace strip
