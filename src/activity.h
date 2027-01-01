#pragma once
#include <windows.h>

#include <set>
#include <utility>

// Which mice are being used. Some receivers go on repeating the last battery level of a mouse that was switched off, and
// nothing they answer tells it apart: the only sign of life is the movement, and Windows says which mouse it comes from.
namespace activity {
using Id = std::pair<unsigned short, unsigned short>;  // vendor and product

struct Heard {
    Id id;
    ULONGLONG before = 0;  // when it had last been heard; 0: never
};

void Watch(HWND wnd, UINT_PTR timer, const std::set<Id>& mice);  // only these; none: it stops listening
void Tick();                       // on that timer
bool Input(LPARAM lp, Heard& who);  // on WM_INPUT; true when one of them is heard, at most twice a minute
ULONGLONG HeardAt(const Id& id);   // GetTickCount64; 0: never
}  // namespace activity
