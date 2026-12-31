#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <wincred.h>
#include <wrl/client.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "WebView2.h"

using Microsoft::WRL::ComPtr;

static constexpr wchar_t kVault[] = L"bloodflow/deezer";
static constexpr wchar_t kTitle[] = L"Sign in to Deezer";
static constexpr wchar_t kSite[] = L"https://www.deezer.com/";
static constexpr wchar_t kStart[] = L"https://www.deezer.com/login";
static constexpr wchar_t kRuntime[] = L"https://go.microsoft.com/fwlink/p/?LinkId=2124703";
static constexpr SIZE kSize = { 520, 720 };
static constexpr UINT kLookMs = 500;
static constexpr UINT_PTR kLook = 1;
static constexpr DWORD kDarkCaption = 20;

template <typename Face, typename... Told>
class Ear final : public Face {
  public:
    using Act = std::function<HRESULT(Told...)>;

    explicit Ear(Act act) : act_(std::move(act)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        bool known = IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, __uuidof(Face));
        *out = known ? static_cast<Face *>(this) : nullptr;
        if (known) AddRef();
        return known ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&held_); }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG left = InterlockedDecrement(&held_);
        if (left == 0) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE Invoke(Told... told) override { return act_(told...); }

  private:
    Act act_;
    ULONG held_ = 0;
};

using OnEnvironment = Ear<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment *>;
using OnController = Ear<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller *>;
using OnCookies = Ear<ICoreWebView2GetCookiesCompletedHandler, HRESULT, ICoreWebView2CookieList *>;
using OnNewWindow = Ear<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *>;
using OnPlace = Ear<ICoreWebView2SourceChangedEventHandler, ICoreWebView2 *, ICoreWebView2SourceChangedEventArgs *>;
using OnClose = Ear<ICoreWebView2WindowCloseRequestedEventHandler, ICoreWebView2 *, IUnknown *>;

struct Page {
    HWND window = nullptr;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> web;
};

using Then = std::function<void(Page &)>;

static struct {
    ComPtr<ICoreWebView2Environment10> maker;
    ComPtr<ICoreWebView2ControllerOptions> options;
    std::vector<std::unique_ptr<Page>> pages;
    std::string session;
    HWND door = nullptr;
    DWORD parent = 0;
} desk;

static bool vault_clear() {
    return CredDeleteW(kVault, CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND;
}

static bool vault_save(std::string cookie) {
    std::wstring name = kVault, account = L"deezer", label = L"Bloodflow Deezer session";
    CREDENTIALW item = {};
    item.Type = CRED_TYPE_GENERIC;
    item.TargetName = name.data();
    item.UserName = account.data();
    item.Comment = label.data();
    item.Persist = CRED_PERSIST_LOCAL_MACHINE;
    item.CredentialBlobSize = static_cast<DWORD>(cookie.size());
    item.CredentialBlob = reinterpret_cast<BYTE *>(cookie.data());
    return CredWriteW(&item, 0);
}

static std::string vault_load() {
    CREDENTIALW *item = nullptr;
    if (!CredReadW(kVault, CRED_TYPE_GENERIC, 0, &item)) return {};
    std::string cookie(reinterpret_cast<char *>(item->CredentialBlob), item->CredentialBlobSize);
    CredFree(item);
    return cookie;
}

static DWORD parent_id() {
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    DWORD found = 0;
    for (BOOL more = Process32FirstW(all, &entry); more && !found; more = Process32NextW(all, &entry))
        if (entry.th32ProcessID == GetCurrentProcessId()) found = entry.th32ParentProcessID;
    CloseHandle(all);
    return found;
}

static std::wstring path_of(HANDLE process) {
    std::wstring path(32768, L'\0');
    DWORD len = static_cast<DWORD>(path.size());
    path.resize(QueryFullProcessImageNameW(process, 0, path.data(), &len) ? len : 0);
    return path;
}

static bool asked_by_bloodflow(HANDLE parent) {
    std::wstring mine = path_of(GetCurrentProcess());
    std::wstring wanted = mine.substr(0, mine.rfind(L'\\') + 1) + L"bloodflow-gui.exe";
    return CompareStringOrdinal(path_of(parent).c_str(), -1, wanted.c_str(), -1, TRUE) == CSTR_EQUAL;
}

static bool say(DWORD where, const std::string &line) {
    DWORD sent = 0;
    return WriteFile(GetStdHandle(where), line.data(), static_cast<DWORD>(line.size()), &sent, nullptr) && sent == line.size();
}

static int hand_over(const std::string &cookie) {
    return !cookie.empty() && say(STD_OUTPUT_HANDLE, cookie + "\n") ? 0 : 1;
}

static std::string narrow(const wchar_t *text) {
    int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string out(size > 0 ? static_cast<size_t>(size) : 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
    out.pop_back();
    return out;
}

static std::wstring host_of(const wchar_t *address) {
    wchar_t host[256];
    DWORD size = ARRAYSIZE(host);
    return address && SUCCEEDED(UrlGetPartW(address, host, &size, URL_PART_HOSTNAME, 0)) ? host : L"";
}

static std::string take_text(LPWSTR text) {
    std::string out = text ? narrow(text) : "";
    CoTaskMemFree(text);
    return out;
}

static std::string session_in(ICoreWebView2Cookie *cookie) {
    LPWSTR name = nullptr, value = nullptr;
    cookie->get_Name(&name);
    cookie->get_Value(&value);
    std::string found = take_text(value);
    return take_text(name) == "arl" ? found : "";
}

static std::string session_from(ICoreWebView2CookieList *cookies) {
    UINT count = 0;
    std::string found;
    if (cookies) cookies->get_Count(&count);
    for (UINT i = 0; i < count && found.empty(); i++) {
        ComPtr<ICoreWebView2Cookie> cookie;
        if (SUCCEEDED(cookies->GetValueAtIndex(i, &cookie))) found = session_in(cookie.Get());
    }
    return found;
}

static Page *page_of(HWND window) {
    auto spot = std::find_if(desk.pages.begin(), desk.pages.end(), [=](auto &page) { return page->window == window; });
    return spot == desk.pages.end() ? nullptr : spot->get();
}

static void fit(Page &page) {
    RECT area;
    GetClientRect(page.window, &area);
    if (page.controller) page.controller->put_Bounds(area);
}

static void name_window(Page &page) {
    LPWSTR address = nullptr;
    if (page.web) page.web->get_Source(&address);
    std::wstring host = host_of(address);
    CoTaskMemFree(address);
    SetWindowTextW(page.window, host.empty() ? kTitle : (kTitle + (L" \u2014 " + host)).c_str());
}

static void close_page(HWND window) {
    Page *page = page_of(window);
    if (page && page->controller) page->controller->Close();
    std::erase_if(desk.pages, [=](auto &each) { return each->window == window; });
    if (window == desk.door) PostQuitMessage(0);
}

static void take_session(const std::string &session) {
    if (session.empty() || !desk.session.empty()) return;
    desk.session = session;
    PostQuitMessage(0);
}

static void look_for_session() {
    Page *door = page_of(desk.door);
    ComPtr<ICoreWebView2_2> web;
    ComPtr<ICoreWebView2CookieManager> jar;
    if (!door || !door->web || FAILED(door->web.As(&web)) || FAILED(web->get_CookieManager(&jar))) return;
    jar->GetCookies(kSite, new OnCookies([](HRESULT, ICoreWebView2CookieList *cookies) {
        take_session(session_from(cookies));
        return S_OK;
    }));
}

static void focus_page(HWND window) {
    Page *page = page_of(window);
    if (page && page->controller) page->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

static void resize(HWND window) {
    if (Page *page = page_of(window)) fit(*page);
}

static void change_scale(HWND window, const RECT &to) {
    SetWindowPos(window, nullptr, to.left, to.top, to.right - to.left, to.bottom - to.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

static LRESULT CALLBACK on_message(HWND window, UINT what, WPARAM a, LPARAM b) {
    switch (what) {
        case WM_SIZE: resize(window); return 0;
        case WM_SETFOCUS: focus_page(window); return 0;
        case WM_TIMER: look_for_session(); return 0;
        case WM_DPICHANGED: change_scale(window, *reinterpret_cast<RECT *>(b)); return 0;
        case WM_DESTROY: close_page(window); return 0;
        default: return DefWindowProcW(window, what, a, b);
    }
}

static void add_window_class() {
    WNDCLASSEXW look = {};
    look.cbSize = sizeof(look);
    look.lpfnWndProc = on_message;
    look.hInstance = GetModuleHandleW(nullptr);
    look.hIcon = LoadIconW(look.hInstance, MAKEINTRESOURCEW(1));
    look.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    look.hbrBackground = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    look.lpszClassName = L"BloodflowSignIn";
    RegisterClassExW(&look);
}

static RECT centered(SIZE size, HMONITOR screen) {
    MONITORINFO about = {};
    about.cbSize = sizeof(about);
    GetMonitorInfoW(screen, &about);
    const RECT &work = about.rcWork;
    LONG wide = std::min(size.cx, work.right - work.left), high = std::min(size.cy, work.bottom - work.top);
    LONG left = work.left + (work.right - work.left - wide) / 2, top = work.top + (work.bottom - work.top - high) / 2;
    return { left, top, left + wide, top + high };
}

static HWND open_window(SIZE size) {
    HWND window = CreateWindowExW(WS_EX_TOPMOST, L"BloodflowSignIn", kTitle, WS_OVERLAPPEDWINDOW,
                                  CW_USEDEFAULT, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(window, kDarkCaption, &dark, sizeof(dark));
    HMONITOR screen = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    RECT spot = centered(size, screen);
    SetWindowPos(window, nullptr, spot.left, spot.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    UINT dpi = GetDpiForWindow(window);
    RECT frame = { 0, 0, MulDiv(size.cx, dpi, 96), MulDiv(size.cy, dpi, 96) };
    AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
    change_scale(window, centered({ frame.right - frame.left, frame.bottom - frame.top }, screen));
    return window;
}

static void show_window(HWND window) {
    ShowWindow(window, SW_SHOWNORMAL);
    SetForegroundWindow(window);
}

static HRESULT dress(Page &page);
static HRESULT give_up();

static HRESULT keep_controller(HWND window, ICoreWebView2Controller *controller, const Then &then) {
    Page *page = page_of(window);
    if (!page) return S_OK;
    if (!controller) return window == desk.door ? give_up() : (DestroyWindow(window), S_OK);
    page->controller = controller;
    controller->get_CoreWebView2(&page->web);
    fit(*page);
    dress(*page);
    then(*page);
    focus_page(window);
    return S_OK;
}

static HWND open_page(SIZE size, Then then) {
    HWND window = open_window(size);
    desk.pages.push_back(std::make_unique<Page>());
    desk.pages.back()->window = window;
    show_window(window);
    desk.maker->CreateCoreWebView2ControllerWithOptions(window, desk.options.Get(),
        new OnController([=](HRESULT, ICoreWebView2Controller *controller) { return keep_controller(window, controller, then); }));
    return window;
}

static SIZE asked_size(ICoreWebView2NewWindowRequestedEventArgs *asked) {
    ComPtr<ICoreWebView2WindowFeatures> features;
    BOOL sized = FALSE;
    UINT32 wide = 0, high = 0;
    if (SUCCEEDED(asked->get_WindowFeatures(&features))) features->get_HasSize(&sized);
    if (!sized) return kSize;
    features->get_Width(&wide);
    features->get_Height(&high);
    return { std::clamp<LONG>(wide, 320, 1600), std::clamp<LONG>(high, 320, 1200) };
}

static HRESULT open_provider(ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *raw) {
    ComPtr<ICoreWebView2NewWindowRequestedEventArgs> asked = raw;
    ComPtr<ICoreWebView2Deferral> wait;
    asked->GetDeferral(&wait);
    asked->put_Handled(TRUE);
    open_page(asked_size(raw), [=](Page &page) {
        asked->put_NewWindow(page.web.Get());
        wait->Complete();
    });
    return S_OK;
}

static HRESULT dress(Page &page) {
    HWND window = page.window;
    EventRegistrationToken token;
    ComPtr<ICoreWebView2Settings> settings;
    if (SUCCEEDED(page.web->get_Settings(&settings))) {
        settings->put_AreDevToolsEnabled(FALSE);
        settings->put_IsStatusBarEnabled(FALSE);
    }
    page.web->add_NewWindowRequested(new OnNewWindow(open_provider), &token);
    page.web->add_WindowCloseRequested(new OnClose([=](ICoreWebView2 *, IUnknown *) { return PostMessageW(window, WM_CLOSE, 0, 0), S_OK; }), &token);
    page.web->add_SourceChanged(new OnPlace([=](ICoreWebView2 *, ICoreWebView2SourceChangedEventArgs *) {
        if (Page *here = page_of(window)) name_window(*here);
        return S_OK;
    }), &token);
    return S_OK;
}

static HRESULT give_up() {
    int choice = MessageBoxW(nullptr, L"Signing in needs Microsoft Edge WebView2, which is missing or too old on this PC.\n\nOpen Microsoft's page to install it?",
                             kTitle, MB_YESNO | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);
    if (choice == IDYES) ShellExecuteW(nullptr, L"open", kRuntime, nullptr, nullptr, SW_SHOWNORMAL);
    PostQuitMessage(0);
    return S_OK;
}

static HRESULT open_door(ICoreWebView2Environment *environment) {
    if (!environment || FAILED(environment->QueryInterface(IID_PPV_ARGS(&desk.maker)))) return give_up();
    if (FAILED(desk.maker->CreateCoreWebView2ControllerOptions(&desk.options))) return give_up();
    desk.options->put_IsInPrivateModeEnabled(TRUE);
    desk.door = open_page(kSize, [](Page &page) {
        page.web->Navigate(kStart);
        SetTimer(page.window, kLook, kLookMs, nullptr);
    });
    return S_OK;
}

static void CALLBACK stay_with_parent(HWINEVENTHOOK, DWORD, HWND front, LONG, LONG, DWORD, DWORD) {
    DWORD owner = 0;
    GetWindowThreadProcessId(front, &owner);
    bool ours = owner == desk.parent || owner == GetCurrentProcessId();
    constexpr UINT still = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    for (auto &page : desk.pages) {
        SetWindowPos(page->window, ours ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, still);
        if (!ours) SetWindowPos(page->window, front, 0, 0, 0, 0, still);
    }
}

static void CALLBACK leave_with_parent(void *, BOOLEAN) { ExitProcess(1); }

static std::wstring web_folder() {
    PWSTR local = nullptr;
    SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &local);
    std::wstring folder = std::wstring(local ? local : L".") + L"\\bloodflow\\signin";
    CoTaskMemFree(local);
    return folder;
}

static std::string ask_deezer() {
    add_window_class();
    HWINEVENTHOOK follow = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, stay_with_parent, 0, 0, WINEVENT_OUTOFCONTEXT);
    HRESULT began = CreateCoreWebView2EnvironmentWithOptions(nullptr, web_folder().c_str(), nullptr,
        new OnEnvironment([](HRESULT, ICoreWebView2Environment *environment) { return open_door(environment); }));
    if (FAILED(began)) give_up();
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    UnhookWinEvent(follow);
    while (!desk.pages.empty()) DestroyWindow(desk.pages.back()->window);
    desk.options.Reset();
    desk.maker.Reset();
    return desk.session;
}

static int signin(HANDLE parent) {
    HANDLE watch = nullptr;
    RegisterWaitForSingleObject(&watch, parent, leave_with_parent, nullptr, INFINITE, WT_EXECUTEONLYONCE);
    SetCurrentProcessExplicitAppUserModelID(L"DailyXplorer.Bloodflow");
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    std::string session = ask_deezer();
    if (!session.empty() && !vault_save(session)) say(STD_ERROR_HANDLE, "Windows did not keep the session\n");
    return hand_over(session);
}

static int answer(const std::wstring &verb, HANDLE parent) {
    if (verb == L"signin") return signin(parent);
    if (verb == L"session") return hand_over(vault_load());
    if (verb == L"signout") return vault_clear() ? 0 : 1;
    return 2;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    desk.parent = parent_id();
    HANDLE parent = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, desk.parent);
    if (__argc != 2 || !parent || !asked_by_bloodflow(parent)) {
        say(STD_ERROR_HANDLE, "bloodflow-signin is started by bloodflow\n");
        return 2;
    }
    return answer(__wargv[1], parent);
}
