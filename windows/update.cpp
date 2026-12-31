#include <windows.h>
#include <objbase.h>
#include <roapi.h>
#include <shellapi.h>
#include <windows.data.json.h>
#include <winhttp.h>
#include <winstring.h>
#include <wrl/client.h>

#include <optional>
#include <string>
#include <vector>

using ABI::Windows::Data::Json::IJsonArray;
using ABI::Windows::Data::Json::IJsonObject;
using ABI::Windows::Data::Json::IJsonObjectStatics;
using Microsoft::WRL::ComPtr;

static constexpr wchar_t kHost[] = L"api.github.com";
static constexpr wchar_t kFeed[] = L"/repos/DailyXplorer/Bloodflow/releases/latest";
static constexpr wchar_t kPage[] = L"https://github.com/DailyXplorer/Bloodflow/releases/latest";
static constexpr wchar_t kPackage[] = L"Bloodflow-setup.exe";
static constexpr int kPatienceMs = 30000;
static constexpr size_t kLongestAnswer = 4 << 20;

struct Release {
    std::string version;
    bool has_package = false;
};

using Numbers = std::vector<int>;

class Text {
  public:
    Text() = default;
    explicit Text(const std::wstring &from) { WindowsCreateString(from.data(), static_cast<UINT32>(from.size()), &held_); }
    Text(const Text &) = delete;
    Text &operator=(const Text &) = delete;
    ~Text() { WindowsDeleteString(held_); }

    HSTRING get() const { return held_; }
    HSTRING *put() { return &held_; }
    std::wstring wide() const {
        UINT32 size = 0;
        const wchar_t *raw = WindowsGetStringRawBuffer(held_, &size);
        return { raw, size };
    }

  private:
    HSTRING held_ = nullptr;
};

class Door {
  public:
    explicit Door(HINTERNET held) : held_(held) {}
    Door(const Door &) = delete;
    Door &operator=(const Door &) = delete;
    ~Door() { if (held_) WinHttpCloseHandle(held_); }
    operator HINTERNET() const { return held_; }

  private:
    HINTERNET held_;
};

static bool say(DWORD where, const std::string &line) {
    DWORD sent = 0;
    return WriteFile(GetStdHandle(where), line.data(), static_cast<DWORD>(line.size()), &sent, nullptr) && sent == line.size();
}

static int fail(const char *why) {
    say(STD_ERROR_HANDLE, std::string("bloodflow-update: ") + why + "\n");
    return 1;
}

static std::wstring widen(const std::string &text) {
    int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

static std::optional<int> number_from(const std::string &part) {
    if (part.empty() || part.size() > 6) return {};
    if (part.find_first_not_of("0123456789") != std::string::npos) return {};
    return std::stoi(part);
}

static std::optional<Numbers> numbers(const std::string &version) {
    Numbers out;
    for (size_t from = 0, dot = 0; dot != std::string::npos; from = dot + 1) {
        dot = version.find('.', from);
        std::optional<int> next = number_from(version.substr(from, dot - from));
        if (!next || out.size() == 4) return {};
        out.push_back(*next);
    }
    if (out.size() < 2) return {};
    return out;
}

static std::string version_in(const std::wstring &tag) {
    std::string out;
    for (wchar_t each : tag) out += each < 128 ? static_cast<char>(each) : '?';
    return out.rfind('v', 0) == 0 ? out.substr(1) : out;
}

static bool is_package(IJsonArray *assets, UINT32 at) {
    ComPtr<IJsonObject> asset;
    Text name;
    if (FAILED(assets->GetObjectAt(at, &asset))) return false;
    return SUCCEEDED(asset->GetNamedString(Text(L"name").get(), name.put())) && name.wide() == kPackage;
}

static bool names_package(IJsonArray *assets) {
    ComPtr<ABI::Windows::Foundation::Collections::IVector<ABI::Windows::Data::Json::IJsonValue *>> list;
    UINT32 count = 0;
    if (FAILED(assets->QueryInterface(IID_PPV_ARGS(&list))) || FAILED(list->get_Size(&count))) return false;
    for (UINT32 i = 0; i < count; i++)
        if (is_package(assets, i)) return true;
    return false;
}

static std::optional<Release> release_from(const std::string &json) {
    ComPtr<IJsonObjectStatics> reader;
    ComPtr<IJsonObject> told;
    ComPtr<IJsonArray> assets;
    Text tag, kind(RuntimeClass_Windows_Data_Json_JsonObject);
    if (FAILED(RoGetActivationFactory(kind.get(), IID_PPV_ARGS(&reader)))) return {};
    if (FAILED(reader->Parse(Text(widen(json)).get(), &told))) return {};
    if (FAILED(told->GetNamedString(Text(L"tag_name").get(), tag.put()))) return {};
    if (FAILED(told->GetNamedArray(Text(L"assets").get(), &assets))) return {};
    return Release{ version_in(tag.wide()), names_package(assets.Get()) };
}

static std::optional<std::string> verdict(const std::string &mine, const std::string &json) {
    std::optional<Release> release = release_from(json);
    if (!release) return {};
    std::optional<Numbers> ours = numbers(mine), theirs = numbers(release->version);
    if (!ours || !theirs) return {};
    return *theirs > *ours && release->has_package ? "manual " + release->version : "none";
}

static std::string read_answer(HINTERNET request) {
    std::string out;
    char piece[16384];
    DWORD got = 0;
    while (out.size() <= kLongestAnswer) {
        if (!WinHttpReadData(request, piece, sizeof(piece), &got)) return {};
        if (got == 0) return out;
        out.append(piece, got);
    }
    return {};
}

static bool was_answered(HINTERNET request) {
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpSendRequest(request, L"Accept: application/vnd.github+json", static_cast<DWORD>(-1), nullptr, 0, 0, 0)) return false;
    if (!WinHttpReceiveResponse(request, nullptr)) return false;
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr);
    return status == HTTP_STATUS_OK;
}

static std::string fetch_feed() {
    Door session(WinHttpOpen(L"Bloodflow", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0));
    if (!session || !WinHttpSetTimeouts(session, kPatienceMs, kPatienceMs, kPatienceMs, kPatienceMs)) return {};
    Door host(WinHttpConnect(session, kHost, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!host) return {};
    Door request(WinHttpOpenRequest(host, L"GET", kFeed, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE));
    return request && was_answered(request) ? read_answer(request) : std::string();
}

static std::string my_version() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    path = path.substr(0, path.rfind(L'\\')) + L"\\..\\version";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    char line[64];
    DWORD got = 0;
    ReadFile(file, line, sizeof(line), &got, nullptr);
    CloseHandle(file);
    std::string text(line, got);
    return text.substr(0, text.find_first_of("\r\n"));
}

static int check() {
    std::string json = fetch_feed();
    if (json.empty()) return fail("GitHub did not answer");
    std::optional<std::string> news = verdict(my_version(), json);
    if (!news) return fail("odd release");
    return say(STD_OUTPUT_HANDLE, *news + "\n") ? 0 : 1;
}

static int page() {
    INT_PTR opened = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", kPage, nullptr, nullptr, SW_SHOWNORMAL));
    return opened > 32 ? 0 : fail("no browser opened the page");
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    std::wstring verb = __argc == 2 ? __wargv[1] : L"";
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    if (verb == L"check") return check();
    if (verb == L"page") return page();
    say(STD_ERROR_HANDLE, "usage: bloodflow-update check | page\n");
    return 2;
}
