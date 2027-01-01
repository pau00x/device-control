// Tests of the logic that needs neither Windows nor a device. Built with -DBUILD_TESTS=ON and run with ctest.
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <deque>

#include "coarse_level.h"
#include "estimate.h"
#include "noise_protocol.h"
#include "readings.h"
#include "voltage_charge.h"
#include "drivers/vgn_protocol.h"

namespace {

int g_checks, g_failures;

void Check(bool ok, const char* what, int line) {
    g_checks++;
    if (ok) return;
    g_failures++;
    std::printf("units.cpp:%d: failed: %s\n", line, what);
}
#define CHECK(what) Check((what), #what, __LINE__)

constexpr ULONGLONG kMinute = 60000;

// ---- time left ----------------------------------------------------------------------------------------------

// A reading every ten minutes, going down `step` points every `hours`.
std::vector<estimate::Sample> Falling(int from, int to, int step, double hours) {
    std::vector<estimate::Sample> out;
    std::int64_t time = 1700000000;
    for (int level = from; level >= to; level -= step)
        for (int n = 0; n < (int)std::lround(hours * 6); n++, time += 600) out.push_back({ time, level, false });
    return out;
}

void TimeLeft() {
    CHECK(estimate::Estimate({}, 50).hours < 0);

    const auto steady = estimate::Estimate(Falling(90, 60, 1, 1), 60);
    CHECK(std::fabs(steady.hours - 60) < 4);  // 1 % an hour

    const auto little = estimate::Estimate(Falling(90, 88, 1, 1), 88);
    CHECK(little.hours < 0 && little.missing > 0);

    CHECK(estimate::Step(Falling(95, 45, 10, 3)) == 10);
    const auto steps = estimate::Estimate(Falling(95, 5, 10, 3), 50);
    CHECK(std::fabs(steps.hours - 15) < 2);  // 10 % every 3 hours

    auto charged = Falling(90, 60, 1, 1);
    for (auto& s : charged) s.power = true;
    CHECK(estimate::Estimate(charged, 60).hours < 0);  // plugged in, it says nothing
}

// ---- readings -----------------------------------------------------------------------------------------------

DeviceStatus Reading(int percent, bool charging) {
    DeviceStatus s;
    s.key = s.name = L"Test";
    s.percent = percent;
    s.charging = charging;
    return s;
}

void Readings() {
    DeviceStatus s = Reading(50, false);
    CHECK(!readings::Rough(s));
    s.levelText = L"Low";
    CHECK(readings::Rough(s));
    s.levelText = L"~45%";
    CHECK(!readings::Rough(s));

    readings::Charge charge;
    DeviceStatus before = Reading(60, false), plugged = Reading(40, true), later = Reading(70, true);
    charge.Adjust(before, 0);
    charge.Adjust(plugged, kMinute);
    CHECK(plugged.percent == 60);  // a battery does not go down while charging
    charge.Adjust(later, 2 * kMinute);
    CHECK(later.percent == 70);
}

void Voltage() {
    voltage_charge::State st;
    using voltage_charge::Curve;
    CHECK(voltage_charge::Adjust(st, false, false, 20, 3700, Curve::None, kMinute) == 20);
    const int first = voltage_charge::Adjust(st, true, false, 85, 4000, Curve::None, 2 * kMinute);
    CHECK(first >= 20 && first <= 21);  // the leap of the cable does not show
    int last = first;
    for (int n = 3; n < 200; n++) {
        const int now = voltage_charge::Adjust(st, true, false, 85, 4000, Curve::None, n * kMinute);
        CHECK(now >= last && now <= 85);
        last = now;
    }
    CHECK(voltage_charge::Adjust(st, true, true, 90, 4200, Curve::None, 200 * kMinute) == 100);
    for (int mv = 3000; mv < 4400; mv += 7)
        for (bool topping : { false, true }) {
            const int percent = voltage_charge::ProXChargingPercent(mv, topping);
            CHECK(percent >= 0 && percent <= 100);
        }
}

void Controllers() {
    CHECK(!coarse_level::WgiHasRealBattery(0x045E, 0x028E));
    CHECK(coarse_level::WgiHasRealBattery(0x045E, 0x0B12));
    CHECK(!coarse_level::WgiHasRealBattery(0x3537, 0x1098));
    CHECK(coarse_level::IconLabel(L"Full") == L"F");
    CHECK(coarse_level::IconLabel(L"~45%").empty());
}

// The report id 0 that comes first is not the level, and neither is the status of the receiver.
void VgnKeyboards() {
    const auto percent = [](std::vector<uint8_t> reply) {
        reply.resize(65);
        const auto r = Vgn::DecodeRongyuan(reply.data(), reply.size(), 0);
        return r.answered ? r.percent : -1;
    };
    CHECK(percent({ 0, 130, 76 }) == 76);
    CHECK(percent({ 130, 76 }) == 76);
    CHECK(percent({ 0, 76 }) == 76);
    CHECK(percent({}) == -1);
    CHECK(percent({ 0, 1, 76, 0, 0, 1, 1 }) == -1);
}

// ---- noise control ------------------------------------------------------------------------------------------

// Headphones that give the answers it is told to, one for each thing they are sent.
struct Script : noise::Link {
    std::deque<noise::Bytes> answers;
    std::vector<noise::Bytes> sent;
    noise::Bytes waiting;
    bool Send(const noise::Bytes& data) override {
        sent.push_back(data);
        if (!answers.empty()) waiting = answers.front(), answers.pop_front();
        return true;
    }
    bool Receive(noise::Bytes& data, int) override {
        if (waiting.empty()) return false;
        data.insert(data.end(), waiting.begin(), waiting.end());
        waiting.clear();
        return true;
    }
};

void Noise() {
    using namespace noise;
    State state;
    int strength = 0;

    // QC45: asked for its profile, it is in quiet and has to go to aware.
    {
        Script link;
        link.answers = { {}, { 0x1F, 0x03, 0x03, 0x01, 0x00 }, {}, { 0x1F, 0x03, 0x03, 0x01, 0x01 } };
        Bose bose(false);
        CHECK(Talk(bose, link, Transparency, state, strength) == Outcome::Done);
        CHECK(state.mode == Transparency && !(state.modes & Off));
        CHECK(link.sent.size() == 4 && link.sent[2] == (Bytes{ 0x1F, 0x03, 0x05, 0x02, 0x01, 0x00 }));
    }
    // Only read, nothing else is sent.
    {
        Script link;
        link.answers = { { 0xDD, 0xEE, 0xFF, 4, 0, 4, 0, 0, 0, 0xD1 } };
        Ugreen ugreen;
        CHECK(Talk(ugreen, link, None, state, strength) == Outcome::Done);
        CHECK(state.mode == Cancelling && strength == 0xD0 && link.sent.size() == 1);
    }
    // A mode it does not have is never asked for.
    {
        Script link;
        link.answers = { { 0x09, 0x04, 0x01, 0xC8, 0x13, 0xBE, 0x01, 0x04 } };
        Jabra jabra;
        CHECK(Talk(jabra, link, Transparency, state, strength) == Outcome::Failed);
        CHECK(link.sent.size() == 1);
    }
    // Cut short, or nonsense: no mode.
    for (const Bytes& broken : { Bytes{ 0xDD, 0xEE, 0xFF, 4, 0, 4, 0, 0 }, Bytes(300, 0xFF), Bytes(300, 0xAA), Bytes(300, 0x01) }) {
        Script link;
        link.answers = { broken };
        Ugreen ugreen;
        CHECK(Talk(ugreen, link, None, state, strength) == Outcome::Failed);
    }
    CHECK(FamilyOf(L"WH-1000XM5").make);
    CHECK(!FamilyOf(L"Some speaker").make);
}

}  // namespace

int main() {
    TimeLeft();
    Readings();
    Voltage();
    Controllers();
    VgnKeyboards();
    Noise();
    std::printf("%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
