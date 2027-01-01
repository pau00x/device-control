#pragma once
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

struct Supply {
    std::wstring name;
    int percent = -1;  // -1: the printer does not know
};

struct Printer {
    std::wstring queue, name, status, link;  // `queue`: its name in Windows; `link`: how it is connected
    std::vector<Supply> supplies;
    int jobs = 0;
    bool standard = false;  // the default one
    int Lowest() const;     // the level of the most used cartridge, or -1
    std::wstring LowestKind() const;  // and what it is: "Toner", "Ink", "Drum"
};

// The real printers that are on. The status and the queue come from Windows; the cartridges, from the printer itself if it
// is on the network and speaks IPP. It works on another thread and replies with `msg`, up to twice: wparam 1 if some
// are still to be asked; lparam is a std::vector<Printer>* freed by
// the receiver. It only asks when the panel opens: nobody is woken up in the background.
namespace printers {
const wchar_t* Ready();  // the status when nothing is wrong
// `early` receives the ones Windows considers on, without waiting to know whether the others are back.
std::vector<Printer> Read(const std::function<void(std::vector<Printer>)>& early = {});
void Refresh(HWND wnd, UINT msg);
}  // namespace printers
