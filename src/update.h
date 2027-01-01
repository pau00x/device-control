#pragma once
#include <windows.h>

#include <string>

// New versions, published on GitHub (APP_REPO). Checked once a day, unless disabled; installed only on request.
namespace update {

enum class State { Idle, Checking, Current, Available, Downloading, Installing, Failed };
struct Status {
    State state = State::Idle;
    std::wstring version;  // the new one, if known
    int percent = 0;       // downloaded
};

bool Enabled();  // false if built without a repository
const Status& Now();
int DaysSinceCheck();  // -1 if it has never been checked
std::wstring Home();  // of the project
std::wstring Page();   // the address of the published versions

void Start(HWND wnd, UINT msg);  // each change arrives as `msg` to the window, which passes it on to Arrived
bool Arrived(LPARAM lp);         // true if an automatic check has just found a version that had not been announced
void Tick();                     // every so often: checks if it is due
void Check();
void Install();  // downloads, verifies and installs; if the app is not installed, opens the page
std::wstring Finished();  // on starting after an update: what to say, or nothing

}  // namespace update
