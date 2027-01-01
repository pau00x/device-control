#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <vector>

// How long a battery will last, from the levels it has been giving. Pure logic: no Windows calls and no clock of its own.
namespace estimate {

struct Sample {
    std::int64_t time;  // seconds since 1970
    int percent;
    bool power;  // plugged in
};

constexpr std::int64_t kTogether = 900;  // samples less than this apart: it was still on

struct Result {
    double hours = -1;   // of use left; -1 while there is not enough to tell
    double perDay = 0;   // hours it is used on the days it is used; 0 if there are too few days to know
    double missing = 0;  // points it still has to go down before there is an estimate
    double wait = -1;    // hours of use that will take; -1 if not even that can be told
};

// What it goes down at a time: 1 on most, but some only know steps of 5, 10 or 25.
inline int Step(const std::vector<Sample>& list) {
    std::vector<int> falls;
    for (size_t i = 1; i < list.size(); i++)
        if (!list[i - 1].power && !list[i].power && list[i].percent < list[i - 1].percent) falls.push_back(list[i - 1].percent - list[i].percent);
    if (falls.empty()) return 1;
    const auto middle = falls.begin() + (falls.size() - 1) / 2;
    std::nth_element(falls.begin(), middle, falls.end());
    return *middle;
}

inline Result Estimate(const std::vector<Sample>& list, int percent) {
    const int step = Step(list);
    // An error of one step has to matter little, and what one charge has shown is still good for the next one.
    const double need = std::max(10, 3 * step), plenty = 4 * need;
    // Some readings tremble: the middle one of each five does not.
    std::vector<int> level(list.size());
    for (size_t i = 0; i < list.size(); i++) {
        level[i] = list[i].percent;
        if (i < 2 || i + 2 >= list.size() || step > 2) continue;
        int around[5];
        for (int n = 0; n < 5; n++) around[n] = list[i + n - 2].percent;
        std::nth_element(around, around + 2, around + 5);
        level[i] = around[2];
    }
    double hours = 0, drop = 0, all = 0, held = 0;
    int later = 0;  // the fall that ended the stretch being measured
    std::set<std::int64_t> days;
    for (size_t i = list.size(); i-- > 1;) {
        const Sample &a = list[i - 1], &b = list[i];
        const std::int64_t apart = b.time - a.time;
        const bool on = apart <= kTogether;
        if (on) all += apart / 3600.0, days.insert(b.time / 86400);
        if (drop >= plenty) continue;  // the latest is what counts
        const int fell = level[i - 1] - level[i];
        // A leap is the device putting its own reading right, or a charge while nobody was looking: neither is use.
        const bool leap = std::abs(fell) > 2 * step;
        if (step < 5) {
            if (a.power || b.power || a.percent >= 100) continue;  // charging, or full: many stay at 100 for hours
            if (on) hours += apart / 3600.0;
            if (!leap) drop += fell;
            continue;
        }
        // With big steps only the time from one fall to the next says something.
        if (a.power || b.power || leap || fell < 0) { later = 0, held = 0; continue; }
        if (fell > 0) {
            if (later) hours += held, drop += later;
            later = a.percent < 100 ? fell : 0, held = 0;
            if (a.percent >= 100) continue;
        }
        if (on) held += apart / 3600.0;
    }
    Result r;
    if (days.size() >= 3) r.perDay = all / days.size();
    const double rate = hours > 0 ? drop / hours : 0;
    if (drop >= need && hours >= 1) {
        r.hours = percent / rate;
        return r;
    }
    r.missing = std::max(0.0, need - drop);
    if (drop >= 3 * step && hours >= 1) r.wait = r.missing / rate;
    return r;
}

}  // namespace estimate
