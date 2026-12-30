#include "deadline.h"
#include "sink.h"

#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BFL_AQ_BUFS 8
#define BFL_AQ_BYTES 16384
#define BFL_AQ_ALL ((1u << BFL_AQ_BUFS) - 1u)
#define BFL_FRAME_BYTES 8u
#define BFL_WAIT_MS 50
#define BFL_RESTART_WAITS 20
#define BFL_STALL_WAITS 40
#define BFL_DRAIN_TRIES 200
#define BFL_DRAIN_US 5000

static atomic_llong g_device_ms = -1;
static atomic_int g_warmed = 0;

struct BflSink {
    AudioQueueRef queue;
    AudioQueueBufferRef bufs[BFL_AQ_BUFS];
    pthread_mutex_t mu;
    pthread_cond_t cv;
    BflStop stop;
    int64_t queued_frames;
    int64_t device_ms;
    uint32_t free_mask;
    int32_t rate;
    int32_t started;
    int32_t held;
};

static void aq_callback(void *user, AudioQueueRef q, AudioQueueBufferRef buf) {
    (void)q;
    BflSink *s = (BflSink *)user;
    pthread_mutex_lock(&s->mu);
    for (uint32_t i = 0; i < BFL_AQ_BUFS; i++) {
        if (s->bufs[i] == buf) s->free_mask |= (1u << i);
    }
    pthread_cond_signal(&s->cv);
    pthread_mutex_unlock(&s->mu);
}

static AudioStreamBasicDescription pcm_desc(int32_t rate) {
    AudioStreamBasicDescription d;
    memset(&d, 0, sizeof(d));
    d.mSampleRate = (Float64)rate;
    d.mFormatID = kAudioFormatLinearPCM;
    d.mFormatFlags = kLinearPCMFormatFlagIsFloat | kLinearPCMFormatFlagIsPacked;
    d.mBytesPerPacket = BFL_FRAME_BYTES;
    d.mFramesPerPacket = 1;
    d.mBytesPerFrame = BFL_FRAME_BYTES;
    d.mChannelsPerFrame = 2;
    d.mBitsPerChannel = 32;
    return d;
}

static int32_t alloc_buffers(BflSink *s) {
    for (uint32_t i = 0; i < BFL_AQ_BUFS; i++) {
        if (AudioQueueAllocateBuffer(s->queue, BFL_AQ_BYTES, &s->bufs[i]) != noErr) return -1;
        s->free_mask |= (1u << i);
    }
    return 0;
}

static void put_os_err(char *buf, int32_t cap, OSStatus st) {
    if (!buf || cap <= 0) return;
    if (st == noErr) snprintf(buf, (size_t)cap, "audio output stalled");
    else snprintf(buf, (size_t)cap, "AudioQueue error %d", (int)st);
}

static int32_t is_stopped(BflSink *s) {
    return s->stop.callback && s->stop.callback(s->stop.opaque);
}

BflSink *bfl_sink_open(int32_t sample_rate, BflStop stop, char *err_buf, int32_t err_cap) {
    BflSink *s = (BflSink *)calloc(1, sizeof(BflSink));
    if (!s) return NULL;
    s->rate = sample_rate;
    s->stop = stop;
    pthread_mutex_init(&s->mu, NULL);
    pthread_cond_init(&s->cv, NULL);
    AudioStreamBasicDescription desc = pcm_desc(sample_rate);
    OSStatus st = AudioQueueNewOutput(&desc, aq_callback, s, NULL, NULL, 0, &s->queue);
    if (st != noErr || alloc_buffers(s) < 0) {
        put_os_err(err_buf, err_cap, st);
        bfl_sink_close(s);
        return NULL;
    }
    return s;
}

static int32_t restart_queue(BflSink *s) {
    pthread_mutex_unlock(&s->mu);
    OSStatus st = AudioQueueStart(s->queue, NULL);
    pthread_mutex_lock(&s->mu);
    return st == noErr ? 0 : -1;
}

static void wait_for_callback(BflSink *s) {
    struct timespec at = bfl_deadline(BFL_WAIT_MS);
    if (s->free_mask == 0) pthread_cond_timedwait(&s->cv, &s->mu, &at);
}

static int32_t step_wait(BflSink *s, int32_t *waits) {
    if (s->held) {
        pthread_cond_wait(&s->cv, &s->mu);
        return 0;
    }
    if (*waits == BFL_STALL_WAITS) return -1;
    if (*waits == BFL_RESTART_WAITS && restart_queue(s) < 0) return -1;
    wait_for_callback(s);
    *waits += 1;
    return 0;
}

static int32_t wait_for_buf(BflSink *s) {
    int32_t waits = 0;
    while (s->free_mask == 0) {
        if (is_stopped(s) || step_wait(s, &waits) < 0) return -1;
    }
    return 0;
}

static int32_t take_free_buf(BflSink *s) {
    int32_t idx = -1;
    pthread_mutex_lock(&s->mu);
    if (wait_for_buf(s) == 0) {
        idx = 0;
        while ((s->free_mask & (1u << idx)) == 0) idx++;
        s->free_mask &= ~(1u << idx);
    }
    pthread_mutex_unlock(&s->mu);
    return idx;
}

static void give_back(BflSink *s, int32_t idx) {
    pthread_mutex_lock(&s->mu);
    s->free_mask |= 1u << idx;
    pthread_mutex_unlock(&s->mu);
}

static void rewind_if_dry(BflSink *s) {
    pthread_mutex_lock(&s->mu);
    int32_t dry = s->free_mask == BFL_AQ_ALL;
    pthread_mutex_unlock(&s->mu);
    if (dry) bfl_sink_flush(s);
}

static void read_device(AudioObjectID device, AudioObjectPropertySelector what, void *out, UInt32 size) {
    AudioObjectPropertyAddress at = { what, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain };
    AudioObjectGetPropertyData(device, &at, 0, NULL, &size, out);
}

static int64_t device_latency_ms(void) {
    AudioObjectPropertyAddress at = {
        kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain
    };
    AudioObjectID device = kAudioObjectUnknown;
    UInt32 size = sizeof(device);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &at, 0, NULL, &size, &device) != noErr) return 0;
    UInt32 latency = 0;
    UInt32 safety = 0;
    Float64 rate = 0;
    read_device(device, kAudioDevicePropertyLatency, &latency, sizeof(latency));
    read_device(device, kAudioDevicePropertySafetyOffset, &safety, sizeof(safety));
    read_device(device, kAudioDevicePropertyNominalSampleRate, &rate, sizeof(rate));
    return rate > 0 ? (int64_t)((latency + safety) * 1000.0 / rate) : 0;
}

static void *warm_device_main(void *arg) {
    (void)arg;
    atomic_store(&g_device_ms, device_latency_ms());
    return NULL;
}

void bfl_sink_warm(void) {
    if (atomic_exchange(&g_warmed, 1)) return;
    pthread_t th;
    if (pthread_create(&th, NULL, warm_device_main, NULL) == 0) pthread_detach(th);
}

static int64_t cached_device_ms(void) {
    int64_t cached = atomic_load(&g_device_ms);
    if (cached >= 0) return cached;
    cached = device_latency_ms();
    atomic_store(&g_device_ms, cached);
    return cached;
}

static OSStatus start_queue(BflSink *s) {
    pthread_mutex_lock(&s->mu);
    int32_t already = s->started || s->held;
    pthread_mutex_unlock(&s->mu);
    if (already) return noErr;
    OSStatus st = AudioQueueStart(s->queue, NULL);
    if (st != noErr) return st;
    int64_t lat = cached_device_ms();
    pthread_mutex_lock(&s->mu);
    s->started = 1;
    s->device_ms = lat;
    pthread_mutex_unlock(&s->mu);
    return noErr;
}

static OSStatus enqueue(BflSink *s, int32_t idx, const uint8_t *src, uint32_t len) {
    AudioQueueBufferRef b = s->bufs[idx];
    memcpy(b->mAudioData, src, len);
    b->mAudioDataByteSize = len;
    OSStatus st = AudioQueueEnqueueBuffer(s->queue, b, 0, NULL);
    if (st != noErr) {
        give_back(s, idx);
        return st;
    }
    pthread_mutex_lock(&s->mu);
    s->queued_frames += len / BFL_FRAME_BYTES;
    pthread_mutex_unlock(&s->mu);
    return start_queue(s);
}

static int32_t write_chunk(BflSink *s, const uint8_t *src, uint32_t len, char *err_buf, int32_t err_cap) {
    rewind_if_dry(s);
    int32_t idx = take_free_buf(s);
    OSStatus st = idx < 0 ? noErr : enqueue(s, idx, src, len);
    if (idx >= 0 && st == noErr) return 0;
    put_os_err(err_buf, err_cap, st);
    return -1;
}

static uint32_t chunk_len(uint32_t rem) {
    return rem > BFL_AQ_BYTES ? BFL_AQ_BYTES : rem;
}

int32_t bfl_sink_write(BflSink *s, const float *pcm, int32_t frames, char *err_buf, int32_t err_cap) {
    if (!s || !s->queue) return 0;
    if (frames <= 0) return 0;
    const uint8_t *ptr = (const uint8_t *)pcm;
    uint32_t rem = (uint32_t)frames * BFL_FRAME_BYTES;
    while (rem > 0) {
        uint32_t n = chunk_len(rem);
        if (write_chunk(s, ptr, n, err_buf, err_cap) < 0) return -1;
        ptr += n;
        rem -= n;
    }
    return 0;
}

static int64_t played_frames(BflSink *s, int64_t queued) {
    AudioTimeStamp now = {0};
    if (AudioQueueGetCurrentTime(s->queue, NULL, &now, NULL) != noErr) return 0;
    if (!(now.mFlags & kAudioTimeStampSampleTimeValid) || now.mSampleTime < 0) return 0;
    int64_t played = (int64_t)now.mSampleTime;
    return played < queued ? played : queued;
}

int64_t bfl_sink_latency_ms(BflSink *s) {
    if (!s || !s->queue) return 0;
    pthread_mutex_lock(&s->mu);
    int32_t started = s->started;
    int64_t queued = s->queued_frames;
    int64_t dev = s->device_ms;
    pthread_mutex_unlock(&s->mu);
    if (!started) return 0;
    return (queued - played_frames(s, queued)) * 1000 / s->rate + dev;
}

static int32_t is_running(BflSink *s) {
    UInt32 on = 0;
    UInt32 size = sizeof(on);
    return AudioQueueGetProperty(s->queue, kAudioQueueProperty_IsRunning, &on, &size) == noErr && on;
}

static void wait_until_played(BflSink *s) {
    for (int32_t i = 0; i < BFL_DRAIN_TRIES && is_running(s) && !is_stopped(s); i++) usleep(BFL_DRAIN_US);
}

void bfl_sink_drain(BflSink *s) {
    if (!s || !s->queue) return;
    pthread_mutex_lock(&s->mu);
    int32_t started = s->started;
    pthread_mutex_unlock(&s->mu);
    if (!started) return;
    AudioQueueStop(s->queue, false);
    wait_until_played(s);
    if (is_running(s)) AudioQueueStop(s->queue, true);
    pthread_mutex_lock(&s->mu);
    s->started = 0;
    s->held = 0;
    s->queued_frames = 0;
    pthread_mutex_unlock(&s->mu);
}

static void apply_hold(AudioQueueRef q, int32_t flag) {
    if (flag) AudioQueuePause(q);
    else AudioQueueStart(q, NULL);
}

void bfl_sink_hold(BflSink *s, int32_t on) {
    if (!s || !s->queue) return;
    int32_t flag = on != 0;
    pthread_mutex_lock(&s->mu);
    int32_t apply = s->held != flag && s->started;
    s->held = flag;
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
    if (apply) apply_hold(s->queue, flag);
}

void bfl_sink_wake(BflSink *s) {
    if (!s) return;
    pthread_mutex_lock(&s->mu);
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
}

void bfl_sink_flush(BflSink *s) {
    if (!s || !s->queue) return;
    pthread_mutex_lock(&s->mu);
    int32_t started = s->started;
    s->started = 0;
    s->held = 0;
    s->queued_frames = 0;
    pthread_cond_broadcast(&s->cv);
    pthread_mutex_unlock(&s->mu);
    if (started) AudioQueueStop(s->queue, true);
}

void bfl_sink_close(BflSink *s) {
    if (!s) return;
    if (s->queue) AudioQueueDispose(s->queue, true);
    atomic_store(&g_device_ms, -1);
    pthread_cond_destroy(&s->cv);
    pthread_mutex_destroy(&s->mu);
    free(s);
}
