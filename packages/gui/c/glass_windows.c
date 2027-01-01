#define WIN32_LEAN_AND_MEAN

#include "wake_windows.h"

#include <windows.h>
#include <shobjidl.h>
#include <stdatomic.h>
#include <stdint.h>

void blood_win_wake_ui(void);

enum { SAVING_MS = 4000 };

static atomic_int rung;
static atomic_ulong window_thread;

static BOOL CALLBACK note_minimized(HWND window, LPARAM away) {
    if (IsWindowVisible(window) && IsIconic(window)) *(int *)away = 1;
    return TRUE;
}

static BOOL CALLBACK close_window(HWND window, LPARAM unused) {
    (void)unused;
    if (IsWindowVisible(window)) PostMessageW(window, WM_CLOSE, 0, 0);
    return TRUE;
}

static LRESULT CALLBACK hear_goodbye(HWND window, UINT message, WPARAM word, LPARAM more) {
    if (message == WM_CLOSE) return 0;
    if (message != WM_ENDSESSION || !word) return DefWindowProcW(window, message, word, more);
    EnumThreadWindows(atomic_load(&window_thread), close_window, 0);
    Sleep(SAVING_MS);
    return 0;
}

static DWORD WINAPI wait_for_goodbye(LPVOID unused) {
    (void)unused;
    WNDCLASSW kind = { .lpfnWndProc = hear_goodbye, .hInstance = GetModuleHandleW(NULL), .lpszClassName = L"BloodflowGoodbye" };
    MSG message;
    if (!RegisterClassW(&kind)) return 1;
    if (!CreateWindowExW(0, kind.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 0, 0, NULL, NULL, kind.hInstance, NULL)) return 1;
    while (GetMessageW(&message, NULL, 0, 0) > 0) DispatchMessageW(&message);
    return 0;
}

void bfl_glass_ring(void) {
    atomic_store(&rung, 1);
    blood_win_wake_ui();
}

int bfl_glass_rung(void) { return atomic_exchange(&rung, 0); }

void bfl_glass_settle(int32_t wake) {
    (void)wake;
    atomic_store(&window_thread, GetCurrentThreadId());
    HANDLE listener = CreateThread(NULL, 0, wait_for_goodbye, NULL, 0, NULL);
    if (listener) CloseHandle(listener);
    SetCurrentProcessExplicitAppUserModelID(L"DailyXplorer.Bloodflow");
}

void bfl_glass_keep_title_bar(void) {}

int bfl_glass_seen(void) {
    int away = 0;
    DWORD thread = atomic_load(&window_thread);
    if (thread) EnumThreadWindows(thread, note_minimized, (LPARAM)&away);
    return !away;
}

int bfl_glass_full(void) { return 0; }

int bfl_glass_leaving(void) { return GetSystemMetrics(SM_SHUTTINGDOWN) != 0; }
