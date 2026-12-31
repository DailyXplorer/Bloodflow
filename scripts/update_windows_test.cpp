#define wWinMain bloodflow_update
#include "../windows/update.cpp"
#undef wWinMain

#undef NDEBUG
#include <cassert>
#include <cstdio>

static std::string release(const char *tag, const char *package) {
    return std::string(R"({"tag_name":")") + tag + R"(","assets":[{"name":"Bloodflow.dmg"},{"name":")" + package + R"("}]})";
}

static void check_versions() {
    assert((numbers("0.1.4") == Numbers{ 0, 1, 4 }));
    assert((numbers("1.2") == Numbers{ 1, 2 }));
    assert((numbers("1.2.3.4") == Numbers{ 1, 2, 3, 4 }));
    for (const char *odd : { "", "1", "1.", ".1", "1..2", "1.2.3.4.5", "1.2-beta", "1.1234567", "v1.2", "1.2 " }) assert(!numbers(odd));
}

static void check_verdicts() {
    assert(verdict("0.1.4", release("v0.1.5", "Bloodflow-setup.exe")) == "manual 0.1.5");
    assert(verdict("0.9.9", release("v0.10.0", "Bloodflow-setup.exe")) == "manual 0.10.0");
    assert(verdict("0.1.5", release("v0.1.5", "Bloodflow-setup.exe")) == "none");
    assert(verdict("0.2.0", release("v0.1.5", "Bloodflow-setup.exe")) == "none");
    assert(verdict("0.1.4", release("v0.1.5", "Bloodflow-amd64.deb")) == "none");
}

static void check_odd_answers() {
    assert(!verdict("0.1.4", ""));
    assert(!verdict("0.1.4", "<html>"));
    assert(!verdict("0.1.4", R"({"message":"rate limited"})"));
    assert(!verdict("0.1.4", release("nightly", "Bloodflow-setup.exe")));
    assert(!verdict("", release("v0.1.5", "Bloodflow-setup.exe")));
}

int wmain() {
    assert(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
    check_versions();
    check_verdicts();
    check_odd_answers();
    std::puts("checked update versions, verdicts and odd answers");
    return 0;
}
