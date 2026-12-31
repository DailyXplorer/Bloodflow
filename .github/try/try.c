#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static wchar_t me[MAX_PATH];

static int child(const wchar_t *how, int fixed) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (fixed) for (DWORD each = STD_INPUT_HANDLE; each >= STD_ERROR_HANDLE; each--) SetHandleInformation(GetStdHandle(each), HANDLE_FLAG_INHERIT, 0);
    INT_PTR r = !wcscmp(how, L"exe") ? (INT_PTR)ShellExecuteW(NULL, L"open", me, L"sleeper", NULL, SW_SHOWNORMAL)
                                     : (INT_PTR)ShellExecuteW(NULL, L"open", L"https://example.com/", NULL, NULL, SW_SHOWNORMAL);
    return r > 32 ? 0 : (int)r + 100;
}

int wmain(int n, wchar_t **a) {
    GetModuleFileNameW(NULL, me, MAX_PATH);
    if (n > 1 && !wcscmp(a[1], L"sleeper")) { Sleep(12000); return 0; }
    if (n > 3 && !wcscmp(a[1], L"child")) return child(a[2], a[3][0] == L'1');
    SECURITY_ATTRIBUTES may = { sizeof(may), NULL, TRUE };
    HANDLE out, in;
    CreatePipe(&out, &in, &may, 0);
    SetHandleInformation(out, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW how = { .cb = sizeof(how), .dwFlags = STARTF_USESTDHANDLES, .hStdOutput = in, .hStdError = in };
    PROCESS_INFORMATION p;
    wchar_t line[1000];
    swprintf(line, 1000, L"\"%ls\" child %ls %ls", me, a[1], a[2]);
    ULONGLONG t = GetTickCount64();
    CreateProcessW(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &how, &p);
    CloseHandle(in);
    WaitForSingleObject(p.hProcess, INFINITE);
    DWORD code; GetExitCodeProcess(p.hProcess, &code);
    printf("%ls fixed=%ls: helper ended in %llu ms with %lu", a[1], a[2], GetTickCount64() - t, code); fflush(stdout);
    char b[100]; DWORD got;
    while (ReadFile(out, b, 100, &got, NULL) && got) {}
    printf(", its output ended after %llu ms\n", GetTickCount64() - t);
    return 0;
}
