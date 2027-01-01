#pragma once
// Noise control of the connected headphones: finds them, opens their link and asks for the mode or for another one.
// The brands are in noise_protocol.h; those with a USB receiver, here and in sony_inzone.cpp.
#include <string>

namespace noise {

enum Mode : unsigned { None = 0, Off = 1, Transparency = 2, Adaptive = 4, Cancelling = 8 };

struct State {
    unsigned modes = 0;    // the ones it has
    unsigned mode = None;  // the one it is in; None if it does not say, or it is another
};

// `key` and `name` are those of DeviceStatus; `want`: a Mode, or 0 to only read. Blocking (a few seconds at worst): from
// a worker thread. False if they have no noise control known here, do not answer or did not take it.
bool Control(const std::wstring& key, const std::wstring& name, unsigned want, State& state);

}  // namespace noise
