#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include "meter.h"

#include <math.h>
#include <pthread.h>
#include <string.h>
#include <time.h>

#define BFL_MOMENTS 128
#define BFL_MOMENT_MS 20
#define BFL_STALE_US 200000
#define BFL_TAU 6.2831853f
#define BFL_SILENT_DB -90.0f
#define BFL_QUIET_DB -48.0f
#define BFL_LEAST_SPAN_DB 9.0f
#define BFL_MOST_SPAN_DB 30.0f
#define BFL_FORGET_DB 0.08f

typedef struct {
    int64_t due_us;
    float level[BFL_METER_BARS];
} Moment;

typedef struct {
    pthread_mutex_t mu;
    Moment moments[BFL_MOMENTS];
    uint64_t written;
    int64_t held_us;
    int64_t still_us;
    int64_t read_us;
    int32_t held;
    int32_t rate;
    int32_t gathered;
    float pass[BFL_METER_BARS - 1];
    float low[BFL_METER_BARS - 1];
    float power[BFL_METER_BARS];
    float floor_db[BFL_METER_BARS];
    float peak_db[BFL_METER_BARS];
} Meter;

static Meter g_meter = { .mu = PTHREAD_MUTEX_INITIALIZER };

static int64_t clock_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

static int64_t song_us(const Meter *m) {
    return (m->held ? m->held_us : clock_us()) - m->still_us;
}

static void tune(Meter *m, int32_t rate) {
    static const float edges[BFL_METER_BARS - 1] = { 150.0f, 500.0f, 1600.0f, 5000.0f };
    if (m->rate == rate) return;
    m->rate = rate;
    for (int32_t i = 0; i < BFL_METER_BARS - 1; i++) m->pass[i] = 1.0f - expf(-BFL_TAU * edges[i] / (float)rate);
    for (int32_t i = 0; i < BFL_METER_BARS; i++) m->floor_db[i] = m->peak_db[i] = BFL_QUIET_DB;
}

static void hear(Meter *m, float x) {
    float under = 0.0f;
    for (int32_t i = 0; i < BFL_METER_BARS - 1; i++) {
        m->low[i] += m->pass[i] * (x - m->low[i]);
        float part = m->low[i] - under;
        m->power[i] += part * part;
        under = m->low[i];
    }
    float part = x - under;
    m->power[BFL_METER_BARS - 1] += part * part;
}

static float clamp(float x, float low, float high) {
    return x < low ? low : (x > high ? high : x);
}

static float judge(Meter *m, int32_t band, float db) {
    m->peak_db[band] = fmaxf(fmaxf(db, m->peak_db[band] - BFL_FORGET_DB), BFL_QUIET_DB);
    float least = m->peak_db[band] - BFL_MOST_SPAN_DB;
    m->floor_db[band] = fmaxf(fminf(db, m->floor_db[band] + BFL_FORGET_DB), least);
    float span = m->peak_db[band] - m->floor_db[band];
    float spare = fmaxf(BFL_LEAST_SPAN_DB - span, 0.0f);
    float level = clamp((db - m->floor_db[band] + spare * 0.5f) / (span + spare), 0.0f, 1.0f);
    return level * sqrtf(level);
}

static void keep_moment(Meter *m, int32_t size, int64_t due_us) {
    Moment *out = &m->moments[m->written % BFL_MOMENTS];
    out->due_us = due_us;
    for (int32_t i = 0; i < BFL_METER_BARS; i++) {
        float mean = m->power[i] / (float)size;
        out->level[i] = judge(m, i, mean > 0.0f ? fmaxf(10.0f * log10f(mean), BFL_SILENT_DB) : BFL_SILENT_DB);
    }
    m->written += 1;
    m->gathered = 0;
    memset(m->power, 0, sizeof(m->power));
}

void bfl_meter_feed(const float *pcm, int32_t frames, int32_t rate, int64_t delay_ms) {
    Meter *m = &g_meter;
    pthread_mutex_lock(&m->mu);
    tune(m, rate);
    int32_t size = rate * BFL_MOMENT_MS / 1000;
    int64_t start = song_us(m) + delay_ms * 1000;
    for (int32_t i = 0; i < frames; i++) {
        hear(m, (pcm[i * 2] + pcm[i * 2 + 1]) * 0.5f);
        m->gathered += 1;
        if (m->gathered == size) keep_moment(m, size, start + (int64_t)(i + 1 - size) * 1000000 / rate);
    }
    pthread_mutex_unlock(&m->mu);
}

void bfl_meter_hold(int32_t on) {
    Meter *m = &g_meter;
    pthread_mutex_lock(&m->mu);
    int64_t now = clock_us();
    if (on && !m->held) m->held_us = now;
    if (!on && m->held) m->still_us += now - m->held_us;
    m->held = on != 0;
    pthread_mutex_unlock(&m->mu);
}

void bfl_meter_clear(void) {
    bfl_meter_hold(0);
    pthread_mutex_lock(&g_meter.mu);
    g_meter.written = 0;
    g_meter.gathered = 0;
    memset(g_meter.power, 0, sizeof(g_meter.power));
    pthread_mutex_unlock(&g_meter.mu);
}

static const Moment *moment(const Meter *m, uint64_t back) {
    return &m->moments[(m->written - back) % BFL_MOMENTS];
}

static uint64_t newest_due(const Meter *m, uint64_t kept, int64_t now) {
    uint64_t back = 1;
    while (back <= kept && moment(m, back)->due_us > now) back++;
    return back;
}

static void keep_loudest(const Moment *x, float *out) {
    for (int32_t i = 0; i < BFL_METER_BARS; i++) out[i] = fmaxf(out[i], x->level[i]);
}

static void gather_since_last_read(const Meter *m, int64_t now, float *out) {
    uint64_t kept = m->written < BFL_MOMENTS ? m->written : BFL_MOMENTS;
    uint64_t newest = newest_due(m, kept, now);
    for (uint64_t back = newest; back <= kept; back++) {
        int64_t due = moment(m, back)->due_us;
        if (now - due > BFL_STALE_US || (back > newest && due <= m->read_us)) return;
        keep_loudest(moment(m, back), out);
    }
}

void bfl_meter_read(float *out) {
    Meter *m = &g_meter;
    memset(out, 0, sizeof(float) * BFL_METER_BARS);
    pthread_mutex_lock(&m->mu);
    int64_t now = song_us(m);
    gather_since_last_read(m, now, out);
    m->read_us = now;
    pthread_mutex_unlock(&m->mu);
}
