#pragma once
// Option read by the Logitech G435 driver; here always at its cautious value.
namespace device_prefs {
inline bool G435ReadDuringAudio() { return false; }
}
