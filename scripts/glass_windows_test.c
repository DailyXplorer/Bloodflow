#include "glass_windows.c"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

static int closes;

void blood_win_wake_ui(void) {}

static LRESULT CALLBACK count_closes(HWND window, UINT message, WPARAM word, LPARAM more) {
    if (message != WM_CLOSE) return DefWindowProcW(window, message, word, more);
    closes++;
    return 0;
}

static void open_window(DWORD look) {
    WNDCLASSW kind = { .lpfnWndProc = count_closes, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"GlassTest" };
    RegisterClassW(&kind);
    assert(CreateWindowExW(0, kind.lpszClassName, L"", look, 0, 0, 200, 100, NULL, NULL, kind.hInstance, NULL));
}

static void pump(DWORD ms) {
    ULONGLONG end = GetTickCount64() + ms;
    MSG message;
    while (GetTickCount64() < end) {
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        Sleep(5);
    }
}

static HWND find_listener(void) {
    HWND found = NULL;
    for (int i = 0; i < 400 && !found; i++) {
        found = FindWindowW(L"BloodflowGoodbye", NULL);
        pump(10);
    }
    return found;
}

static int answers(HWND window, UINT message, WPARAM word, DWORD_PTR *said) {
    return SendMessageTimeoutW(window, message, word, 0, SMTO_NORMAL, 500, said) != 0;
}

static void what_does_not_end_the_session_closes_nothing(HWND listener) {
    DWORD_PTR said = 0;
    assert(answers(listener, WM_QUERYENDSESSION, 0, &said) && said == TRUE);
    assert(answers(listener, WM_ENDSESSION, FALSE, &said));
    assert(answers(listener, WM_CLOSE, 0, &said) && IsWindow(listener));
    pump(200);
    assert(closes == 0);
}

static void the_end_of_the_session_closes_the_window_and_waits(HWND listener) {
    DWORD_PTR said = 0;
    ULONGLONG start = GetTickCount64();
    PostMessageW(listener, WM_ENDSESSION, TRUE, 0);
    pump(500);
    assert(closes == 1);
    assert(!answers(listener, WM_NULL, 0, &said));
    while (!answers(listener, WM_NULL, 0, &said)) assert(GetTickCount64() - start < 2 * SAVING_MS);
    assert(GetTickCount64() - start >= SAVING_MS);
    assert(closes == 1);
}

int main(void) {
    bfl_glass_settle(-1);
    open_window(WS_OVERLAPPEDWINDOW | WS_VISIBLE);
    open_window(WS_OVERLAPPEDWINDOW);
    HWND listener = find_listener();
    assert(listener && !IsWindowVisible(listener));
    what_does_not_end_the_session_closes_nothing(listener);
    the_end_of_the_session_closes_the_window_and_waits(listener);
    puts("checked that the end of a Windows session closes the window and waits for it");
    return 0;
}
