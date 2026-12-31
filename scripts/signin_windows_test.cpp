#define wWinMain signin_main
#include "../windows/signin.cpp"
#undef wWinMain

#include <cstdio>

static const std::wstring kPage =
    L"<title>waiting</title><script>"
    L"onmessage = e => { document.title = e.data };"
    L"const page = '<script>opener.postMessage(\"signed in\", \"*\"); LEAVE<' + '/script>';"
    L"window.open('', 'provider', 'width=400,height=500').document.write(page);"
    L"</script>";

static void check(bool ok, const char *what) {
    if (ok) return;
    std::fprintf(stderr, "signin_windows_test: %s (last error %lu)\n", what, GetLastError());
    std::exit(1);
}

static void pump() {
    MSG message;
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    Sleep(10);
}

static bool waited_for(const std::function<bool()> &ready) {
    ULONGLONG end = GetTickCount64() + 20000;
    while (!ready() && GetTickCount64() < end) pump();
    return ready();
}

static void the_vault_keeps_one_session() {
    std::string kept = vault_load();
    check(vault_clear() && vault_load().empty(), "the vault does not empty");
    check(vault_clear(), "emptying an empty vault fails");
    check(vault_save("first") && vault_save(std::string(192, 'a')), "the vault does not save");
    check(vault_load() == std::string(192, 'a'), "the vault lost the session");
    check(vault_clear() && vault_load().empty(), "the session stayed in the vault");
    if (!kept.empty()) vault_save(kept);
}

static void only_bloodflow_may_ask() {
    HANDLE parent = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parent_id());
    check(parent != nullptr, "the parent is unknown");
    check(!asked_by_bloodflow(parent), "any program may ask");
    CloseHandle(parent);
}

static void addresses_show_their_host() {
    check(host_of(L"https://www.deezer.com/login?x=1") == L"www.deezer.com", "the host is wrong");
    check(host_of(L"about:blank").empty() && host_of(nullptr).empty(), "a page without a host shows one");
}

static bool is_titled(const wchar_t *wanted) {
    Page *door = page_of(desk.door);
    LPWSTR title = nullptr;
    if (door && door->web) door->web->get_DocumentTitle(&title);
    bool same = title && !wcscmp(title, wanted);
    CoTaskMemFree(title);
    return same;
}

static void open_page_that(const std::wstring &leave) {
    std::wstring page = kPage;
    page.replace(page.find(L"LEAVE"), 5, leave);
    page_of(desk.door)->web->NavigateToString(page.c_str());
}

static void open_the_door() {
    add_window_class();
    HRESULT began = CreateCoreWebView2EnvironmentWithOptions(nullptr, web_folder().c_str(), nullptr,
        new OnEnvironment([](HRESULT, ICoreWebView2Environment *environment) { return open_door(environment); }));
    check(SUCCEEDED(began), "WebView2 is missing");
    check(waited_for([] { return page_of(desk.door) && page_of(desk.door)->web; }), "the sign-in window did not open");
    KillTimer(desk.door, kLook);
}

static void a_provider_answers_and_closes() {
    open_page_that(L"window.close()");
    check(waited_for([] { return is_titled(L"signed in"); }), "the provider's window did not reach the page that opened it");
    check(waited_for([] { return desk.pages.size() == 1; }), "the provider's window stayed open");
    check(desk.pages.front()->window == desk.door, "the sign-in window is gone");
}

static void a_provider_can_be_closed_by_hand() {
    open_page_that(L"");
    check(waited_for([] { return desk.pages.size() == 2 && desk.pages.back()->web; }), "no window opened for the provider");
    HWND provider = desk.pages.back()->window;
    RECT area;
    GetClientRect(provider, &area);
    UINT dpi = GetDpiForWindow(provider);
    check(area.right == MulDiv(400, dpi, 96) && area.bottom == MulDiv(500, dpi, 96), "the provider's window has the wrong size");
    SendMessageW(provider, WM_CLOSE, 0, 0);
    check(waited_for([] { return desk.pages.size() == 1; }), "closing the provider's window ended the sign-in");
}

static ComPtr<ICoreWebView2CookieManager> cookies() {
    ComPtr<ICoreWebView2_2> web;
    ComPtr<ICoreWebView2CookieManager> jar;
    page_of(desk.door)->web.As(&web);
    web->get_CookieManager(&jar);
    return jar;
}

static void put_cookie(const wchar_t *name, const wchar_t *value, const wchar_t *domain) {
    ComPtr<ICoreWebView2Cookie> cookie;
    check(SUCCEEDED(cookies()->CreateCookie(name, value, domain, L"/", &cookie)), "no cookie was made");
    check(SUCCEEDED(cookies()->AddOrUpdateCookie(cookie.Get())), "no cookie was kept");
}

static bool found_after_a_look() {
    look_for_session();
    return waited_for([] { return !desk.session.empty(); });
}

static void only_deezers_session_counts() {
    put_cookie(L"arl", L"stranger", L".example.com");
    put_cookie(L"sid", L"guest", L".deezer.com");
    look_for_session();
    for (int i = 0; i < 40; i++) pump();
    check(desk.session.empty(), "another cookie was taken for the session");
    put_cookie(L"arl", L"0123abcd", L".deezer.com");
    check(found_after_a_look() && desk.session == "0123abcd", "Deezer's session was not found");
}

int wmain() {
    check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "COM does not start");
    the_vault_keeps_one_session();
    only_bloodflow_may_ask();
    addresses_show_their_host();
    open_the_door();
    a_provider_answers_and_closes();
    a_provider_can_be_closed_by_hand();
    only_deezers_session_counts();
    std::puts("checked the sign-in window: the vault, who may ask, a provider's window, and Deezer's session");
    return 0;
}
