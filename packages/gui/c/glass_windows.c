#define WIN32_LEAN_AND_MEAN

#include "wake_windows.h"

#include <windows.h>
#include <shobjidl.h>
#include <stdatomic.h>
#include <stdint.h>

void blood_win_wake_ui(void);

static atomic_int rung;
static atomic_ulong window_thread;

static BOOL CALLBACK note_minimized(HWND window, LPARAM away) {
    if (IsWindowVisible(window) && IsIconic(window)) *(int *)away = 1;
    return TRUE;
}

void bfl_glass_ring(void) {
    atomic_store(&rung, 1);
    blood_win_wake_ui();
}

int bfl_glass_rung(void) { return atomic_exchange(&rung, 0); }

void bfl_glass_settle(int32_t wake) {
    (void)wake;
    atomic_store(&window_thread, GetCurrentThreadId());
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
