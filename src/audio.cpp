#include "audio.h"

#include <initguid.h>
#include <mmdeviceapi.h>
#include <propsys.h>

#include <cwchar>
#include <memory>

// Windows does not document how to change the default output: this is the interface its own sound panel uses, stable
// since Windows 7. Outside the anonymous namespace on purpose: inside, GCC assumes nobody implements it and removes
// the calls.
struct IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, INT64*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, INT, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, INT, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

namespace {

const PROPERTYKEY kFriendlyName = { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };
const PROPERTYKEY kFormFactor = { { 0x1da5d803, 0xd492, 0x4edd, { 0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e } }, 0 };

const PROPERTYKEY kHardware = { { 0xb3f8fa53, 0x0004, 0x438e, { 0x90, 0x03, 0x51, 0xa4, 0x6e, 0x13, 0x9b, 0xfc } }, 2 };
const PROPERTYKEY kContainer = { { 0x8c7ed206, 0x3f8a, 0x4827, { 0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c } }, 2 };
const GUID kThisPc = { 0, 0, 0, { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff } };  // what the computer itself has inside

const CLSID kPolicyClient = { 0x870af99c, 0x171d, 0x4f9e, { 0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9 } };
const IID kPolicyConfig = { 0xf8679f50, 0x850a, 0x41cf, { 0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8 } };

template <class T>
struct Release {
    void operator()(T* p) const { p->Release(); }
};
template <class T>
using Com = std::unique_ptr<T, Release<T>>;

std::wstring IdOf(IMMDevice* device) {
    LPWSTR id = nullptr;
    if (!device || FAILED(device->GetId(&id))) return {};
    std::wstring text = id;
    CoTaskMemFree(id);
    return text;
}

std::wstring Default(IMMDeviceEnumerator* all, EDataFlow flow, ERole role) {
    IMMDevice* device = nullptr;
    if (FAILED(all->GetDefaultAudioEndpoint(flow, role, &device))) return {};
    return IdOf(Com<IMMDevice>(device).get());
}

wchar_t GlyphOf(UINT formFactor) {
    switch (formFactor) {
        case Headphones: return 0xE7F6;
        case Headset: return 0xE95B;
        case DigitalAudioDisplayDevice: return kScreenGlyph;
        default: return kSpeakerGlyph;
    }
}

std::vector<Output> List(IMMDeviceEnumerator* all, EDataFlow flow) {
    std::vector<Output> outputs;
    IMMDeviceCollection* found = nullptr;
    if (FAILED(all->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &found))) return outputs;
    Com<IMMDeviceCollection> hold(found);
    const std::wstring active = Default(all, flow, eMultimedia);
    UINT count = 0;
    found->GetCount(&count);
    for (UINT i = 0; i < count; i++) {
        IMMDevice* raw = nullptr;
        if (FAILED(found->Item(i, &raw))) continue;
        Com<IMMDevice> device(raw);
        IPropertyStore* store = nullptr;
        if (FAILED(device->OpenPropertyStore(STGM_READ, &store))) continue;
        Com<IPropertyStore> properties(store);
        Output o;
        o.id = IdOf(device.get());
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(store->GetValue(kFriendlyName, &value)) && value.vt == VT_LPWSTR) o.name = value.pwszVal;
        PropVariantClear(&value);
        o.glyph = GlyphOf(SUCCEEDED(store->GetValue(kFormFactor, &value)) && value.vt == VT_UI4 ? value.uintVal : (UINT)Speakers);
        PropVariantClear(&value);
        if (SUCCEEDED(store->GetValue(kHardware, &value)) && value.vt == VT_LPWSTR)  // "{1}.USB\\VID_046D&PID_0B21&MI_00\\..."
            if (const wchar_t* ids = wcsstr(value.pwszVal, L"VID_")) swscanf(ids, L"VID_%4hx&PID_%4hx", &o.vid, &o.pid);
        PropVariantClear(&value);
        if (SUCCEEDED(store->GetValue(kContainer, &value)) && value.vt == VT_CLSID && *value.puuid != kThisPc && *value.puuid != GUID_NULL) {
            wchar_t text[40];
            StringFromGUID2(*value.puuid, text, 40);
            o.container = text;
        }
        PropVariantClear(&value);
        o.active = o.id == active;
        if (!o.id.empty() && !o.name.empty()) outputs.push_back(std::move(o));
    }
    return outputs;
}

void MakeActive(IMMDeviceEnumerator* all, EDataFlow flow, const std::wstring& id) {
    if (id.empty()) return;
    IPolicyConfig* raw = nullptr;
    if (FAILED(CoCreateInstance(kPolicyClient, nullptr, CLSCTX_ALL, kPolicyConfig, (void**)&raw))) return;
    Com<IPolicyConfig> policy(raw);
    // Calls only change if they went through the same place: whoever keeps them apart wants them apart, also after
    // music has spent a while on the calls output.
    static std::wstring aparts[2];
    std::wstring& apart = aparts[flow == eCapture];
    const std::wstring before = Default(all, flow, eMultimedia), talk = Default(all, flow, eCommunications);
    const bool calls = talk == before && talk != apart;
    if (talk != before) apart = talk;
    policy->SetDefaultEndpoint(id.c_str(), eConsole);
    policy->SetDefaultEndpoint(id.c_str(), eMultimedia);
    if (calls) policy->SetDefaultEndpoint(id.c_str(), eCommunications);
}

struct Job {
    std::wstring output, input;
    HWND wnd;
    UINT msg;
};

DWORD WINAPI Work(void* parameter) {
    std::unique_ptr<Job> job((Job*)parameter);
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 0;
    IMMDeviceEnumerator* raw = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&raw))) {
        Com<IMMDeviceEnumerator> all(raw);
        if (!job->output.empty() || !job->input.empty()) {
            static SRWLOCK lock = SRWLOCK_INIT;
            AcquireSRWLockExclusive(&lock);
            MakeActive(raw, eRender, job->output);
            MakeActive(raw, eCapture, job->input);
            ReleaseSRWLockExclusive(&lock);
        }
        auto sound = std::make_unique<Sound>(Sound{ List(raw, eRender), List(raw, eCapture) });
        if (PostMessageW(job->wnd, job->msg, 0, (LPARAM)sound.get())) sound.release();
    }
    CoUninitialize();
    return 0;
}

void Start(const std::wstring& output, const std::wstring& input, HWND wnd, UINT msg) {
    Job* job = new Job{ output, input, wnd, msg };
    if (HANDLE thread = CreateThread(nullptr, 0, Work, job, 0, nullptr)) CloseHandle(thread);
    else delete job;
}

struct Watcher : IMMNotificationClient {
    HWND wnd;
    UINT msg;
    Watcher(HWND wnd, UINT msg) : wnd(wnd), msg(msg) {}
    HRESULT Tell() { PostMessageW(wnd, msg, 0, 0); return S_OK; }
    // Lives as long as the app: no need to count references.
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        const bool known = iid == __uuidof(IUnknown) || iid == __uuidof(IMMNotificationClient);
        *out = known ? this : nullptr;
        return known ? S_OK : E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return Tell(); }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return Tell(); }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return Tell(); }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) override { return Tell(); }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};

}  // namespace

namespace audio {
void Watch(HWND wnd, UINT msg) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IMMDeviceEnumerator* all = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&all)))
        all->RegisterEndpointNotificationCallback(new Watcher(wnd, msg));  // and it is not released: it would stop notifying
}
void Refresh(HWND wnd, UINT msg) { Start({}, {}, wnd, msg); }
void Select(const std::wstring& output, const std::wstring& input, HWND wnd, UINT msg) { Start(output, input, wnd, msg); }
}  // namespace audio
