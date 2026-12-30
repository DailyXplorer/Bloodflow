#define _POSIX_C_SOURCE 200809L

#include "sink.h"

#include <pulse/pulseaudio.h>
#include <stdio.h>
#include <stdlib.h>

#define BFL_FRAME_BYTES 8u
#define BFL_TICK_US 50000u
#define BFL_CONNECT_US 2000000u
#define BFL_STALL_US 4000000u
#define BFL_DRAIN_US 2000000u

struct BflSink {
    pa_threaded_mainloop *loop;
    pa_context *ctx;
    pa_stream *stream;
    pa_time_event *tick;
    pa_operation *draining;
    BflStop stop;
    int64_t frames_since_flush;
    int32_t rate;
    int32_t held;
};

typedef int32_t (*Ready)(BflSink *s);

static void wake(BflSink *s) {
    pa_threaded_mainloop_signal(s->loop, 0);
}

static void on_context(pa_context *ctx, void *user) {
    (void)ctx;
    wake((BflSink *)user);
}

static void on_stream(pa_stream *stream, void *user) {
    (void)stream;
    wake((BflSink *)user);
}

static void on_writable(pa_stream *stream, size_t bytes, void *user) {
    (void)stream;
    (void)bytes;
    wake((BflSink *)user);
}

static void on_drained(pa_stream *stream, int ok, void *user) {
    (void)stream;
    (void)ok;
    wake((BflSink *)user);
}

static void on_tick(pa_mainloop_api *api, pa_time_event *event, const struct timeval *at, void *user) {
    (void)api;
    (void)event;
    (void)at;
    wake((BflSink *)user);
}

static int32_t is_alive(BflSink *s) {
    if (!PA_CONTEXT_IS_GOOD(pa_context_get_state(s->ctx))) return 0;
    return !s->stream || PA_STREAM_IS_GOOD(pa_stream_get_state(s->stream));
}

static int32_t is_stopped(BflSink *s) {
    return s->stop.callback && s->stop.callback(s->stop.opaque);
}

static int32_t await(BflSink *s, Ready ready, pa_usec_t limit) {
    pa_usec_t deadline = pa_rtclock_now() + limit;
    while (is_alive(s) && !is_stopped(s)) {
        if (ready(s)) return 0;
        pa_usec_t now = pa_rtclock_now();
        if (now >= deadline) return -1;
        pa_context_rttime_restart(s->ctx, s->tick, now + BFL_TICK_US);
        pa_threaded_mainloop_wait(s->loop);
    }
    return -1;
}

static int32_t is_connected(BflSink *s) {
    return pa_context_get_state(s->ctx) == PA_CONTEXT_READY;
}

static int32_t is_streaming(BflSink *s) {
    return pa_stream_get_state(s->stream) == PA_STREAM_READY;
}

static size_t writable_bytes(BflSink *s) {
    size_t room = pa_stream_writable_size(s->stream);
    return room == (size_t)-1 ? 0 : room - room % BFL_FRAME_BYTES;
}

static int32_t has_room(BflSink *s) {
    return writable_bytes(s) > 0;
}

static int32_t is_drained(BflSink *s) {
    return pa_operation_get_state(s->draining) != PA_OPERATION_RUNNING;
}

static void put_err(BflSink *s, char *buf, int32_t cap) {
    if (!buf || cap <= 0) return;
    int code = s->ctx ? pa_context_errno(s->ctx) : PA_ERR_INTERNAL;
    snprintf(buf, (size_t)cap, "%s", code == PA_OK ? "audio output stalled" : pa_strerror(code));
}

static int32_t start_loop(BflSink *s) {
    s->loop = pa_threaded_mainloop_new();
    if (!s->loop) return -1;
    s->ctx = pa_context_new(pa_threaded_mainloop_get_api(s->loop), "bloodflow");
    if (!s->ctx) return -1;
    pa_context_set_state_callback(s->ctx, on_context, s);
    s->tick = pa_context_rttime_new(s->ctx, PA_USEC_INVALID, on_tick, s);
    if (!s->tick) return -1;
    if (pa_context_connect(s->ctx, NULL, PA_CONTEXT_NOFLAGS, NULL) < 0) return -1;
    return pa_threaded_mainloop_start(s->loop);
}

static int32_t connect_stream(BflSink *s) {
    pa_sample_spec spec = { .format = PA_SAMPLE_FLOAT32LE, .rate = (uint32_t)s->rate, .channels = 2 };
    pa_buffer_attr attr = { .maxlength = 131072, .tlength = 32768, .prebuf = (uint32_t)-1, .minreq = 8192, .fragsize = (uint32_t)-1 };
    pa_stream_flags_t flags = PA_STREAM_INTERPOLATE_TIMING | PA_STREAM_AUTO_TIMING_UPDATE | PA_STREAM_ADJUST_LATENCY;
    s->stream = pa_stream_new(s->ctx, "music", &spec, NULL);
    if (!s->stream) return -1;
    pa_stream_set_state_callback(s->stream, on_stream, s);
    pa_stream_set_write_callback(s->stream, on_writable, s);
    if (pa_stream_connect_playback(s->stream, NULL, &attr, flags, NULL, NULL) < 0) return -1;
    return await(s, is_streaming, BFL_CONNECT_US);
}

static int32_t connect_output(BflSink *s, char *err_buf, int32_t err_cap) {
    if (start_loop(s) < 0) {
        put_err(s, err_buf, err_cap);
        return -1;
    }
    pa_threaded_mainloop_lock(s->loop);
    int32_t rc = await(s, is_connected, BFL_CONNECT_US);
    if (rc == 0) rc = connect_stream(s);
    if (rc < 0) put_err(s, err_buf, err_cap);
    pa_threaded_mainloop_unlock(s->loop);
    return rc;
}

BflSink *bfl_sink_open(int32_t sample_rate, BflStop stop, char *err_buf, int32_t err_cap) {
    BflSink *s = (BflSink *)calloc(1, sizeof(BflSink));
    if (!s) return NULL;
    s->rate = sample_rate;
    s->stop = stop;
    if (connect_output(s, err_buf, err_cap) == 0) return s;
    bfl_sink_close(s);
    return NULL;
}

static int32_t write_some(BflSink *s, const uint8_t *src, size_t len) {
    if (await(s, has_room, BFL_STALL_US) < 0) return -1;
    size_t room = writable_bytes(s);
    size_t n = len < room ? len : room;
    if (pa_stream_write(s->stream, src, n, NULL, 0, PA_SEEK_RELATIVE) < 0) return -1;
    s->frames_since_flush += (int64_t)(n / BFL_FRAME_BYTES);
    return (int32_t)n;
}

static int32_t write_all(BflSink *s, const uint8_t *src, size_t left) {
    while (left > 0) {
        int32_t n = write_some(s, src, left);
        if (n < 0) return -1;
        src += n;
        left -= (size_t)n;
    }
    return 0;
}

int32_t bfl_sink_write(BflSink *s, const float *pcm, int32_t frames, char *err_buf, int32_t err_cap) {
    if (!s || frames <= 0) return 0;
    pa_threaded_mainloop_lock(s->loop);
    int32_t rc = write_all(s, (const uint8_t *)pcm, (size_t)frames * BFL_FRAME_BYTES);
    if (rc < 0) put_err(s, err_buf, err_cap);
    pa_threaded_mainloop_unlock(s->loop);
    return rc;
}

int64_t bfl_sink_latency_ms(BflSink *s) {
    if (!s) return 0;
    pa_usec_t latency = 0;
    int behind = 0;
    pa_threaded_mainloop_lock(s->loop);
    int known = pa_stream_get_latency(s->stream, &latency, &behind) == 0;
    pa_threaded_mainloop_unlock(s->loop);
    if (!known) return s->frames_since_flush * 1000 / s->rate;
    return behind ? 0 : (int64_t)(latency / 1000);
}

static void forget(pa_operation *op) {
    if (op) pa_operation_unref(op);
}

static void set_held(BflSink *s, int32_t on) {
    if (s->held == on) return;
    s->held = on;
    forget(pa_stream_cork(s->stream, on, NULL, NULL));
}

void bfl_sink_warm(void) {}

void bfl_sink_hold(BflSink *s, int32_t on) {
    if (!s) return;
    pa_threaded_mainloop_lock(s->loop);
    set_held(s, on);
    wake(s);
    pa_threaded_mainloop_unlock(s->loop);
}

void bfl_sink_wake(BflSink *s) {
    if (!s) return;
    pa_threaded_mainloop_lock(s->loop);
    wake(s);
    pa_threaded_mainloop_unlock(s->loop);
}

void bfl_sink_drain(BflSink *s) {
    if (!s) return;
    pa_threaded_mainloop_lock(s->loop);
    s->draining = pa_stream_drain(s->stream, on_drained, s);
    if (s->draining) {
        if (await(s, is_drained, BFL_DRAIN_US) < 0) pa_operation_cancel(s->draining);
        pa_operation_unref(s->draining);
        s->draining = NULL;
    }
    pa_threaded_mainloop_unlock(s->loop);
}

void bfl_sink_flush(BflSink *s) {
    if (!s) return;
    pa_threaded_mainloop_lock(s->loop);
    forget(pa_stream_flush(s->stream, NULL, NULL));
    s->frames_since_flush = 0;
    set_held(s, 0);
    pa_threaded_mainloop_unlock(s->loop);
}

static void drop_stream(BflSink *s) {
    if (!s->stream) return;
    pa_stream_set_state_callback(s->stream, NULL, NULL);
    pa_stream_set_write_callback(s->stream, NULL, NULL);
    pa_stream_disconnect(s->stream);
    pa_stream_unref(s->stream);
}

static void drop_context(BflSink *s) {
    if (!s->ctx) return;
    if (s->tick) pa_threaded_mainloop_get_api(s->loop)->time_free(s->tick);
    pa_context_set_state_callback(s->ctx, NULL, NULL);
    pa_context_disconnect(s->ctx);
    pa_context_unref(s->ctx);
}

void bfl_sink_close(BflSink *s) {
    if (!s) return;
    if (s->loop) pa_threaded_mainloop_stop(s->loop);
    drop_stream(s);
    drop_context(s);
    if (s->loop) pa_threaded_mainloop_free(s->loop);
    free(s);
}
