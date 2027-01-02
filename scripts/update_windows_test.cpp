#define wWinMain bloodflow_update
#include "../windows/update.cpp"
#undef wWinMain

#undef NDEBUG
#include <cassert>
#include <cstdio>

static const std::string kTrusted = "04c7104c093e7153cf9b973dff0d320f24857cb08e6453048540fc22057fc964a82b4b055cef8dd2d097e1eaedc36b526f860d615d5672b55279acb2df9c57eed3";
static const std::string kSigned =
    "Bloodflow 1.0.10\n"
    "5cde0341bed50b16badda3fa646660ee763beb3c3eb62bbdee43d5911bc5e12a  Bloodflow-setup.exe\n"
    "1fa553188056d54b221eeddbddd7aa7fcd53b44fa8b8e419e452ebf3b4ef35d8  Bloodflow.dmg\n"
    "9872c7c9ccbc1cad6b9b08b28e2ac6a0bee8fae1028c47c472998bb7120aa9aea3b69da13ae86eef577161e2cfdc0a2718f04b48dee7ea4c33ea4ce1c68c81fc\n";

static std::string release(const char *tag, const char *package, const char *list = "Bloodflow-update.txt") {
    return std::string(R"({"tag_name":")") + tag + R"(","assets":[{"name":")" + list + R"("},{"name":")" + package + R"("}]})";
}

static void check_versions() {
    assert((numbers("0.1.4") == Numbers{ 0, 1, 4 }));
    assert((numbers("1.2") == Numbers{ 1, 2 }));
    assert((numbers("1.2.3.4") == Numbers{ 1, 2, 3, 4 }));
    for (const char *odd : { "", "1", "1.", ".1", "1..2", "1.2.3.4.5", "1.2-beta", "1.1234567", "v1.2", "1.2 " }) assert(!numbers(odd));
}

static void check_verdicts() {
    assert(verdict("0.1.4", release("v0.1.5", "Bloodflow-setup.exe"), true) == "offer 0.1.5");
    assert(verdict("0.9.9", release("v0.10.0", "Bloodflow-setup.exe"), true) == "offer 0.10.0");
    assert(verdict("0.1.4", release("v0.1.5", "Bloodflow-setup.exe"), false) == "manual 0.1.5");
    assert(verdict("0.1.4", release("v0.1.5", "Bloodflow-setup.exe", "notes.txt"), true) == "manual 0.1.5");
    assert(verdict("0.1.5", release("v0.1.5", "Bloodflow-setup.exe"), true) == "none");
    assert(verdict("0.2.0", release("v0.1.5", "Bloodflow-setup.exe"), true) == "none");
    assert(verdict("0.1.4", release("v0.1.5", "Bloodflow-amd64.deb"), true) == "none");
}

static void check_odd_answers() {
    assert(!verdict("0.1.4", "", true));
    assert(!verdict("0.1.4", "<html>", true));
    assert(!verdict("0.1.4", R"({"message":"rate limited"})", true));
    assert(!verdict("0.1.4", release("nightly", "Bloodflow-setup.exe"), true));
    assert(!verdict("", release("v0.1.5", "Bloodflow-setup.exe"), true));
}

static std::string changed(size_t at, char into) {
    std::string out = kSigned;
    assert(out[at] != into);
    out[at] = into;
    return out;
}

static void check_lists() {
    size_t digest = kSigned.find("\n") + 1, mark = kSigned.size() - kSignatureDigits - 1;
    assert(listed_version(kSigned) == "1.0.10" && listed_version("").empty());
    assert(promised_digest(kSigned, "1.0.10", kTrusted) == digest_of("a setup\n"));
    assert(promised_digest(kSigned, "1.0.11", kTrusted).empty());
    assert(promised_digest(changed(digest, 'x'), "1.0.10", kTrusted).empty());
    assert(promised_digest(changed(mark, 'x'), "1.0.10", kTrusted).empty());
    assert(promised_digest(changed(mark, kSigned[mark] == '0' ? '1' : '0'), "1.0.10", kTrusted).empty());
    assert(promised_digest(kSigned.substr(0, mark), "1.0.10", kTrusted).empty());
    assert(promised_digest("", "1.0.10", kTrusted).empty() && promised_digest(kSigned, "1.0.10", "").empty());
    std::string stranger = kTrusted;
    std::swap(stranger[2], stranger[3]);
    assert(promised_digest(kSigned, "1.0.10", stranger).empty());
}

int wmain() {
    assert(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
    check_versions();
    check_verdicts();
    check_odd_answers();
    check_lists();
    std::puts("checked update versions, verdicts, odd answers and signed lists");
    return 0;
}
