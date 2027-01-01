#include "toast.h"

// In the MinGW headers, IReference<BYTE> and IReference<boolean> are the same type and clash: one is superfluous.
#define ____FIReference_1_boolean_INTERFACE_DEFINED__
#include <roapi.h>
#include <wincodec.h>
#include <windows.data.xml.dom.h>
#include <windows.foundation.h>
#include <windows.ui.notifications.h>
#include <winstring.h>
#include <wrl/client.h>

#include "canvas.h"
#include "install.h"

using Microsoft::WRL::ComPtr;
namespace dom = ABI::Windows::Data::Xml::Dom;
namespace ui = ABI::Windows::UI::Notifications;
namespace wf = ABI::Windows::Foundation;

namespace {

HWND g_wnd;
UINT g_msg;
DWORD g_cookie;

struct Text {
    HSTRING h = nullptr;
    explicit Text(const std::wstring& s) { WindowsCreateString(s.c_str(), (UINT32)s.size(), &h); }
    ~Text() { WindowsDeleteString(h); }
    Text(const Text&) = delete;
};

template <class T>
bool Factory(const wchar_t* name, ComPtr<T>& out) {
    return SUCCEEDED(RoGetActivationFactory(Text(name).h, __uuidof(T), (void**)out.GetAddressOf()));
}

// ---- when clicked -------------------------------------------------------------------------------------------

// INotificationActivationCallback, which MinGW does not include.
const GUID kCallback = { 0x53E31837, 0x6600, 0x4A81, { 0x93, 0x95, 0x75, 0xCF, 0xFE, 0x74, 0x6F, 0x94 } };
struct ActivationCallback : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Activate(LPCWSTR app, LPCWSTR args, const void* inputs, ULONG count) = 0;
};

// Both live as long as the program.
struct Callback : ActivationCallback {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        const bool mine = id == IID_IUnknown || id == kCallback;
        *out = mine ? this : nullptr;
        return mine ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE Activate(LPCWSTR, LPCWSTR args, const void*, ULONG) override {
        auto* text = new std::wstring(args ? args : L"");
        if (!PostMessageW(g_wnd, g_msg, 0, (LPARAM)text)) delete text;
        return S_OK;
    }
} g_callback;

struct Maker : IClassFactory {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        const bool mine = id == IID_IUnknown || id == IID_IClassFactory;
        *out = mine ? this : nullptr;
        return mine ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID id, void** out) override {
        *out = nullptr;
        return outer ? CLASS_E_NOAGGREGATION : g_callback.QueryInterface(id, out);
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL) override { return S_OK; }
} g_maker;

// ---- content ------------------------------------------------------------------------------------------------

std::wstring Escape(const std::wstring& s) {
    std::wstring out;
    for (wchar_t c : s) {
        if (c == L'&') out += L"&amp;";
        else if (c == L'<') out += L"&lt;";
        else if (c == L'>') out += L"&gt;";
        else if (c == L'"') out += L"&quot;";
        else if (c >= 32) out += c;
    }
    return out;
}

// Notifications only accept images from files. With padding around the icon, like the Windows ones.
std::wstring Image(wchar_t glyph) {
    constexpr int size = 96;
    const Theme theme = AppTheme();
    Canvas image(size, size, 96 * size / 16 * 55 / 100);
    image.Icon(glyph, { 0, 0, size, size }, theme.text);
    std::vector<DWORD> pixels = image.Straight();
    wchar_t name[32];
    swprintf(name, 32, L"\\notice-%04X-%d.png", glyph, theme.dark);
    CreateDirectoryW(install::DataFolder().c_str(), nullptr);
    const std::wstring path = install::DataFolder() + name;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    const bool ok = !pixels.empty() && SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory), (void**)wic.GetAddressOf())) &&
                    SUCCEEDED(wic->CreateStream(&stream)) && SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
                    SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) && SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
                    SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(size, size)) &&
                    SUCCEEDED(frame->SetPixelFormat(&format)) && SUCCEEDED(frame->WritePixels(size, size * 4, size * size * 4, (BYTE*)pixels.data())) &&
                    SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
    return ok ? path : L"";
}

void ExpireIn(ui::IToastNotification* toast, int seconds) {
    ComPtr<wf::IPropertyValueStatics> values;
    ComPtr<IInspectable> boxed;
    ComPtr<wf::IReference<wf::DateTime>> when;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    wf::DateTime date;
    date.UniversalTime = (INT64)((ULONGLONG)now.dwHighDateTime << 32 | now.dwLowDateTime) + seconds * 10000000LL;
    if (Factory(L"Windows.Foundation.PropertyValue", values) && SUCCEEDED(values->CreateDateTime(date, &boxed)) && SUCCEEDED(boxed.As(&when)))
        toast->put_ExpirationTime(when.Get());
}

}  // namespace

namespace toast {

void Start(HWND wnd, UINT msg) {
    g_wnd = wnd, g_msg = msg;
    RoInitialize(RO_INIT_SINGLETHREADED);
    CLSID id;
    if (SUCCEEDED(CLSIDFromString(install::kActivator, &id))) CoRegisterClassObject(id, &g_maker, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &g_cookie);
}

void Stop() {
    if (g_cookie) CoRevokeClassObject(g_cookie);
}

bool Show(const Notice& n) {
    const Text identity(install::kIdentity);
    ComPtr<ui::IToastNotificationManagerStatics> manager;
    ComPtr<ui::IToastNotifier> notifier;
    ui::NotificationSetting setting;
    if (!Factory(L"Windows.UI.Notifications.ToastNotificationManager", manager) || FAILED(manager->CreateToastNotifierWithId(identity.h, &notifier)) ||
        FAILED(notifier->get_Setting(&setting))) return false;  // without a shortcut, there is nothing to associate them with
    const std::wstring image = Image(n.glyph);
    const std::wstring xml = L"<toast launch=\"" + Escape(n.launch) + L"\"><visual><binding template=\"ToastGeneric\">" +
                             (image.empty() ? L"" : L"<image placement=\"appLogoOverride\" src=\"file:///" + Escape(image) + L"\"/>") + L"<text>" + Escape(n.title) +
                             L"</text><text>" + Escape(n.text) + L"</text></binding></visual>" + (n.brief ? L"<audio silent=\"true\"/>" : L"") + L"</toast>";
    ComPtr<IInspectable> object;
    ComPtr<dom::IXmlDocumentIO> loader;
    ComPtr<dom::IXmlDocument> document;
    ComPtr<ui::IToastNotificationFactory> factory;
    ComPtr<ui::IToastNotification> toast;
    ComPtr<ui::IToastNotification2> tagged;
    if (FAILED(RoActivateInstance(Text(L"Windows.Data.Xml.Dom.XmlDocument").h, &object)) || FAILED(object.As(&loader)) || FAILED(loader->LoadXml(Text(xml).h)) ||
        FAILED(object.As(&document)) || !Factory(L"Windows.UI.Notifications.ToastNotification", factory) ||
        FAILED(factory->CreateToastNotification(document.Get(), &toast))) return false;
    if (SUCCEEDED(toast.As(&tagged))) tagged->put_Tag(Text(n.tag.substr(0, 64)).h);
    if (n.brief) ExpireIn(toast.Get(), 8);
    return SUCCEEDED(notifier->Show(toast.Get()));
}

}  // namespace toast
