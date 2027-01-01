#pragma once
#include <cwctype>
#include <map>
#include <string>

#include "devices.h"
#include "voltage_charge.h"

// What is put right in a reading before it reaches the interface, the history and the alerts. Pure logic: no Windows
// calls and no clock of its own.
namespace readings {

// "Low", "Medium"... the device only knows a few steps, and its percentage is a filler for them. An estimate such as
// "~45%" does carry a number.
inline bool Rough(const DeviceStatus& s) {
    if (s.levelText.empty()) return false;
    for (wchar_t c : s.levelText)
        if (c >= L'0' && c <= L'9') return false;
    return true;
}

// With the cable in, some devices give a level that is not the one they have: the ones that work it out from the voltage
// read far too high, and others start their estimate again and read too low for a while.
class Charge {
    struct Idle { int percent; ULONGLONG at; };
    std::map<std::wstring, Idle> idle_;
    std::map<std::wstring, voltage_charge::State> voltage_;

public:
    // By name and not by key, which changes when a device goes from its receiver to its cable.
    void Adjust(DeviceStatus& s, ULONGLONG now) {
        if (!_wcsicmp(s.levelText.c_str(), L"charging")) s.levelText.clear();  // that is a state, not a level
        if (s.percent < 0 || s.asleep || !s.connected || s.name.empty() || s.rawReportPolicy || Rough(s) || s.batteryBand != BatteryBand::Unreported) return;
        if (s.percentFromVoltage) {
            s.percent = voltage_charge::Adjust(voltage_[s.name], s.charging, s.full, s.percent, s.millivolts, (voltage_charge::Curve)s.chargeCurve, now);
            return;
        }
        if (!s.OnExternalPower()) { idle_[s.name] = { s.percent, now }; return; }
        const auto before = idle_.find(s.name);
        if (before == idle_.end() || now - before->second.at > 12ull * 3600 * 1000) return;
        if (s.percent < before->second.percent) s.percent = before->second.percent;  // a battery does not go down while charging
        else idle_.erase(before);
    }
};

}  // namespace readings
