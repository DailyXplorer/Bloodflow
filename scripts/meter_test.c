#include "meter.c"
#undef NDEBUG
#include <assert.h>
#include <stdio.h>

#ifdef _WIN32
#define nanosleep(span, left) Sleep((DWORD)((span)->tv_nsec / 1000000))
#endif

#define RATE 48000
#define SECONDS 4
#define BEAT (RATE / 2)
#define CHUNK 1152
#define MOMENT (RATE * BFL_MOMENT_MS / 1000)

static float song[RATE * SECONDS * 2];

static void put(int32_t at, float x) { song[at * 2] = song[at * 2 + 1] = x; }

static void write_beats(void) {
    uint32_t dice = 1;
    for (int32_t i = 0; i < RATE * SECONDS; i++) {
        float age = (float)(i % BEAT) / RATE;
        dice = dice * 1103515245u + 12345u;
        float hiss = ((float)(dice >> 16 & 0x7fff) / 16384.0f - 1.0f) * 0.02f;
        put(i, sinf(BFL_TAU * 60.0f * age) * expf(-age * 18.0f) * 0.7f + hiss);
    }
}

static void feed_song(int32_t seconds, int64_t delay_ms) {
    for (int32_t at = 0; at < RATE * seconds; at += CHUNK) {
        int32_t left = RATE * seconds - at;
        bfl_meter_feed(song + at * 2, left < CHUNK ? left : CHUNK, RATE, delay_ms + (int64_t)at * 1000 / RATE);
    }
}

static float loudest(const float *level) {
    float most = 0.0f;
    for (int32_t i = 0; i < BFL_METER_BARS; i++) most = fmaxf(most, level[i]);
    return most;
}

static void check_the_bass_bar_jumps_on_every_beat(void) {
    feed_song(SECONDS, 0);
    uint64_t per_beat = BEAT / MOMENT;
    for (uint64_t n = per_beat * 4; n + per_beat <= g_meter.written; n += per_beat) {
        float hit = g_meter.moments[n % BFL_MOMENTS].level[0];
        float rest = g_meter.moments[(n + per_beat - 3) % BFL_MOMENTS].level[0];
        assert(hit > 0.75f && rest < 0.45f);
    }
}

static void check_a_slow_reader_meets_every_beat(void) {
    float level[BFL_METER_BARS];
    float was = 1.0f;
    int32_t beats = 0;
    bfl_meter_clear();
    feed_song(SECONDS, 0);
    g_meter.still_us -= 1500000;
    for (int32_t i = 0; i < 36; i++) {
        g_meter.still_us -= 66000;
        bfl_meter_read(level);
        beats += level[0] > 0.75f && was <= 0.75f;
        was = level[0];
    }
    assert(beats == 4);
}

static void check_moments_wait_for_the_speakers(void) {
    float level[BFL_METER_BARS];
    bfl_meter_clear();
    feed_song(1, 400);
    bfl_meter_read(level);
    assert(loudest(level) == 0.0f);
    g_meter.still_us -= 450000;
    bfl_meter_read(level);
    assert(loudest(level) > 0.5f);
}

static void check_a_pause_stops_the_clock(void) {
    bfl_meter_hold(1);
    int64_t was = song_us(&g_meter);
    struct timespec nap = { 0, 30000000 };
    nanosleep(&nap, NULL);
    assert(song_us(&g_meter) == was);
    bfl_meter_hold(1);
    bfl_meter_hold(0);
    int64_t now = song_us(&g_meter);
    assert(now >= was && now < was + 20000);
}

static void check_silence_and_old_sound_rest(void) {
    float level[BFL_METER_BARS];
    bfl_meter_clear();
    bfl_meter_read(level);
    assert(loudest(level) == 0.0f);
    memset(song, 0, sizeof(song));
    feed_song(SECONDS, -SECONDS * 1000);
    bfl_meter_read(level);
    assert(loudest(level) == 0.0f);
    g_meter.still_us -= 10000000;
    bfl_meter_read(level);
    assert(loudest(level) == 0.0f);
}

int main(void) {
    write_beats();
    check_the_bass_bar_jumps_on_every_beat();
    check_a_slow_reader_meets_every_beat();
    check_moments_wait_for_the_speakers();
    check_a_pause_stops_the_clock();
    check_silence_and_old_sound_rest();
    puts("checked the beat, its delay, pauses and silence");
    return 0;
}
