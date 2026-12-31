#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <mmreg.h>
#include <audioclient.h>
#include <mmdeviceapi.h>

static HRESULT fake_create(REFCLSID id, IUnknown *outer, DWORD where, REFIID face, void **out);
static HRESULT fake_join(void **cookie);
static HRESULT fake_leave(void *cookie);
static ULONGLONG fake_now(void);
static BOOL fake_set(HANDLE event);
static DWORD fake_wait(HANDLE event, DWORD ms);

#define CoCreateInstance fake_create
#define CoIncrementMTAUsage(cookie) fake_join((void **)(cookie))
#define CoDecrementMTAUsage(cookie) fake_leave(cookie)
#define GetTickCount64 fake_now
#define SetEvent fake_set
#define WaitForSingleObject fake_wait
#include "sink_windows.c"
#undef NDEBUG
#include <assert.h>

#define ROOM 4800

static struct {
    ULONGLONG now;
    void (*while_waiting)(BflSink *s);
    BflSink *sink;
    IMMNotificationClient *ears;
    HRESULT no_device, no_start, no_ears, lost;
    UINT32 waiting, smallest;
    int64_t in_device;
    int running, stopping, resets, waits, faces, joins, frozen, poked;
    double carry;
} fake;

static BYTE space[ROOM * BFL_FRAME_BYTES];

static ULONG STDMETHODCALLTYPE hold_face(void *me) { (void)me; return (ULONG)++fake.faces; }
static ULONG STDMETHODCALLTYPE drop_face(void *me) { (void)me; return (ULONG)--fake.faces; }

static IMMDeviceEnumerator devices;
static IMMDevice device;
static IAudioClient client;
static IAudioRenderClient render;
static IAudioClock clock_face;

static HRESULT give(void *face, void **out) {
    fake.faces++;
    *out = face;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_default(IMMDeviceEnumerator *me, EDataFlow flow, ERole role, IMMDevice **out) {
    (void)me;
    assert(flow == eRender && role == eMultimedia);
    return FAILED(fake.no_device) ? fake.no_device : give(&device, (void **)out);
}

static HRESULT STDMETHODCALLTYPE start_listening(IMMDeviceEnumerator *me, IMMNotificationClient *ears) {
    (void)me;
    if (FAILED(fake.no_ears)) return fake.no_ears;
    fake.ears = ears;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE stop_listening(IMMDeviceEnumerator *me, IMMNotificationClient *ears) {
    (void)me;
    assert(fake.ears == ears);
    fake.ears = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE activate(IMMDevice *me, REFIID face, DWORD where, PROPVARIANT *how, void **out) {
    (void)me;
    (void)where;
    (void)how;
    assert(IsEqualGUID(face, &kClientFace));
    return give(&client, out);
}

static HRESULT STDMETHODCALLTYPE initialize(IAudioClient *me, AUDCLNT_SHAREMODE mode, DWORD flags, REFERENCE_TIME span, REFERENCE_TIME period, const WAVEFORMATEX *pcm, LPCGUID session) {
    (void)me;
    (void)session;
    assert(mode == AUDCLNT_SHAREMODE_SHARED && period == 0 && span == 1000000);
    assert(flags == (AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY));
    assert(pcm->nChannels == 2 && pcm->nSamplesPerSec == 48000 && pcm->nAvgBytesPerSec == 384000 && pcm->wBitsPerSample == 32);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_room(IAudioClient *me, UINT32 *out) { (void)me; *out = ROOM; return S_OK; }

static HRESULT STDMETHODCALLTYPE get_waiting(IAudioClient *me, UINT32 *out) {
    (void)me;
    *out = fake.waiting;
    return fake.lost;
}

static HRESULT STDMETHODCALLTYPE start(IAudioClient *me) {
    (void)me;
    assert(!fake.running);
    if (FAILED(fake.no_start)) return fake.no_start;
    fake.running = 1;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE stop(IAudioClient *me) {
    (void)me;
    assert(fake.running);
    fake.running = 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE reset(IAudioClient *me) {
    (void)me;
    assert(!fake.running);
    fake.resets++;
    fake.waiting = 0;
    fake.in_device = 0;
    return fake.lost;
}

static HRESULT STDMETHODCALLTYPE get_service(IAudioClient *me, REFIID face, void **out) {
    (void)me;
    return give(IsEqualGUID(face, &kClockFace) ? (void *)&clock_face : (void *)&render, out);
}

static HRESULT STDMETHODCALLTYPE get_buffer(IAudioRenderClient *me, UINT32 frames, BYTE **out) {
    (void)me;
    assert(frames > 0 && frames <= ROOM - fake.waiting);
    if (!fake.smallest || frames < fake.smallest) fake.smallest = frames;
    *out = space;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE release_buffer(IAudioRenderClient *me, UINT32 frames, DWORD flags) {
    (void)me;
    assert(flags == 0);
    fake.waiting += frames;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE get_frequency(IAudioClock *me, UINT64 *out) { (void)me; *out = 384000; return S_OK; }

static HRESULT STDMETHODCALLTYPE get_position(IAudioClock *me, UINT64 *at, UINT64 *when) {
    (void)me;
    (void)when;
    int64_t heard = fake.in_device - 480;
    *at = (UINT64)(heard > 0 ? heard : 0) * 8;
    return fake.lost;
}

static HRESULT fake_create(REFCLSID id, IUnknown *outer, DWORD where, REFIID face, void **out) {
    (void)outer;
    (void)where;
    assert(IsEqualGUID(id, &kDevices) && IsEqualGUID(face, &kDevicesFace));
    return give(&devices, out);
}

static HRESULT fake_join(void **cookie) { fake.joins++; *cookie = &fake; return S_OK; }
static HRESULT fake_leave(void *cookie) { assert(cookie == &fake); fake.joins--; return S_OK; }
static ULONGLONG fake_now(void) { return fake.now; }

static void play(DWORD ms) {
    if (!fake.running || fake.frozen) return;
    UINT32 due = ms * 48;
    UINT32 taken = due < fake.waiting ? due : fake.waiting;
    fake.waiting -= taken;
    fake.in_device += due;
}

static BOOL fake_set(HANDLE event) {
    assert(event == fake.sink->poke);
    fake.poked = 1;
    return TRUE;
}

static DWORD fake_wait(HANDLE event, DWORD ms) {
    assert(event == fake.sink->poke);
    fake.waits++;
    void (*step)(BflSink *) = fake.while_waiting;
    if (!fake.poked) fake.while_waiting = NULL;
    if (!fake.poked && step) step(fake.sink);
    int poked = fake.poked;
    fake.poked = 0;
    if (poked) return WAIT_OBJECT_0;
    assert(ms != INFINITE);
    fake.now += ms;
    play(ms);
    return WAIT_TIMEOUT;
}

static IMMDeviceEnumeratorVtbl devices_table = {
    .AddRef = (void *)hold_face, .Release = (void *)drop_face, .GetDefaultAudioEndpoint = get_default,
    .RegisterEndpointNotificationCallback = start_listening, .UnregisterEndpointNotificationCallback = stop_listening,
};
static IMMDeviceVtbl device_table = { .Release = (void *)drop_face, .Activate = activate };
static IAudioClientVtbl client_table = {
    .Release = (void *)drop_face, .Initialize = initialize, .GetBufferSize = get_room, .GetCurrentPadding = get_waiting,
    .Start = start, .Stop = stop, .Reset = reset, .GetService = get_service,
};
static IAudioRenderClientVtbl render_table = { .Release = (void *)drop_face, .GetBuffer = get_buffer, .ReleaseBuffer = release_buffer };
static IAudioClockVtbl clock_table = { .Release = (void *)drop_face, .GetFrequency = get_frequency, .GetPosition = get_position };

static int stop_now(void *opaque) { (void)opaque; return fake.stopping; }

static BflSink *open_sink(char *err) {
    devices.lpVtbl = &devices_table;
    device.lpVtbl = &device_table;
    client.lpVtbl = &client_table;
    render.lpVtbl = &render_table;
    clock_face.lpVtbl = &clock_table;
    return bfl_sink_open(48000, (BflStop){ stop_now, NULL }, err, 64);
}

static BflSink *fresh_sink(void) {
    memset(&fake, 0, sizeof(fake));
    fake.sink = open_sink(NULL);
    assert(fake.sink && fake.ears && fake.joins == 1);
    return fake.sink;
}

static void close_clean(BflSink *s) {
    bfl_sink_close(s);
    assert(fake.faces == 0 && fake.joins == 0 && !fake.ears);
}

static int32_t write_ms(BflSink *s, int32_t ms, char *err) {
    static float pcm[48000 * 2];
    return bfl_sink_write(s, pcm, ms * 48, err, 64);
}

static void sound_starts_half_full(void) {
    BflSink *s = fresh_sink();
    assert(write_ms(s, 40, NULL) == 0 && !fake.running && fake.waits == 0);
    assert(bfl_sink_latency_ms(s) == 40);
    assert(write_ms(s, 10, NULL) == 0 && fake.running);
    close_clean(s);
}

static void a_long_write_never_overfills(void) {
    BflSink *s = fresh_sink();
    assert(write_ms(s, 1050, NULL) == 0 && fake.now >= 900 && fake.now <= 1000);
    assert(bfl_sink_latency_ms(s) >= 75 && bfl_sink_latency_ms(s) <= 110);
    close_clean(s);
}

static void a_long_write_goes_in_big_pieces(void) {
    BflSink *s = fresh_sink();
    assert(write_ms(s, 900, NULL) == 0 && fake.smallest >= ROOM / 4);
    close_clean(s);
}

static void a_silent_device_ends_the_write(void) {
    BflSink *s = fresh_sink();
    char err[64];
    fake.frozen = 1;
    assert(write_ms(s, 200, err) < 0);
    assert(fake.now >= 4000 && fake.now < 4100 && strcmp(err, "audio output stalled") == 0);
    close_clean(s);
}

static void a_lost_device_ends_the_write_with_its_reason(void) {
    BflSink *s = fresh_sink();
    char err[64];
    assert(write_ms(s, 60, err) == 0);
    fake.lost = AUDCLNT_E_DEVICE_INVALIDATED;
    assert(write_ms(s, 60, err) < 0 && strcmp(err, "WASAPI error 0x88890004") == 0);
    assert(bfl_sink_latency_ms(s) == 60);
    close_clean(s);
}

static void switch_output(BflSink *s) {
    (void)s;
    IMMNotificationClient_OnDefaultDeviceChanged(fake.ears, eRender, eMultimedia, L"headphones");
}

static void a_new_default_device_ends_the_write_at_once(void) {
    BflSink *s = fresh_sink();
    IMMNotificationClient_OnDefaultDeviceChanged(fake.ears, eCapture, eMultimedia, L"microphone");
    IMMNotificationClient_OnDefaultDeviceChanged(fake.ears, eRender, eCommunications, L"headset");
    assert(write_ms(s, 60, NULL) == 0);
    fake.while_waiting = switch_output;
    assert(write_ms(s, 200, NULL) < 0 && fake.waits == 1);
    close_clean(s);
}

static void a_new_default_device_ends_a_paused_write(void) {
    BflSink *s = fresh_sink();
    assert(write_ms(s, 100, NULL) == 0);
    bfl_sink_hold(s, 1);
    fake.while_waiting = switch_output;
    assert(write_ms(s, 50, NULL) < 0 && !fake.while_waiting);
    close_clean(s);
}

static void stop_ends_a_blocked_write(void) {
    BflSink *s = fresh_sink();
    assert(write_ms(s, 90, NULL) == 0);
    fake.stopping = 1;
    assert(write_ms(s, 90, NULL) < 0 && fake.waits == 0);
    close_clean(s);
}

static void leave(BflSink *s) {
    fake.stopping = 1;
    bfl_sink_wake(s);
}

static void stop_ends_a_paused_write(void) {
    BflSink *s = fresh_sink();
    assert(write_ms(s, 100, NULL) == 0);
    bfl_sink_hold(s, 1);
    fake.while_waiting = leave;
    assert(write_ms(s, 50, NULL) < 0 && fake.stopping);
    close_clean(s);
}

static void let_go(BflSink *s) {
    assert(!fake.running);
    fake.now += BFL_STALL_MS * 10;
    bfl_sink_hold(s, 0);
}

static void a_pause_keeps_the_sound_and_never_times_out(void) {
    BflSink *s = fresh_sink();
    assert(write_ms(s, 100, NULL) == 0 && fake.running);
    bfl_sink_hold(s, 1);
    bfl_sink_hold(s, 1);
    assert(!fake.running && fake.waiting == ROOM && fake.resets == 0);
    fake.while_waiting = let_go;
    assert(write_ms(s, 50, NULL) == 0 && fake.running);
    close_clean(s);
}

static void a_flush_forgets_the_sound_and_the_pause(void) {
    BflSink *s = fresh_sink();
    assert(write_ms(s, 100, NULL) == 0);
    bfl_sink_hold(s, 1);
    bfl_sink_flush(s);
    assert(fake.resets == 1 && !fake.running && bfl_sink_latency_ms(s) == 0);
    assert(write_ms(s, 60, NULL) == 0 && fake.running);
    close_clean(s);
}

static void a_flush_starts_the_count_again(void) {
    BflSink *s = fresh_sink();
    assert(write_ms(s, 60, NULL) == 0);
    play(80);
    assert(bfl_sink_latency_ms(s) == 0);
    bfl_sink_flush(s);
    assert(write_ms(s, 60, NULL) == 0);
    fake.lost = AUDCLNT_E_DEVICE_INVALIDATED;
    assert(bfl_sink_latency_ms(s) == 60);
    close_clean(s);
}

static void a_short_sound_is_drained_to_its_end(void) {
    BflSink *s = fresh_sink();
    assert(write_ms(s, 30, NULL) == 0 && !fake.running);
    bfl_sink_drain(s);
    assert(fake.now >= 40 && fake.now <= 80 && fake.resets == 1 && !fake.running);
    bfl_sink_drain(s);
    assert(fake.resets == 1);
    close_clean(s);
}

static void a_drain_never_hangs(void) {
    BflSink *s = fresh_sink();
    fake.frozen = 1;
    assert(write_ms(s, 60, NULL) == 0);
    bfl_sink_drain(s);
    assert(fake.now <= BFL_DRAIN_MS + BFL_TAIL_MS + 100 && fake.resets == 1);
    close_clean(s);
}

static void a_new_default_device_ends_the_drain(void) {
    BflSink *s = fresh_sink();
    fake.frozen = 1;
    assert(write_ms(s, 60, NULL) == 0);
    fake.while_waiting = switch_output;
    bfl_sink_drain(s);
    assert(fake.now < 100 && fake.resets == 1);
    close_clean(s);
}

static void a_sound_that_cannot_follow_the_devices_closes_clean(void) {
    char err[64];
    memset(&fake, 0, sizeof(fake));
    fake.no_ears = E_OUTOFMEMORY;
    assert(!open_sink(err) && strcmp(err, "WASAPI error 0x8007000e") == 0);
    assert(fake.faces == 0 && fake.joins == 0);
}

static void a_missing_device_is_named(void) {
    char err[64];
    memset(&fake, 0, sizeof(fake));
    fake.no_device = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    assert(!open_sink(err) && strcmp(err, "no audio output device") == 0);
    assert(fake.faces == 0 && fake.joins == 0 && !fake.ears);
}

static void a_device_that_cannot_start_is_reported(void) {
    BflSink *s = fresh_sink();
    char err[64];
    fake.no_start = AUDCLNT_E_SERVICE_NOT_RUNNING;
    assert(write_ms(s, 60, err) < 0 && strcmp(err, "WASAPI error 0x88890010") == 0);
    close_clean(s);
}

int main(void) {
    sound_starts_half_full();
    a_long_write_never_overfills();
    a_long_write_goes_in_big_pieces();
    a_silent_device_ends_the_write();
    a_lost_device_ends_the_write_with_its_reason();
    a_new_default_device_ends_the_write_at_once();
    a_new_default_device_ends_a_paused_write();
    stop_ends_a_blocked_write();
    stop_ends_a_paused_write();
    a_pause_keeps_the_sound_and_never_times_out();
    a_flush_forgets_the_sound_and_the_pause();
    a_flush_starts_the_count_again();
    a_short_sound_is_drained_to_its_end();
    a_drain_never_hangs();
    a_new_default_device_ends_the_drain();
    a_sound_that_cannot_follow_the_devices_closes_clean();
    a_missing_device_is_named();
    a_device_that_cannot_start_is_reported();
    return 0;
}
