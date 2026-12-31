#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LONGEST = 1 << 22, LAST_SHOWN = 6000, OPEN_MS = 30000, CLOSE_MS = 60000 };

static struct {
    SRWLOCK lock;
    HANDLE from;
    size_t size;
    char text[LONGEST + 1];
} screen = { .lock = SRWLOCK_INIT };

static void check(int good, const char *trouble) {
    if (good) return;
    fprintf(stderr, "console_windows_test: %s (error %lu)\n", trouble, GetLastError());
    AcquireSRWLockShared(&screen.lock);
    size_t shown = screen.size < LAST_SHOWN ? screen.size : LAST_SHOWN;
    fwrite(screen.text + screen.size - shown, 1, shown, stderr);
    exit(1);
}

static DWORD WINAPI read_screen(LPVOID unused) {
    (void)unused;
    char piece[4096];
    DWORD got = 0;
    while (ReadFile(screen.from, piece, sizeof(piece), &got, NULL) && got > 0) {
        AcquireSRWLockExclusive(&screen.lock);
        if (screen.size + got <= LONGEST) {
            memcpy(screen.text + screen.size, piece, got);
            screen.size += got;
        }
        ReleaseSRWLockExclusive(&screen.lock);
    }
    return 0;
}

static int shows(const char *wanted) {
    AcquireSRWLockShared(&screen.lock);
    int found = strstr(screen.text, wanted) != NULL;
    ReleaseSRWLockShared(&screen.lock);
    return found;
}

static int comes_to_show(const char *wanted) {
    for (int waited = 0; waited < OPEN_MS; waited += 50) {
        if (shows(wanted)) return 1;
        Sleep(50);
    }
    return 0;
}

static HPCON open_console(HANDLE *keys) {
    HANDLE keys_out = NULL, screen_in = NULL;
    HPCON console = NULL;
    check(CreatePipe(&keys_out, keys, NULL, 0) && CreatePipe(&screen.from, &screen_in, NULL, 0), "no pipes");
    check(SUCCEEDED(CreatePseudoConsole((COORD){ 120, 36 }, keys_out, screen_in, 0, &console)), "no console");
    CloseHandle(keys_out);
    CloseHandle(screen_in);
    CloseHandle(CreateThread(NULL, 0, read_screen, NULL, 0, NULL));
    return console;
}

static HANDLE start_in(HPCON console, const wchar_t *program) {
    static wchar_t line[32768];
    STARTUPINFOEXW how = { .StartupInfo = { .cb = sizeof(how), .dwFlags = STARTF_USESTDHANDLES } };
    PROCESS_INFORMATION app = { 0 };
    SIZE_T size = 0;
    check(swprintf(line, ARRAYSIZE(line), L"\"%ls\"", program) > 0, "the path is too long");
    InitializeProcThreadAttributeList(NULL, 1, 0, &size);
    how.lpAttributeList = malloc(size);
    check(how.lpAttributeList && InitializeProcThreadAttributeList(how.lpAttributeList, 1, 0, &size), "no list");
    check(UpdateProcThreadAttribute(how.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, console, sizeof(console), NULL, NULL), "no attribute");
    check(CreateProcessW(program, line, NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT, NULL, NULL, &how.StartupInfo, &app), "the app does not start");
    CloseHandle(app.hThread);
    return app.hProcess;
}

static void forget_the_calling_shell(void) {
    SetEnvironmentVariableW(L"TERM", NULL);
    SetEnvironmentVariableW(L"COLORTERM", NULL);
}

static void press(HANDLE keys, const char *key) {
    DWORD sent = 0;
    check(WriteFile(keys, key, (DWORD)strlen(key), &sent, NULL), "a key was not sent");
    Sleep(300);
}

int wmain(int count, wchar_t **words) {
    HANDLE keys = NULL;
    DWORD code = 1;
    check(count == 2, "usage: console_windows_test PROGRAM");
    forget_the_calling_shell();
    HPCON console = open_console(&keys);
    HANDLE app = start_in(console, words[1]);
    check(comes_to_show("QUEUE"), "the app draws nothing");
    check(comes_to_show("38;2;"), "the app does not use full colour");
    press(keys, "\x0b");
    check(comes_to_show("^K"), "Ctrl+K opens no palette, or the palette names other keys");
    press(keys, "\x1b");
    press(keys, "+");
    press(keys, "q");
    check(WaitForSingleObject(app, CLOSE_MS) == WAIT_OBJECT_0, "the app does not close with q");
    check(GetExitCodeProcess(app, &code) && code == 0, "the app closes with an error");
    puts("checked the terminal app: draws, uses full colour, hears its keys and closes");
    return 0;
}
