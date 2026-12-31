#define COBJMACROS
#define WIN32_LEAN_AND_MEAN

#include "sink.h"

#include <windows.h>
#include <objbase.h>
#include <mmreg.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BFL_FRAME_BYTES 8u
#define BFL_BUFFER_MS 100
#define BFL_TICK_MS 20
#define BFL_STALL_MS 4000
#define BFL_DRAIN_MS 2000
#define BFL_TAIL_MS 200
#define BFL_MS_100NS 10000
#define BFL_CONVERT 0x88000000u

static const GUID kDevices = { 0xbcde0395, 0xe52f, 0x467c, { 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e } };
static const GUID kDevicesFace = { 0xa95664d2, 0x9614, 0x4f35, { 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6 } };
static const GUID kClientFace = { 0x1cb9ad4c, 0xdbfa, 0x4c32, { 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2 } };
static const GUID kRenderFace = { 0xf294acfc, 0x3146, 0x4483, { 0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2 } };
static const GUID kClockFace = { 0xcd63314f, 0x3fba, 0x4a1b, { 0x81, 0x2c, 0xef, 0x96, 0x35, 0x87, 0x28, 0xe7 } };
static const GUID kEarsFace = { 0x7991eec9, 0x7e89, 0x4d85, { 0x83, 0x90, 0x6c, 0x70, 0x3c, 0xec, 0x60, 0xc0 } };
static const GUID kUnknownFace = { 0x00000000, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

struct BflSink {
    IMMNotificationClient ears;
    SRWLOCK mu;
    HANDLE poke;
    CO_MTA_USAGE_COOKIE mta;
    IMMDeviceEnumerator *devices;
    IAudioClient *client;
    IAudioRenderClient *render;
    IAudioClock *clock;
    BflStop stop;
    UINT64 ticks_per_s;
    int64_t queued;
    int64_t played;
    UINT32 room;
    HRESULT why;
    int32_t rate;
    int32_t listening;
    int32_t running;
    int32_t held;
    int32_t ending;
    atomic_int moved;
};

typedef int32_t (*Ready)(BflSink *s);

static HRESULT STDMETHODCALLTYPE ears_query(IMMNotificationClient *me, REFIID face, void **out) {
    int32_t known = IsEqualGUID(face, &kEarsFace) || IsEqualGUID(face, &kUnknownFace);
    *out = known ? me : NULL;
    return known ? S_OK : E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE ears_count(IMMNotificationClient *me) {
    (void)me;
    return 1;
}

static HRESULT STDMETHODCALLTYPE ears_state(IMMNotificationClient *me, LPCWSTR id, DWORD state) {
    (void)me;
    (void)id;
    (void)state;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ears_device(IMMNotificationClient *me, LPCWSTR id) {
    (void)me;
    (void)id;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ears_default(IMMNotificationClient *me, EDataFlow flow, ERole role, LPCWSTR id) {
    (void)id;
    BflSink *s = (BflSink *)me;
    if (flow != eRender || role != eMultimedia) return S_OK;
    atomic_store(&s->moved, 1);
    SetEvent(s->poke);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ears_property(IMMNotificationClient *me, LPCWSTR id, const PROPERTYKEY key) {
    (void)me;
    (void)id;
    (void)key;
    return S_OK;
}

static IMMNotificationClientVtbl ears_table = {
    ears_query, ears_count, ears_count, ears_state, ears_device, ears_device, ears_default, ears_property,
};

static void put_err(BflSink *s, char *buf, int32_t cap) {
    if (!buf || cap <= 0) return;
    if (s->why == HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) snprintf(buf, (size_t)cap, "no audio output device");
    else if (FAILED(s->why)) snprintf(buf, (size_t)cap, "WASAPI error 0x%08lx", (unsigned long)s->why);
    else snprintf(buf, (size_t)cap, "audio output stalled");
}

static HRESULT follow_devices(BflSink *s) {
    HRESULT hr = CoIncrementMTAUsage(&s->mta);
    if (SUCCEEDED(hr)) hr = CoCreateInstance(&kDevices, NULL, CLSCTX_ALL, &kDevicesFace, (void **)&s->devices);
    if (FAILED(hr)) return hr;
    hr = IMMDeviceEnumerator_RegisterEndpointNotificationCallback(s->devices, &s->ears);
    s->listening = SUCCEEDED(hr);
    return hr;
}

static HRESULT open_client(BflSink *s) {
    IMMDevice *device = NULL;
    HRESULT hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(s->devices, eRender, eMultimedia, &device);
    if (FAILED(hr)) return hr;
    hr = IMMDevice_Activate(device, &kClientFace, CLSCTX_ALL, NULL, (void **)&s->client);
    IMMDevice_Release(device);
    return hr;
}

static HRESULT shape_client(BflSink *s) {
    WAVEFORMATEX pcm = {
        .wFormatTag = WAVE_FORMAT_IEEE_FLOAT,
        .nChannels = 2,
        .nSamplesPerSec = (DWORD)s->rate,
        .nAvgBytesPerSec = (DWORD)s->rate * BFL_FRAME_BYTES,
        .nBlockAlign = BFL_FRAME_BYTES,
        .wBitsPerSample = 32,
    };
    HRESULT hr = IAudioClient_Initialize(s->client, AUDCLNT_SHAREMODE_SHARED, BFL_CONVERT, BFL_BUFFER_MS * BFL_MS_100NS, 0, &pcm, NULL);
    return SUCCEEDED(hr) ? IAudioClient_GetBufferSize(s->client, &s->room) : hr;
}

static HRESULT open_services(BflSink *s) {
    HRESULT hr = IAudioClient_GetService(s->client, &kRenderFace, (void **)&s->render);
    if (SUCCEEDED(hr)) hr = IAudioClient_GetService(s->client, &kClockFace, (void **)&s->clock);
    if (SUCCEEDED(hr)) hr = IAudioClock_GetFrequency(s->clock, &s->ticks_per_s);
    return SUCCEEDED(hr) && s->ticks_per_s == 0 ? E_FAIL : hr;
}

static HRESULT connect_output(BflSink *s) {
    HRESULT hr = follow_devices(s);
    if (SUCCEEDED(hr)) hr = open_client(s);
    if (SUCCEEDED(hr)) hr = shape_client(s);
    return SUCCEEDED(hr) ? open_services(s) : hr;
}

BflSink *bfl_sink_open(int32_t sample_rate, BflStop stop, char *err_buf, int32_t err_cap) {
    BflSink *s = (BflSink *)calloc(1, sizeof(BflSink));
    if (!s) return NULL;
    s->ears.lpVtbl = &ears_table;
    s->rate = sample_rate;
    s->stop = stop;
    InitializeSRWLock(&s->mu);
    atomic_init(&s->moved, 0);
    s->poke = CreateEventW(NULL, FALSE, FALSE, NULL);
    s->why = s->poke ? connect_output(s) : E_OUTOFMEMORY;
    if (SUCCEEDED(s->why)) return s;
    put_err(s, err_buf, err_cap);
    bfl_sink_close(s);
    return NULL;
}

static int32_t is_over(BflSink *s) {
    return atomic_load(&s->moved) || (s->stop.callback && s->stop.callback(s->stop.opaque));
}

static void settle(BflSink *s) {
    int32_t run = !s->held && (s->ending || s->queued * 2 >= s->room);
    if (run == s->running) return;
    HRESULT hr = run ? IAudioClient_Start(s->client) : IAudioClient_Stop(s->client);
    if (SUCCEEDED(hr)) s->running = run;
    else s->why = hr;
}

static UINT32 waiting_frames(BflSink *s) {
    UINT32 waiting = 0;
    HRESULT hr = IAudioClient_GetCurrentPadding(s->client, &waiting);
    if (FAILED(hr)) s->why = hr;
    return SUCCEEDED(hr) ? waiting : 0;
}

static UINT32 fitting_frames(BflSink *s, UINT32 frames) {
    UINT32 waiting = waiting_frames(s);
    UINT32 space = waiting < s->room ? s->room - waiting : 0;
    if (frames <= space) return frames;
    return space >= s->room / 4 ? space : 0;
}

static HRESULT copy_frames(BflSink *s, const float *pcm, UINT32 frames) {
    BYTE *out = NULL;
    HRESULT hr = IAudioRenderClient_GetBuffer(s->render, frames, &out);
    if (FAILED(hr)) return hr;
    memcpy(out, pcm, (size_t)frames * BFL_FRAME_BYTES);
    return IAudioRenderClient_ReleaseBuffer(s->render, frames, 0);
}

static int32_t put_frames(BflSink *s, const float *pcm, int32_t frames) {
    UINT32 n = fitting_frames(s, (UINT32)frames);
    if (n > 0 && SUCCEEDED(s->why)) s->why = copy_frames(s, pcm, n);
    if (FAILED(s->why)) return -1;
    s->queued += n;
    settle(s);
    return FAILED(s->why) ? -1 : (int32_t)n;
}

static int32_t try_write(BflSink *s, const float *pcm, int32_t frames, int32_t *held) {
    AcquireSRWLockExclusive(&s->mu);
    int32_t n = put_frames(s, pcm, frames);
    *held = s->held;
    ReleaseSRWLockExclusive(&s->mu);
    return n;
}

static int32_t write_some(BflSink *s, const float *pcm, int32_t frames) {
    ULONGLONG deadline = GetTickCount64() + BFL_STALL_MS;
    while (!is_over(s)) {
        int32_t held = 0;
        int32_t n = try_write(s, pcm, frames, &held);
        if (n != 0) return n;
        WaitForSingleObject(s->poke, held ? INFINITE : BFL_TICK_MS);
        if (held) deadline = GetTickCount64() + BFL_STALL_MS;
        else if (GetTickCount64() >= deadline) return -1;
    }
    return -1;
}

int32_t bfl_sink_write(BflSink *s, const float *pcm, int32_t frames, char *err_buf, int32_t err_cap) {
    if (!s) return 0;
    while (frames > 0) {
        int32_t n = write_some(s, pcm, frames);
        if (n < 0) {
            put_err(s, err_buf, err_cap);
            return -1;
        }
        pcm += n * 2;
        frames -= n;
    }
    return 0;
}

static int64_t unheard_frames(BflSink *s) {
    UINT64 at = 0;
    if (SUCCEEDED(IAudioClock_GetPosition(s->clock, &at, NULL))) {
        int64_t played = (int64_t)(at * (UINT64)s->rate / s->ticks_per_s);
        s->played = played < s->queued ? played : s->queued;
    }
    int64_t waiting = (int64_t)waiting_frames(s);
    int64_t unheard = s->queued - s->played;
    return unheard > waiting ? unheard : waiting;
}

int64_t bfl_sink_latency_ms(BflSink *s) {
    if (!s) return 0;
    AcquireSRWLockExclusive(&s->mu);
    int64_t frames = unheard_frames(s);
    ReleaseSRWLockExclusive(&s->mu);
    return frames * 1000 / s->rate;
}

void bfl_sink_warm(void) {}

void bfl_sink_hold(BflSink *s, int32_t on) {
    if (!s) return;
    AcquireSRWLockExclusive(&s->mu);
    s->held = on != 0;
    settle(s);
    ReleaseSRWLockExclusive(&s->mu);
    SetEvent(s->poke);
}

void bfl_sink_wake(BflSink *s) {
    if (s) SetEvent(s->poke);
}

static int32_t is_taken(BflSink *s) {
    AcquireSRWLockExclusive(&s->mu);
    int32_t taken = waiting_frames(s) == 0;
    ReleaseSRWLockExclusive(&s->mu);
    return taken;
}

static int32_t is_silent(BflSink *s) {
    return bfl_sink_latency_ms(s) == 0;
}

static void await(BflSink *s, Ready ready, uint32_t limit_ms) {
    ULONGLONG deadline = GetTickCount64() + limit_ms;
    while (!is_over(s) && !ready(s) && GetTickCount64() < deadline) WaitForSingleObject(s->poke, BFL_TICK_MS);
}

void bfl_sink_drain(BflSink *s) {
    if (!s) return;
    AcquireSRWLockExclusive(&s->mu);
    int32_t due = s->queued > 0;
    s->ending = due;
    settle(s);
    ReleaseSRWLockExclusive(&s->mu);
    if (!due) return;
    await(s, is_taken, BFL_DRAIN_MS);
    await(s, is_silent, BFL_TAIL_MS);
    bfl_sink_flush(s);
}

void bfl_sink_flush(BflSink *s) {
    if (!s) return;
    AcquireSRWLockExclusive(&s->mu);
    if (s->running) IAudioClient_Stop(s->client);
    HRESULT hr = IAudioClient_Reset(s->client);
    if (FAILED(hr)) s->why = hr;
    s->running = 0;
    s->held = 0;
    s->ending = 0;
    s->queued = 0;
    s->played = 0;
    ReleaseSRWLockExclusive(&s->mu);
    SetEvent(s->poke);
}

static void forget(void *face) {
    if (face) IUnknown_Release((IUnknown *)face);
}

void bfl_sink_close(BflSink *s) {
    if (!s) return;
    if (s->listening) IMMDeviceEnumerator_UnregisterEndpointNotificationCallback(s->devices, &s->ears);
    if (s->running) IAudioClient_Stop(s->client);
    forget(s->clock);
    forget(s->render);
    forget(s->client);
    forget(s->devices);
    if (s->mta) CoDecrementMTAUsage(s->mta);
    if (s->poke) CloseHandle(s->poke);
    free(s);
}
