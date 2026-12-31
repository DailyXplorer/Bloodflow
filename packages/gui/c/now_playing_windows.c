#define WIN32_LEAN_AND_MEAN

#include "now_playing.h"
#include "wake_windows.h"

#include <windows.h>
#include <objbase.h>
#include <roapi.h>
#include <shcore.h>
#include <shlwapi.h>
#include <stdlib.h>
#include <string.h>
#include <systemmediatransportcontrolsinterop.h>
#include <windows.media.h>
#include <windows.storage.streams.h>
#include <winstring.h>

enum { ORDERS_KEPT = 16, REFRESH_MS = 5000, MS_100NS = 10000, BITMAP_HEAD = 54 };

typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControls Controls;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControls2 Controls2;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsDisplayUpdater Updater;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsTimelineProperties Timeline;
typedef __x_ABI_CWindows_CMedia_CISystemMediaTransportControlsButtonPressedEventArgs PressFacts;
typedef __x_ABI_CWindows_CMedia_CIPlaybackPositionChangeRequestedEventArgs SeekFacts;
typedef __x_ABI_CWindows_CMedia_CIMusicDisplayProperties Music;
typedef __x_ABI_CWindows_CMedia_CIMusicDisplayProperties2 Music2;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStream Bytes;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReference Picture;
typedef __x_ABI_CWindows_CStorage_CStreams_CIRandomAccessStreamReferenceStatics Pictures;
typedef __x_ABI_CWindows_CFoundation_CTimeSpan Span;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgs PressEar;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CSystemMediaTransportControlsButtonPressedEventArgsVtbl PressEarTable;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CPlaybackPositionChangeRequestedEventArgs SeekEar;
typedef __FITypedEventHandler_2_Windows__CMedia__CSystemMediaTransportControls_Windows__CMedia__CPlaybackPositionChangeRequestedEventArgsVtbl SeekEarTable;

static const GUID kUnknown = { 0x00000000, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID kAgile = { 0x94ea2b94, 0xe9cc, 0x49e0, { 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90 } };
static const GUID kInterop = { 0xddb0472d, 0xc911, 0x4a1f, { 0x86, 0xd9, 0xdc, 0x3d, 0x71, 0xa9, 0x5f, 0x5a } };
static const GUID kControls = { 0x99fa3ff4, 0x1742, 0x42a6, { 0x90, 0x2e, 0x08, 0x7d, 0x41, 0xf9, 0x65, 0xec } };
static const GUID kControls2 = { 0xea98d2f6, 0x7f3c, 0x4af2, { 0xa5, 0x86, 0x72, 0x88, 0x98, 0x08, 0xef, 0xb1 } };
static const GUID kTimeline = { 0x5125316a, 0xc3a2, 0x475b, { 0x85, 0x07, 0x93, 0x53, 0x4d, 0xc8, 0x8f, 0x15 } };
static const GUID kMusic2 = { 0x00368462, 0x97d3, 0x44b9, { 0xb0, 0x0f, 0x00, 0x8a, 0xfc, 0xef, 0xaf, 0x18 } };
static const GUID kBytes = { 0x905a0fe1, 0xbc53, 0x11df, { 0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda } };
static const GUID kPictures = { 0x857309dc, 0x3fbf, 0x4e7d, { 0x98, 0x6f, 0xef, 0x3b, 0x1a, 0x07, 0xa9, 0x64 } };
static const GUID kPressEar = { 0x0557e996, 0x7b23, 0x5bae, { 0xaa, 0x81, 0xea, 0x0d, 0x67, 0x11, 0x43, 0xa4 } };
static const GUID kSeekEar = { 0x44e34f15, 0xbdc0, 0x50a7, { 0xac, 0xe4, 0x39, 0xe9, 0x1f, 0xb7, 0x53, 0xf1 } };

typedef struct {
    HSTRING title, artist, album;
} Names;

static struct {
    SRWLOCK lock;
    BflNowOrder orders[ORDERS_KEPT];
    uint32_t count, allows;
    int32_t open;
} desk = { .lock = SRWLOCK_INIT };

static struct {
    HWND window;
    int32_t joined, repaint;
    Controls *controls;
    Controls2 *controls2;
    Updater *updater;
    Picture *art;
    Names names;
    EventRegistrationToken press, seek;
    BflNowFacts facts;
    ULONGLONG shown_at;
} center;

static void drop(void *face) {
    IUnknown *known = (IUnknown *)face;
    if (known) known->lpVtbl->Release(known);
}

static HSTRING name_of(const wchar_t *text) {
    HSTRING out = NULL;
    WindowsCreateString(text, (UINT32)wcslen(text), &out);
    return out;
}

static HSTRING text_of(const uint8_t *utf8, size_t len) {
    HSTRING out = NULL;
    int wide = len > 0 && len < INT32_MAX ? MultiByteToWideChar(CP_UTF8, 0, (const char *)utf8, (int)len, NULL, 0) : 0;
    wchar_t *text = wide > 0 ? (wchar_t *)malloc((size_t)wide * sizeof(wchar_t)) : NULL;
    if (!text) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, (const char *)utf8, (int)len, text, wide);
    WindowsCreateString(text, (UINT32)wide, &out);
    free(text);
    return out;
}

static void *factory_of(const wchar_t *name, REFIID face) {
    void *out = NULL;
    HSTRING text = name_of(name);
    HRESULT hr = RoGetActivationFactory(text, face, &out);
    WindowsDeleteString(text);
    return SUCCEEDED(hr) ? out : NULL;
}

static void *face_of(void *from, REFIID face) {
    void *out = NULL;
    IUnknown *known = (IUnknown *)from;
    if (known) known->lpVtbl->QueryInterface(known, face, &out);
    return out;
}

static void push_order(uint32_t kind, uint32_t needs, uint64_t pos_ms) {
    AcquireSRWLockExclusive(&desk.lock);
    int32_t taken = desk.open && (desk.allows & needs) && desk.count < ORDERS_KEPT;
    if (taken) desk.orders[desk.count++] = (BflNowOrder){ .pos_ms = pos_ms, .kind = kind };
    ReleaseSRWLockExclusive(&desk.lock);
    if (taken) bfl_glass_ring();
}

static void set_desk(int32_t open, uint32_t allows) {
    AcquireSRWLockExclusive(&desk.lock);
    if (open != desk.open) desk.count = 0;
    desk.open = open;
    desk.allows = allows;
    ReleaseSRWLockExclusive(&desk.lock);
}

static HRESULT answer_query(void *me, REFIID face, const GUID *own, void **out) {
    int32_t known = IsEqualGUID(face, own) || IsEqualGUID(face, &kUnknown) || IsEqualGUID(face, &kAgile);
    *out = known ? me : NULL;
    return known ? S_OK : E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE press_query(PressEar *me, REFIID face, void **out) { return answer_query(me, face, &kPressEar, out); }
static HRESULT STDMETHODCALLTYPE seek_query(SeekEar *me, REFIID face, void **out) { return answer_query(me, face, &kSeekEar, out); }
static ULONG STDMETHODCALLTYPE press_count(PressEar *me) { (void)me; return 1; }
static ULONG STDMETHODCALLTYPE seek_count(SeekEar *me) { (void)me; return 1; }

static const struct {
    __x_ABI_CWindows_CMedia_CSystemMediaTransportControlsButton button;
    uint32_t kind, needs;
} keys[] = {
    { SystemMediaTransportControlsButton_Play, BFL_ORDER_PLAY, BFL_CAN_PLAY },
    { SystemMediaTransportControlsButton_Pause, BFL_ORDER_PAUSE, BFL_CAN_PLAY },
    { SystemMediaTransportControlsButton_Stop, BFL_ORDER_PAUSE, BFL_CAN_PLAY },
    { SystemMediaTransportControlsButton_Next, BFL_ORDER_NEXT, BFL_CAN_NEXT },
    { SystemMediaTransportControlsButton_Previous, BFL_ORDER_PREV, BFL_CAN_PREV },
};

static HRESULT STDMETHODCALLTYPE on_press(PressEar *me, Controls *from, PressFacts *facts) {
    (void)me;
    (void)from;
    __x_ABI_CWindows_CMedia_CSystemMediaTransportControlsButton button;
    if (FAILED(facts->lpVtbl->get_Button(facts, &button))) return S_OK;
    for (size_t i = 0; i < ARRAYSIZE(keys); i++)
        if (keys[i].button == button) push_order(keys[i].kind, keys[i].needs, 0);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE on_seek(SeekEar *me, Controls *from, SeekFacts *facts) {
    (void)me;
    (void)from;
    Span at = { -1 };
    if (SUCCEEDED(facts->lpVtbl->get_RequestedPlaybackPosition(facts, &at)) && at.Duration >= 0)
        push_order(BFL_ORDER_SEEK, BFL_CAN_SEEK, (uint64_t)at.Duration / MS_100NS);
    return S_OK;
}

static PressEarTable press_table = { press_query, press_count, press_count, on_press };
static SeekEarTable seek_table = { seek_query, seek_count, seek_count, on_seek };
static PressEar press_ear = { &press_table };
static SeekEar seek_ear = { &seek_table };

static int32_t is_playing(void) { return center.facts.state == BFL_NOW_PLAYING; }

static uint64_t place_ms(void) {
    uint64_t at = center.facts.pos_ms + (is_playing() ? GetTickCount64() - center.shown_at : 0);
    return center.facts.dur_ms > 0 && at > center.facts.dur_ms ? center.facts.dur_ms : at;
}

static Span span_of(uint64_t ms) { return (Span){ (INT64)(ms * MS_100NS) }; }

static Timeline *new_timeline(void) {
    IInspectable *raw = NULL;
    HSTRING name = name_of(L"Windows.Media.SystemMediaTransportControlsTimelineProperties");
    RoActivateInstance(name, &raw);
    WindowsDeleteString(name);
    Timeline *t = (Timeline *)face_of(raw, &kTimeline);
    drop(raw);
    return t;
}

static void show_place(void) {
    Timeline *t = center.controls2 ? new_timeline() : NULL;
    if (!t) return;
    uint64_t now = place_ms();
    int32_t free_to_seek = (center.facts.allows & BFL_CAN_SEEK) != 0;
    t->lpVtbl->put_StartTime(t, span_of(0));
    t->lpVtbl->put_EndTime(t, span_of(center.facts.dur_ms));
    t->lpVtbl->put_MinSeekTime(t, span_of(free_to_seek ? 0 : now));
    t->lpVtbl->put_MaxSeekTime(t, span_of(free_to_seek ? center.facts.dur_ms : now));
    t->lpVtbl->put_Position(t, span_of(now));
    center.controls2->lpVtbl->UpdateTimelineProperties(center.controls2, t);
    drop(t);
}

static LRESULT CALLBACK on_message(HWND window, UINT what, WPARAM a, LPARAM b) {
    if (what != WM_TIMER) return DefWindowProcW(window, what, a, b);
    show_place();
    return 0;
}

static HWND open_window(void) {
    WNDCLASSEXW look = {
        .cbSize = sizeof(look),
        .lpfnWndProc = on_message,
        .hInstance = GetModuleHandleW(NULL),
        .lpszClassName = L"BloodflowMediaKeys",
    };
    RegisterClassExW(&look);
    return CreateWindowExW(0, look.lpszClassName, L"Bloodflow", 0, 0, 0, 0, 0, NULL, NULL, look.hInstance, NULL);
}

static Controls *controls_of(HWND window) {
    void *out = NULL;
    ISystemMediaTransportControlsInterop *interop = window ? factory_of(L"Windows.Media.SystemMediaTransportControls", &kInterop) : NULL;
    if (!interop) return NULL;
    HRESULT hr = interop->lpVtbl->GetForWindow(interop, window, &kControls, &out);
    drop(interop);
    return SUCCEEDED(hr) ? (Controls *)out : NULL;
}

static void listen_to(Controls *c, Controls2 *c2) {
    c->lpVtbl->put_IsEnabled(c, FALSE);
    c->lpVtbl->add_ButtonPressed(c, &press_ear, &center.press);
    if (c2) c2->lpVtbl->add_PlaybackPositionChangeRequested(c2, &seek_ear, &center.seek);
}

int32_t bfl_now_open(int32_t wake_fd) {
    (void)wake_fd;
    bfl_now_close();
    center.joined = SUCCEEDED(RoInitialize(RO_INIT_SINGLETHREADED));
    center.window = open_window();
    center.controls = controls_of(center.window);
    if (!center.controls || FAILED(center.controls->lpVtbl->get_DisplayUpdater(center.controls, &center.updater))) {
        bfl_now_close();
        return 0;
    }
    center.controls2 = (Controls2 *)face_of(center.controls, &kControls2);
    listen_to(center.controls, center.controls2);
    set_desk(1, 0);
    return 1;
}

static void forget_names(void) {
    WindowsDeleteString(center.names.title);
    WindowsDeleteString(center.names.artist);
    WindowsDeleteString(center.names.album);
    center.names = (Names){ 0 };
}

static void stop_listening(Controls *c, Controls2 *c2) {
    if (c) {
        c->lpVtbl->remove_ButtonPressed(c, center.press);
        c->lpVtbl->put_IsEnabled(c, FALSE);
    }
    if (c2) c2->lpVtbl->remove_PlaybackPositionChangeRequested(c2, center.seek);
}

void bfl_now_close(void) {
    set_desk(0, 0);
    stop_listening(center.controls, center.controls2);
    drop(center.art);
    drop(center.updater);
    drop(center.controls2);
    drop(center.controls);
    forget_names();
    if (center.window) DestroyWindow(center.window);
    if (center.joined) RoUninitialize();
    memset(&center, 0, sizeof(center));
}

static int32_t is_same(HSTRING a, HSTRING b) {
    INT32 order = 1;
    return SUCCEEDED(WindowsCompareStringOrdinal(a, b, &order)) && order == 0;
}

static int32_t keep_names(Names next) {
    Names was = center.names;
    int32_t same = is_same(was.title, next.title) && is_same(was.artist, next.artist) && is_same(was.album, next.album);
    forget_names();
    center.names = next;
    return same;
}

static void name_song(Music *music) {
    music->lpVtbl->put_Title(music, center.names.title);
    music->lpVtbl->put_Artist(music, center.names.artist);
    Music2 *more = (Music2 *)face_of(music, &kMusic2);
    if (more) more->lpVtbl->put_AlbumTitle(more, center.names.album);
    drop(more);
}

static void show_song(Updater *u) {
    Music *music = NULL;
    u->lpVtbl->ClearAll(u);
    u->lpVtbl->put_Type(u, MediaPlaybackType_Music);
    if (SUCCEEDED(u->lpVtbl->get_MusicProperties(u, &music))) name_song(music);
    drop(music);
    if (center.art) u->lpVtbl->put_Thumbnail(u, center.art);
    u->lpVtbl->Update(u);
    center.repaint = 0;
}

static void show_keys(Controls *c, const BflNowFacts *facts) {
    c->lpVtbl->put_IsPlayEnabled(c, (facts->allows & BFL_CAN_PLAY) != 0);
    c->lpVtbl->put_IsPauseEnabled(c, (facts->allows & BFL_CAN_PLAY) != 0);
    c->lpVtbl->put_IsStopEnabled(c, (facts->allows & BFL_CAN_PLAY) != 0);
    c->lpVtbl->put_IsNextEnabled(c, (facts->allows & BFL_CAN_NEXT) != 0);
    c->lpVtbl->put_IsPreviousEnabled(c, (facts->allows & BFL_CAN_PREV) != 0);
    c->lpVtbl->put_PlaybackStatus(c, facts->state == BFL_NOW_PAUSED ? MediaPlaybackStatus_Paused : MediaPlaybackStatus_Playing);
    c->lpVtbl->put_IsEnabled(c, TRUE);
}

static void hide_center(void) {
    KillTimer(center.window, 1);
    center.updater->lpVtbl->ClearAll(center.updater);
    center.updater->lpVtbl->Update(center.updater);
    center.controls->lpVtbl->put_PlaybackStatus(center.controls, MediaPlaybackStatus_Closed);
    center.controls->lpVtbl->put_IsEnabled(center.controls, FALSE);
    center.repaint = 1;
}

void bfl_now_show(const uint8_t *title, size_t title_len, const uint8_t *artist, size_t artist_len,
                  const uint8_t *album, size_t album_len, const BflNowFacts *facts) {
    if (!center.controls) return;
    set_desk(1, facts->allows);
    center.facts = *facts;
    center.shown_at = GetTickCount64();
    int32_t same = keep_names((Names){ text_of(title, title_len), text_of(artist, artist_len), text_of(album, album_len) });
    if (facts->state == BFL_NOW_STOPPED) {
        hide_center();
        return;
    }
    show_keys(center.controls, facts);
    if (!same || center.repaint) show_song(center.updater);
    show_place();
    if (is_playing()) SetTimer(center.window, 1, REFRESH_MS, NULL);
    else KillTimer(center.window, 1);
}

static void put_u32(uint8_t *at, uint32_t n) {
    for (int32_t i = 0; i < 4; i++) at[i] = (uint8_t)(n >> i * 8);
}

static void write_head(uint8_t *bmp, uint32_t side, uint32_t pixels) {
    memset(bmp, 0, BITMAP_HEAD);
    memcpy(bmp, "BM", 2);
    put_u32(bmp + 2, BITMAP_HEAD + pixels);
    put_u32(bmp + 10, BITMAP_HEAD);
    put_u32(bmp + 14, 40);
    put_u32(bmp + 18, side);
    put_u32(bmp + 22, side);
    put_u32(bmp + 26, 1 | 32 << 16);
    put_u32(bmp + 34, pixels);
}

static void write_pixels(uint8_t *out, const uint8_t *rgba, uint32_t side) {
    for (uint32_t i = 0; i < side * side; i++) {
        const uint8_t *from = rgba + ((size_t)(side - 1 - i / side) * side + i % side) * 4;
        uint8_t *to = out + (size_t)i * 4;
        to[0] = from[2];
        to[1] = from[1];
        to[2] = from[0];
        to[3] = from[3];
    }
}

static IStream *bitmap_of(const uint8_t *rgba, uint32_t side) {
    uint32_t pixels = side * side * 4;
    uint8_t *bmp = (uint8_t *)malloc(BITMAP_HEAD + pixels);
    if (!bmp) return NULL;
    write_head(bmp, side, pixels);
    write_pixels(bmp + BITMAP_HEAD, rgba, side);
    IStream *out = SHCreateMemStream(bmp, BITMAP_HEAD + pixels);
    free(bmp);
    return out;
}

static Picture *picture_of(IStream *bmp) {
    Bytes *bytes = NULL;
    Picture *out = NULL;
    Pictures *makers = factory_of(L"Windows.Storage.Streams.RandomAccessStreamReference", &kPictures);
    if (bmp && makers && SUCCEEDED(CreateRandomAccessStreamOverStream(bmp, BSOS_DEFAULT, &kBytes, (void **)&bytes)))
        makers->lpVtbl->CreateFromStream(makers, bytes, &out);
    drop(bytes);
    drop(makers);
    return out;
}

void bfl_now_art(const uint8_t *rgba, size_t len, uint32_t side) {
    if (!center.controls) return;
    drop(center.art);
    center.art = NULL;
    center.repaint = 1;
    if (side == 0 || side > 4096 || len != (size_t)side * side * 4) return;
    IStream *bmp = bitmap_of(rgba, side);
    center.art = picture_of(bmp);
    drop(bmp);
}

int32_t bfl_now_take(BflNowOrder *out) {
    AcquireSRWLockExclusive(&desk.lock);
    int32_t some = desk.count > 0;
    if (some) {
        *out = desk.orders[0];
        desk.count--;
        memmove(desk.orders, desk.orders + 1, desk.count * sizeof(desk.orders[0]));
    }
    ReleaseSRWLockExclusive(&desk.lock);
    return some;
}
