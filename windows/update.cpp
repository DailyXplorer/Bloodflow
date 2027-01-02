#include <windows.h>
#include <bcrypt.h>
#include <objbase.h>
#include <roapi.h>
#include <shellapi.h>
#include <shlobj_core.h>
#include <windows.data.json.h>
#include <winhttp.h>
#include <winstring.h>
#include <wrl/client.h>

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

using ABI::Windows::Data::Json::IJsonArray;
using ABI::Windows::Data::Json::IJsonObject;
using ABI::Windows::Data::Json::IJsonObjectStatics;
using Microsoft::WRL::ComPtr;

#ifndef BLOODFLOW_FEED
#define BLOODFLOW_FEED "https://api.github.com/repos/DailyXplorer/Bloodflow/releases/latest"
#endif

#ifndef BLOODFLOW_DOWNLOADS
#define BLOODFLOW_DOWNLOADS "https://github.com/DailyXplorer/Bloodflow/releases/download"
#endif

#ifndef UPDATE_KEY
#define UPDATE_KEY ""
#endif

static constexpr wchar_t kPage[] = L"https://github.com/DailyXplorer/Bloodflow/releases/latest";
static constexpr char kPackage[] = "Bloodflow-setup.exe";
static constexpr char kList[] = "Bloodflow-update.txt";
static constexpr char kPart[] = "Bloodflow-setup.part";
static constexpr int kPatienceMs = 30000;
static constexpr size_t kLongestAnswer = 4 << 20;
static constexpr size_t kDigestDigits = 64;
static constexpr size_t kSignatureDigits = 128;

struct Release {
    std::string version;
    bool has_package = false;
    bool has_list = false;
};

using Numbers = std::vector<int>;
using Bytes = std::vector<BYTE>;
using Take = std::function<bool(const char *piece, DWORD size, DWORD whole)>;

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

class File {
  public:
    File(const std::wstring &path, DWORD access, DWORD share, DWORD how) : held_(CreateFileW(path.c_str(), access, share, nullptr, how, 0, nullptr)) {}
    File(const File &) = delete;
    File &operator=(const File &) = delete;
    ~File() { if (is_open()) CloseHandle(held_); }

    bool is_open() const { return held_ != INVALID_HANDLE_VALUE; }
    bool write(const char *piece, DWORD size) {
        DWORD sent = 0;
        return WriteFile(held_, piece, size, &sent, nullptr) && sent == size;
    }
    std::string read() {
        std::string out;
        char piece[16384];
        DWORD got = 0;
        while (is_open() && ReadFile(held_, piece, sizeof(piece), &got, nullptr) && got) out.append(piece, got);
        return out;
    }

  private:
    HANDLE held_;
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

static std::wstring asset_name(IJsonArray *assets, UINT32 at) {
    ComPtr<IJsonObject> asset;
    Text name;
    if (FAILED(assets->GetObjectAt(at, &asset)) || FAILED(asset->GetNamedString(Text(L"name").get(), name.put()))) return {};
    return name.wide();
}

static bool names_file(IJsonArray *assets, const std::string &file) {
    ComPtr<ABI::Windows::Foundation::Collections::IVector<ABI::Windows::Data::Json::IJsonValue *>> list;
    UINT32 count = 0;
    if (FAILED(assets->QueryInterface(IID_PPV_ARGS(&list))) || FAILED(list->get_Size(&count))) return false;
    for (UINT32 i = 0; i < count; i++)
        if (asset_name(assets, i) == widen(file)) return true;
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
    return Release{ version_in(tag.wide()), names_file(assets.Get(), kPackage), names_file(assets.Get(), kList) };
}

static bool is_newer(const std::string &theirs, const std::string &mine) {
    std::optional<Numbers> ours = numbers(mine), other = numbers(theirs);
    return ours && other && *other > *ours;
}

static std::optional<std::string> verdict(const std::string &mine, const std::string &json, bool replaceable) {
    std::optional<Release> release = release_from(json);
    if (!release || !numbers(mine) || !numbers(release->version)) return {};
    if (!is_newer(release->version, mine) || !release->has_package) return "none";
    return (replaceable && release->has_list ? "offer " : "manual ") + release->version;
}

static Bytes from_hex(const std::string &digits) {
    Bytes out;
    for (size_t i = 0; i + 1 < digits.size(); i += 2) {
        std::string pair = digits.substr(i, 2);
        if (pair.find_first_not_of("0123456789abcdef") != std::string::npos) return {};
        out.push_back(static_cast<BYTE>(std::stoi(pair, nullptr, 16)));
    }
    return out;
}

static Bytes digest_of(const std::string &text) {
    Bytes out(kDigestDigits / 2);
    PUCHAR from = reinterpret_cast<PUCHAR>(const_cast<char *>(text.data()));
    NTSTATUS rc = BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, from, static_cast<ULONG>(text.size()), out.data(), static_cast<ULONG>(out.size()));
    return BCRYPT_SUCCESS(rc) ? out : Bytes();
}

static bool is_signed(const std::string &text, Bytes mark, const std::string &trusted) {
    struct { BCRYPT_ECCKEY_BLOB head; BYTE point[64]; } blob = { { BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32 }, {} };
    Bytes point = from_hex(trusted), sum = digest_of(text);
    if (point.size() != 1 + sizeof(blob.point) || mark.size() != kSignatureDigits / 2) return false;
    std::copy(point.begin() + 1, point.end(), blob.point);
    BCRYPT_KEY_HANDLE key = nullptr;
    PUCHAR raw = reinterpret_cast<PUCHAR>(&blob);
    if (!BCRYPT_SUCCESS(BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, raw, sizeof(blob), 0))) return false;
    NTSTATUS rc = BCryptVerifySignature(key, nullptr, sum.data(), static_cast<ULONG>(sum.size()), mark.data(), static_cast<ULONG>(mark.size()), 0);
    BCryptDestroyKey(key);
    return BCRYPT_SUCCESS(rc);
}

static std::string signed_part(const std::string &list, const std::string &trusted) {
    if (list.size() <= kSignatureDigits + 1 || list.back() != '\n') return {};
    std::string text = list.substr(0, list.size() - kSignatureDigits - 1);
    return is_signed(text, from_hex(list.substr(text.size(), kSignatureDigits)), trusted) ? text : std::string();
}

static Bytes promised_digest(const std::string &list, const std::string &version, const std::string &trusted = UPDATE_KEY) {
    std::string text = signed_part(list, trusted);
    if (text.rfind("Bloodflow " + version + "\n", 0) != 0) return {};
    size_t at = text.find(std::string("  ") + kPackage + "\n");
    return at == std::string::npos || at < kDigestDigits ? Bytes() : from_hex(text.substr(at - kDigestDigits, kDigestDigits));
}

static std::string listed_version(const std::string &list) {
    std::string line = list.substr(0, list.find('\n'));
    return line.substr(std::min(line.size(), sizeof("Bloodflow ") - 1));
}

static DWORD number_in(HINTERNET request, DWORD what) {
    DWORD value = 0, size = sizeof(value);
    return WinHttpQueryHeaders(request, what | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &value, &size, nullptr) ? value : 0;
}

static bool read_answer(HINTERNET request, const Take &take) {
    char piece[16384];
    DWORD got = 0, whole = number_in(request, WINHTTP_QUERY_CONTENT_LENGTH);
    do {
        if (!WinHttpReadData(request, piece, sizeof(piece), &got)) return false;
        if (got && !take(piece, got, whole)) return false;
    } while (got);
    return true;
}

static bool was_answered(HINTERNET request) {
    if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0)) return false;
    return WinHttpReceiveResponse(request, nullptr) && number_in(request, WINHTTP_QUERY_STATUS_CODE) == HTTP_STATUS_OK;
}

static bool visit(const std::string &address, const Take &take) {
    wchar_t host[256], path[2048];
    std::wstring url = widen(address);
    URL_COMPONENTS parts = {};
    parts.dwStructSize = sizeof(parts);
    parts.lpszHostName = host;
    parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) return false;
    Door session(WinHttpOpen(L"Bloodflow", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0));
    if (!session || !WinHttpSetTimeouts(session, kPatienceMs, kPatienceMs, kPatienceMs, kPatienceMs)) return false;
    Door server(WinHttpConnect(session, host, parts.nPort, 0));
    if (!server) return false;
    DWORD sealed = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    Door request(WinHttpOpenRequest(server, L"GET", path, nullptr, nullptr, nullptr, sealed));
    return request && was_answered(request) && read_answer(request, take);
}

static std::string read_page(const std::string &address) {
    std::string out;
    bool good = visit(address, [&out](const char *piece, DWORD size, DWORD) {
        out.append(piece, size);
        return out.size() <= kLongestAnswer;
    });
    return good ? out : std::string();
}

static bool carry(const std::string &address, const std::wstring &into) {
    File file(into, GENERIC_WRITE, 0, CREATE_ALWAYS);
    unsigned long long got = 0, told = 0;
    return file.is_open() && visit(address, [&](const char *piece, DWORD size, DWORD whole) {
        got += size;
        unsigned long long percent = whole ? got * 100 / whole : 0;
        bool heard = percent == told || say(STD_OUTPUT_HANDLE, std::to_string(percent) + "\n");
        told = percent;
        return heard && file.write(piece, size);
    });
}

static std::wstring bin_dir() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path.substr(0, path.rfind(L'\\'));
}

static std::wstring shelf() {
    std::wstring local(32768, L'\0');
    local.resize(GetEnvironmentVariableW(L"LOCALAPPDATA", local.data(), static_cast<DWORD>(local.size())));
    return local + L"\\bloodflow\\update";
}

static std::wstring kept(const char *file) { return shelf() + L"\\" + widen(file); }

static std::string read_file(const std::wstring &path) { return File(path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING).read(); }

static void clear_shelf() {
    DeleteFileW(kept(kPart).c_str());
    DeleteFileW(kept(kPackage).c_str());
    DeleteFileW(kept(kList).c_str());
    RemoveDirectoryW(shelf().c_str());
}

static std::string my_version() {
    std::string text = read_file(bin_dir() + L"\\..\\version");
    return text.substr(0, text.find_first_of("\r\n"));
}

static bool can_replace() {
    return !std::string(UPDATE_KEY).empty() && GetFileAttributesW((bin_dir() + L"\\..\\unins000.exe").c_str()) != INVALID_FILE_ATTRIBUTES;
}

static bool is_kept(const std::string &version) {
    Bytes promised = promised_digest(read_file(kept(kList)), version);
    return !promised.empty() && digest_of(read_file(kept(kPackage))) == promised;
}

static std::optional<std::string> ask_feed() {
    std::string json = read_page(BLOODFLOW_FEED);
    return json.empty() ? std::nullopt : verdict(my_version(), json, can_replace());
}

static std::string offered(const std::string &news) { return news.rfind("offer ", 0) == 0 ? news.substr(6) : std::string(); }

static int check() {
    std::optional<std::string> news = ask_feed();
    if (!news) return fail("GitHub gave no clear answer");
    if (*news == "none") clear_shelf();
    std::string version = offered(*news);
    if (!version.empty() && is_kept(version)) news = "ready " + version;
    return say(STD_OUTPUT_HANDLE, *news + "\n") ? 0 : 1;
}

static bool bring(const std::string &version) {
    std::string folder = std::string(BLOODFLOW_DOWNLOADS) + "/v" + version + "/";
    std::string list = read_page(folder + kList);
    if (promised_digest(list, version).empty()) return false;
    SHCreateDirectoryExW(nullptr, shelf().c_str(), nullptr);
    if (!carry(folder + kPackage, kept(kPart)) || digest_of(read_file(kept(kPart))) != promised_digest(list, version)) return false;
    if (!MoveFileExW(kept(kPart).c_str(), kept(kPackage).c_str(), MOVEFILE_REPLACE_EXISTING)) return false;
    if (!File(kept(kList), GENERIC_WRITE, 0, CREATE_ALWAYS).write(list.data(), static_cast<DWORD>(list.size()))) return false;
    return is_kept(version);
}

static int fetch() {
    std::string version = offered(ask_feed().value_or(""));
    if (version.empty()) return fail("nothing to download");
    if (!is_kept(version) && !bring(version)) return fail("the download is not the one that was signed");
    return say(STD_OUTPUT_HANDLE, "ready " + version + "\n") ? 0 : 1;
}

static bool is_running(const wchar_t *program) {
    File file(bin_dir() + L"\\" + program, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, OPEN_EXISTING);
    return !file.is_open() && GetLastError() == ERROR_SHARING_VIOLATION;
}

static bool is_setup_running() {
    HANDLE one = OpenMutexW(SYNCHRONIZE, FALSE, L"BloodflowSetup");
    if (one) CloseHandle(one);
    return one != nullptr;
}

static bool is_waiting() {
    std::string version = listed_version(read_file(kept(kList)));
    return is_newer(version, my_version()) && can_replace() && is_kept(version) && !is_running(L"bloodflow.exe") && !is_setup_running();
}

static bool start_setup(const wchar_t *more) {
    std::wstring setup = kept(kPackage);
    std::wstring order = L"\"" + setup + L"\" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /NOCLOSEAPPLICATIONS /UPDATE=1" + more;
    STARTUPINFOW look = {};
    look.cb = sizeof(look);
    PROCESS_INFORMATION born = {};
    if (!CreateProcessW(setup.c_str(), order.data(), nullptr, nullptr, FALSE, 0, nullptr, shelf().c_str(), &look, &born)) return false;
    CloseHandle(born.hThread);
    CloseHandle(born.hProcess);
    return true;
}

static int install(const wchar_t *more) {
    File held(kept(kPackage), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING);
    if (!is_waiting() || !start_setup(more)) return fail("nothing was installed");
    return say(STD_OUTPUT_HANDLE, "done\n") ? 0 : 1;
}

static int page() {
    INT_PTR opened = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", kPage, nullptr, nullptr, SW_SHOWNORMAL));
    return opened > 32 ? 0 : fail("no browser opened the page");
}

static int run(const std::wstring &verb) {
    if (verb == L"check") return check();
    if (verb == L"fetch") return fetch();
    if (verb == L"install") return install(L" /REOPEN=1");
    if (verb == L"finish") return install(L"");
    if (verb == L"page") return page();
    say(STD_ERROR_HANDLE, "usage: bloodflow-update check | fetch | install | finish | page\n");
    return 2;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    return run(__argc == 2 ? __wargv[1] : L"");
}
