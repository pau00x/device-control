#include "history.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

#include "app.h"
#include "install.h"
#include "language.h"

namespace {

using history::Sample;
constexpr std::int64_t kKeep = 90 * 86400, kEvery = 600;

std::map<std::wstring, std::vector<Sample>> g_samples;
std::int64_t g_savedDay;

std::int64_t Now() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (std::int64_t)(((ULONGLONG)ft.dwHighDateTime << 32 | ft.dwLowDateTime) / 10000000 - 11644473600ULL);
}

std::string Line(const std::wstring& key, const Sample& s) {
    char name[512], line[600];
    if (!WideCharToMultiByte(CP_UTF8, 0, key.c_str(), -1, name, sizeof(name), nullptr, nullptr)) return {};
    snprintf(line, sizeof(line), "%s\t%lld\t%d\t%d\n", name, (long long)s.time, s.percent, s.power);
    return line;
}

bool Write(const std::wstring& path, const std::string& text, DWORD access, DWORD how) {
    HANDLE file = CreateFileW(path.c_str(), access, FILE_SHARE_READ, nullptr, how, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, text.data(), (DWORD)text.size(), &written, nullptr) && written == text.size();
    CloseHandle(file);
    return ok;
}

// Whole and without what has expired. To a separate file first, so it is not lost in a power cut.
void Save(std::int64_t now) {
    std::string text;
    for (auto it = g_samples.begin(); it != g_samples.end();) {
        auto& list = it->second;
        size_t old = 0;
        while (old < list.size() && list[old].time < now - kKeep) old++;
        list.erase(list.begin(), list.begin() + old);
        for (const Sample& s : list) text += Line(it->first, s);
        it = list.empty() ? g_samples.erase(it) : std::next(it);
    }
    const std::wstring path = install::HistoryPath(), temp = path + L".new";
    if (Write(temp, text, GENERIC_WRITE, CREATE_ALWAYS)) MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
    g_savedDay = now / 86400;
}

std::wstring Rounded(double value, int step) { return std::to_wstring((int)std::lround(value / step) * step); }

std::wstring Hours(double hours) {
    if (hours < 1.5) return T(L"1 h", L"1 h");
    return Rounded(hours, hours < 10 ? 1 : hours < 50 ? 5 : 10) + L" h";
}

// Days of use, at the pace of its owner: a mouse with 150 h left says little.
std::wstring Days(double days) { return Rounded(days, days < 10 ? 1 : days < 30 ? 5 : 10) + T(L" días", L" days"); }

bool InDays(const estimate::Result& r, double hours) { return r.perDay > 0 && hours >= 2 * r.perDay; }

}  // namespace

namespace history {

std::set<std::wstring> Known() {
    std::set<std::wstring> keys;
    for (const auto& [key, samples] : g_samples) keys.insert(key);
    return keys;
}

int Last(const std::wstring& key) {
    const auto found = g_samples.find(key);
    return found == g_samples.end() || found->second.empty() ? -1 : found->second.back().percent;
}

void Load() {
    const std::int64_t now = Now();
    HANDLE file = CreateFileW(install::HistoryPath().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    std::string text(std::min<DWORD>(GetFileSize(file, nullptr), 16 << 20), 0);
    DWORD read = 0;
    const bool whole = ReadFile(file, text.data(), (DWORD)text.size(), &read, nullptr);
    CloseHandle(file);
    if (!whole) return;  // saving now would leave the file empty
    text.resize(read);
    // Up to 1.15.2 the level of the G325 was worked out from its voltage: mixed with its own, it is of no use.
    const bool voltage = !settings::Get(L"OwnLevels", false);
    settings::Set(L"OwnLevels", true);
    for (size_t at = 0, end; (end = text.find('\n', at)) != std::string::npos; at = end + 1) {
        const std::string line = text.substr(at, end - at);
        const size_t tab = line.find('\t');
        long long time;
        int percent, power;
        if (tab == std::string::npos || !tab || sscanf(line.c_str() + tab, "\t%lld\t%d\t%d", &time, &percent, &power) != 3) continue;
        if (time < now - kKeep || time > now || percent < 0 || percent > 100) continue;
        wchar_t key[512]{};
        if (!MultiByteToWideChar(CP_UTF8, 0, line.c_str(), (int)tab, key, 511)) continue;
        if (voltage && !wcscmp(key, L"logi-centurion:0B21")) continue;
        auto& list = g_samples[key];
        if (list.empty() || list.back().time <= time) list.push_back({ time, percent, power != 0 });
    }
    Save(now);
}

void Clear() {
    g_samples.clear();
    DeleteFileW(install::HistoryPath().c_str());
}

void Record(const std::wstring& key, int percent, bool power) {
    const std::int64_t now = Now();
    auto& list = g_samples[key];
    while (!list.empty() && list.back().time > now) list.pop_back();  // the clock was set back
    if (!list.empty()) {
        const Sample& last = list.back();
        const std::int64_t apart = now - last.time;
        if (last.power == power && apart < (last.percent == percent ? kEvery : 55)) return;
    }
    list.push_back({ now, percent, power });
    if (g_savedDay != now / 86400) {
        CreateDirectoryW(install::DataFolder().c_str(), nullptr);
        Save(now);
    } else {
        Write(install::HistoryPath(), Line(key, list.back()), FILE_APPEND_DATA, OPEN_ALWAYS);
    }
}

estimate::Result Left(const std::wstring& key, int percent) {
    static const std::vector<Sample> none;
    const auto found = g_samples.find(key);
    const std::vector<Sample>& list = found == g_samples.end() ? none : found->second;
    // It goes through thousands of samples, and with a watched receiver it is asked every few seconds: nothing changes until the next one.
    struct Known { size_t count; std::int64_t first, last; int percent; estimate::Result result; };
    static std::map<std::wstring, Known> known;
    const std::int64_t first = list.empty() ? 0 : list.front().time, last = list.empty() ? 0 : list.back().time;
    const auto [at, fresh] = known.try_emplace(key);
    Known& k = at->second;
    if (fresh || k.count != list.size() || k.first != first || k.last != last || k.percent != percent) k = { list.size(), first, last, percent, estimate::Estimate(list, percent) };
    return k.result;
}

std::wstring LeftText(const estimate::Result& left) {
    if (left.hours < 0) return {};
    if (left.hours < 1) return T(L"Menos de 1 h de uso", L"Less than 1 h of use");
    if (!InDays(left, left.hours)) return (left.hours < 1.5 ? T(L"Cerca de ", L"About ") : T(L"Unas ", L"About ")) + Hours(left.hours) + T(L" de uso", L" of use");
    const double days = left.hours / left.perDay;
    return days >= 60 ? T(L"Más de 2 meses de uso", L"Over 2 months of use") : T(L"Unos ", L"About ") + Days(days) + T(L" de uso", L" of use");
}

std::wstring WaitText(const estimate::Result& left, int percent) {
    const int at = percent - (int)std::ceil(left.missing);
    if (left.missing <= 0) return T(L"Listo en menos de 1 h de uso", L"Ready in less than 1 h of use");
    if (at < 5) return T(L"Listo tras la próxima carga", L"Ready after the next charge");
    if (left.wait < 0) return T(L"Listo al bajar al ", L"Ready when it drops to ") + std::to_wstring(at) + T(L" %", L"%");
    if (InDays(left, left.wait)) return T(L"Listo en unos ", L"Ready in about ") + Days(left.wait / left.perDay);
    return T(L"Listo en ", L"Ready in ") + Hours(left.wait) + T(L" de uso", L" of use");
}

std::vector<int> Levels(const std::wstring& key, int hours, int bars) {
    std::vector<int> out(bars, -1);
    const auto found = g_samples.find(key);
    if (found == g_samples.end()) return out;
    const std::int64_t span = (std::int64_t)hours * 3600, start = Now() - span;
    for (const Sample& s : found->second)
        if (s.time > start) out[std::min<std::int64_t>(bars - 1, (s.time - start) * bars / span)] = s.percent;
    return out;
}

}  // namespace history
