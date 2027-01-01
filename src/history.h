#pragma once
#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "estimate.h"

// What each battery has been reading over the last 90 days, in a text file on this PC.
namespace history {

using estimate::Sample;

void Load();
void Clear();  // forgets everything
int Last(const std::wstring& key);  // its last level; -1: none
std::set<std::wstring> Known();  // the devices with something recorded
void Record(const std::wstring& key, int percent, bool power);  // only with the device on and awake
estimate::Result Left(const std::wstring& key, int percent);
std::wstring LeftText(const estimate::Result& left);  // "About 14 h of use"; empty if not known yet
std::wstring WaitText(const estimate::Result& left, int percent);  // when it will be known: "Ready in about 3 days"
// The level at the end of each of the `bars` stretches the last `hours` hours are split into; -1 where it was off.
std::vector<int> Levels(const std::wstring& key, int hours, int bars);

}  // namespace history
