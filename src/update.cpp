#include "update.h"

#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <vector>

#include "app.h"
#include "install.h"
#include "language.h"

namespace {

constexpr wchar_t kAsset[] = L"DeviceControl-Setup.exe";
constexpr DWORD kLargest = 64 << 20;

HWND g_wnd;
UINT g_msg;
update::Status g_now;
bool g_quiet;  // the check in progress is the automatic one
std::wstring g_found;  // the new version the last successful check gave; empty if there was none

struct Job {
    bool install = false;
    std::wstring version;
};

std::wstring Releases() {
    std::wstring host = L"https://github.com";
#ifdef TEST_COPY  // the tests use their own server
    const auto test = settings::List(L"UpdateHost");
    if (!test.empty()) host = test[0];
#endif
    return host + L"/" APP_REPO L"/releases";
}

struct Close { void operator()(void* h) const { WinHttpCloseHandle(h); } };
using Handle = std::unique_ptr<void, Close>;

// `take` receives each chunk and the announced total (0 if unknown); if it returns false, it stops.
bool Get(const std::wstring& url, const std::function<bool(const char*, DWORD, DWORD)>& take) {
    URL_COMPONENTS parts{ sizeof(parts) };
    wchar_t host[256], path[1024];
    parts.lpszHostName = host, parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path, parts.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return false;
    const bool secure = parts.nScheme == INTERNET_SCHEME_HTTPS;
#ifndef TEST_COPY
    if (!secure) return false;
#endif
    Handle session(WinHttpOpen(L"DeviceControl/" APP_VERSION, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0));
    if (!session) return false;
    WinHttpSetTimeouts(session.get(), 10000, 10000, 15000, 30000);
    Handle server(WinHttpConnect(session.get(), host, parts.nPort, 0));
    Handle request(server ? WinHttpOpenRequest(server.get(), L"GET", path, nullptr, nullptr, nullptr, secure ? WINHTTP_FLAG_SECURE : 0) : nullptr);
    if (!request || !WinHttpSendRequest(request.get(), nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request.get(), nullptr)) return false;
    DWORD status = 0, total = 0, size = sizeof(DWORD);
    WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr);
    if (status != 200) return false;
    size = sizeof(DWORD);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &total, &size, nullptr)) total = 0;
    std::vector<char> piece(65536);
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(request.get(), piece.data(), (DWORD)piece.size(), &got)) return false;
        if (!got) return true;
        if (!take(piece.data(), got, total)) return false;
    }
}

// "1.10.2" -> { 1, 10, 2 }; empty if it is not a version.
std::vector<int> Parts(const std::wstring& version) {
    std::vector<int> out{ 0 };
    bool digit = false;
    for (wchar_t c : version) {
        if (c >= L'0' && c <= L'9' && out.back() < 100000) out.back() = out.back() * 10 + (c - L'0'), digit = true;
        else if (c == L'.' && digit && out.size() < 4) out.push_back(0), digit = false;
        else return {};
    }
    if (!digit) return {};
    out.resize(4);
    return out;
}

struct Release {
    std::wstring version;
    std::string hash;  // SHA-256 of the installer, in hexadecimal
};

// Each version carries a version.txt with its number and the installer hash: "1.2.3 <sha256>". It is downloaded like any
// other file; the GitHub API would do, but it only allows 60 requests per hour from each connection.
bool Latest(Release& out) {
    std::string text;
    if (!Get(Releases() + L"/latest/download/version.txt", [&](const char* data, DWORD size, DWORD) {
            text.append(data, size);
            return text.size() < 1024;
        })) return false;
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    const size_t space = text.find(' ');
    if (space == std::string::npos) return false;
    out.version.assign(text.begin(), text.begin() + space);
    out.hash = text.substr(space + 1);
    return !Parts(out.version).empty() && out.hash.size() == 64 && out.hash.find_first_not_of("0123456789abcdef") == std::string::npos;
}

class Sha256 {
public:
    Sha256() {
        if (BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0) BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0);
    }
    ~Sha256() {
        if (hash_) BCryptDestroyHash(hash_);
        if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
    }
    Sha256(const Sha256&) = delete;
    void Add(const char* data, DWORD size) { ok_ = ok_ && hash_ && BCryptHashData(hash_, (PUCHAR)data, size, 0) >= 0; }
    std::string Hex() {
        BYTE raw[32];
        if (!ok_ || !hash_ || BCryptFinishHash(hash_, raw, sizeof(raw), 0) < 0) return "";
        std::string out;
        for (BYTE b : raw) out += "0123456789abcdef"[b >> 4], out += "0123456789abcdef"[b & 15];
        return out;
    }

private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    bool ok_ = true;
};

void Tell(update::State state, const std::wstring& version, int percent = 0) {
    auto* news = new update::Status{ state, version, percent };
    if (!PostMessageW(g_wnd, g_msg, 0, (LPARAM)news)) delete news;
}

bool Download(const Release& release, const std::wstring& path) {
    CreateDirectoryW(install::DataFolder().c_str(), nullptr);
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    Sha256 hash;
    DWORD done = 0;
    int shown = 0;
    const bool whole = Get(Releases() + L"/download/v" + release.version + L"/" + kAsset, [&](const char* data, DWORD size, DWORD total) {
        DWORD written = 0;
        if (!WriteFile(file, data, size, &written, nullptr) || written != size || (done += size) > kLargest) return false;
        hash.Add(data, size);
        const int percent = total ? (int)std::min<ULONGLONG>(100, (ULONGLONG)done * 100 / total) : 0;
        if (percent != shown) Tell(update::State::Downloading, release.version, shown = percent);
        return true;
    });
    CloseHandle(file);
    if (whole && hash.Hex() == release.hash) return true;
    DeleteFileW(path.c_str());
    return false;
}

DWORD WINAPI Work(LPVOID param) {
    std::unique_ptr<Job> job((Job*)param);
    Release release;
    if (!Latest(release)) return Tell(update::State::Failed, job->version), 0;
    if (Parts(release.version) <= Parts(APP_VERSION)) return Tell(update::State::Current, L""), 0;
    if (!job->install) return Tell(update::State::Available, release.version), 0;

    const std::wstring path = install::UpdatePath();
    if (!Download(release, path)) return Tell(update::State::Failed, release.version), 0;
    Tell(update::State::Installing, release.version);
    settings::SetList(L"Updating", { APP_VERSION });
    std::wstring line = L"\"" + path + L"\" /S";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(path.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        WaitForSingleObject(pi.hProcess, INFINITE);  // if it goes well, it will have closed this app before
        CloseHandle(pi.hProcess);
    }
    settings::SetList(L"Updating", {});
    Tell(update::State::Failed, release.version);
    return 0;
}

bool Busy() { return g_now.state == update::State::Checking || g_now.state == update::State::Downloading || g_now.state == update::State::Installing; }

void Run(Job job, update::State state) {
    if (Busy()) return;
    g_now = { state, job.version, 0 };
    auto* copy = new Job(std::move(job));
    HANDLE thread = CreateThread(nullptr, 0, Work, copy, 0, nullptr);
    if (thread) CloseHandle(thread);
    else delete copy, g_now.state = update::State::Failed;
    flyout::Repaint();
}

int Hours() {
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    return (int)(((ULONGLONG)now.dwHighDateTime << 32 | now.dwLowDateTime) / 36000000000ULL);
}

bool Installed() {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    return !_wcsicmp(self, install::ExePath().c_str());
}

}  // namespace

namespace update {

bool Enabled() { return *APP_REPO != 0; }
const Status& Now() { return g_now; }
std::wstring Home() { return L"https://github.com/" APP_REPO; }
std::wstring Page() { return Home() + L"/releases"; }

int DaysSinceCheck() {
    const int last = settings::Number(L"UpdateChecked", 0);
    return last ? std::max(0, Hours() - last) / 24 : -1;
}

void Start(HWND wnd, UINT msg) { g_wnd = wnd, g_msg = msg; }

bool Arrived(LPARAM lp) {
    std::unique_ptr<Status> news((Status*)lp);
    g_now = *news;
    if (g_now.state == State::Current || g_now.state == State::Available) settings::SetNumber(L"UpdateChecked", Hours()), g_found = g_now.version;
    // Nobody asked for the automatic check: without a connection, what was already known stays.
    if (g_now.state == State::Failed && g_now.version.empty() && g_quiet) g_now = { g_found.empty() ? State::Idle : State::Available, g_found, 0 };
    flyout::Repaint();
    if (g_now.state != State::Available || !g_quiet) return false;
    const auto told = settings::List(L"UpdateTold");
    if (!told.empty() && told[0] == g_now.version) return false;
    settings::SetList(L"UpdateTold", { g_now.version });
    return true;
}

void Tick() {
    if (!Enabled() || Busy()) return;
    DeleteFileW(install::UpdatePath().c_str());  // the one from last time
    if (!settings::Get(L"UpdateCheck", true)) return;
    if (const int last = settings::Number(L"UpdateChecked", 0); last && Hours() >= last && Hours() - last < 24) return;
    g_quiet = true;
    Run({}, State::Checking);
}

void Check() {
    g_quiet = false;
    Run({}, State::Checking);
}

void Install() {
    if (Installed()) Run({ true, g_now.version }, State::Downloading);
    else ShellExecuteW(nullptr, L"open", Page().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::wstring Finished() {
    const auto before = settings::List(L"Updating");
    if (before.empty()) return L"";
    settings::SetList(L"Updating", {});
    return before[0] == APP_VERSION ? T(L"No se ha podido actualizar", L"The update failed") : T(L"Ya tienes la versión " APP_VERSION, L"You now have version " APP_VERSION);
}

}  // namespace update
