#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <errno.h>
#include <pthread.h>

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int raised;
} Signal;

static int hold_retries;
static int backoffs;
static Signal retrying = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };
static Signal blocked = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };
static Signal gated = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };
static Signal released = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };

static void raise_signal(Signal *s) {
    pthread_mutex_lock(&s->mu);
    s->raised++;
    pthread_cond_signal(&s->cv);
    pthread_mutex_unlock(&s->mu);
}

static void await_signal(Signal *s) {
    pthread_mutex_lock(&s->mu);
    while (!s->raised) pthread_cond_wait(&s->cv, &s->mu);
    s->raised--;
    pthread_mutex_unlock(&s->mu);
}

static int fake_timedwait(pthread_cond_t *cv, pthread_mutex_t *mu, const struct timespec *at) {
    (void)at;
    backoffs++;
    if (!hold_retries) return ETIMEDOUT;
    raise_signal(&retrying);
    return pthread_cond_wait(cv, mu);
}

#define pthread_cond_timedwait fake_timedwait
#include "engine.c"
#undef NDEBUG
#include <assert.h>
#include <libavutil/time.h>

#ifdef _WIN32
#define sched_yield SwitchToThread
#endif

#define RUNS 21
#define TONE_MS 1000
#define TONE_FRAMES (BFL_RATE * TONE_MS / 1000)

static char tone[256];
static char resampled_tone[256];
static char first_half[256];
static char second_half[256];
static float heard_pcm[TONE_FRAMES * 4 * 2];

struct BflSink {
    BflStop stop;
};

static struct {
    int opens, writes, fail_at, fail_from, refuse_open, block_at, gate_at, held, flushes, drains;
    int64_t latency, frames, kept, first_pcm_us, lost_us, back_us;
} fake;

BflSink *bfl_sink_open(int32_t rate, BflStop stop, char *err, int32_t cap) {
    (void)rate;
    fake.opens++;
    if (fake.refuse_open) {
        snprintf(err, (size_t)cap, "no device");
        return NULL;
    }
    BflSink *s = calloc(1, sizeof(*s));
    s->stop = stop;
    return s;
}

static int32_t block_until_stopped(BflSink *s) {
    raise_signal(&blocked);
    while (!s->stop.callback(s->stop.opaque)) sched_yield();
    return -1;
}

static int32_t lose_device(void) {
    fake.lost_us = av_gettime_relative();
    return -1;
}

static void stamp_pcm(void) {
    int64_t now = av_gettime_relative();
    if (!fake.first_pcm_us) fake.first_pcm_us = now;
    if (fake.lost_us && !fake.back_us) fake.back_us = now;
}

static void keep_pcm(const float *pcm, int32_t frames) {
    assert(fake.kept + frames <= TONE_FRAMES * 4);
    memcpy(heard_pcm + fake.kept * 2, pcm, (size_t)frames * 2 * sizeof(float));
    fake.kept += frames;
    fake.frames += frames;
}

static void pass_gate(void) {
    if (fake.writes != fake.gate_at) return;
    raise_signal(&gated);
    await_signal(&released);
}

int32_t bfl_sink_write(BflSink *s, const float *pcm, int32_t frames, char *err, int32_t cap) {
    (void)err;
    (void)cap;
    fake.writes++;
    pass_gate();
    if (fake.writes == fake.block_at) return block_until_stopped(s);
    if (fake.writes == fake.fail_at || (fake.fail_from && fake.writes >= fake.fail_from)) return lose_device();
    stamp_pcm();
    keep_pcm(pcm, frames);
    return 0;
}

int64_t bfl_sink_latency_ms(BflSink *s) { return s ? fake.latency : 0; }
void bfl_sink_warm(void) {}
void bfl_sink_hold(BflSink *s, int32_t on) { (void)s; fake.held = on; }
void bfl_sink_wake(BflSink *s) { (void)s; }
void bfl_sink_drain(BflSink *s) { (void)s; fake.drains++; }
void bfl_sink_flush(BflSink *s) {
    (void)s;
    fake.flushes++;
    fake.kept = 0;
}
void bfl_sink_close(BflSink *s) { free(s); }

static int16_t tone_sample(int32_t frame) { return (int16_t)(frame % 9600 * 3 - 14400); }

static void write_tone(char *path, const char *dir, const char *name, uint32_t rate, int32_t from, int32_t frames) {
    static int16_t pcm[TONE_FRAMES * 2];
    uint32_t size = (uint32_t)frames * 4;
    struct {
        uint32_t riff, size, wave, fmt, fmt_size;
        uint16_t format, channels;
        uint32_t rate, byte_rate;
        uint16_t align, bits;
        uint32_t data, data_size;
    } head = {
        MKTAG('R', 'I', 'F', 'F'), 36 + size, MKTAG('W', 'A', 'V', 'E'), MKTAG('f', 'm', 't', ' '), 16,
        1, 2, rate, rate * 4, 4, 16, MKTAG('d', 'a', 't', 'a'), size,
    };
    for (int32_t i = 0; i < frames * 2; i++) pcm[i] = tone_sample(from + i / 2);
    snprintf(path, sizeof(tone), "%s/%s.wav", dir, name);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(&head, sizeof(head), 1, f) == 1 && fwrite(pcm, size, 1, f) == 1);
    assert(fclose(f) == 0);
}

typedef struct {
    int64_t state, failure, pos, dur, frames, track;
} Seen;

static Seen look(BflEngine *e) {
    int64_t out[BFL_SNAP_LEN];
    bfl_snapshot(e, out);
    return (Seen){ out[BFL_SNAP_STATE], out[BFL_SNAP_FAILURE], out[BFL_SNAP_POS], out[BFL_SNAP_DUR], out[BFL_SNAP_FRAMES], out[BFL_SNAP_TRACK] };
}

static BflEngine *load(const char *path) {
    BflEngine *e = bfl_create(0);
    assert(e && bfl_load(e, path, "") == 0);
    return e;
}

static void expect_end(BflEngine *e, int state, int failure, int64_t pos) {
    assert(bfl_wait_done(e) == state);
    assert(look(e).failure == failure);
    assert(look(e).pos == pos);
    bfl_destroy(e);
}

static void a_resampled_song_plays_to_its_last_frame(void) {
    memset(&fake, 0, sizeof(fake));
    expect_end(load(resampled_tone), BFL_ENDED, BFL_FAILURE_NONE, TONE_MS);
    printf("44.1 kHz second: %lld of %d frames\n", (long long)fake.frames, TONE_FRAMES);
    assert(fake.frames == TONE_FRAMES);
}

static BflEngine *load_gated(const char *path, int gate_at, int64_t latency) {
    memset(&fake, 0, sizeof(fake));
    fake.gate_at = gate_at;
    fake.latency = latency;
    BflEngine *e = bfl_create(0);
    bfl_set_volume(e, 100, 0);
    assert(bfl_load(e, path, "") == 0);
    await_signal(&gated);
    return e;
}

static void a_seek_leaves_nothing_in_the_resampler(void) {
    BflEngine *e = load_gated(resampled_tone, 3, 0);
    bfl_seek_ms(e, 0, 0);
    raise_signal(&released);
    expect_end(e, BFL_ENDED, BFL_FAILURE_NONE, TONE_MS);
    printf("44.1 kHz second after a seek: %lld of %d frames\n", (long long)fake.kept, TONE_FRAMES);
    assert(fake.flushes == 1 && fake.kept == TONE_FRAMES);
}

static void write_quiet_mp3(char *path, const char *dir, int32_t frames) {
    static const uint8_t frame[1044] = {0xFF, 0xFB, 0xE0};
    snprintf(path, sizeof(tone), "%s/quiet.mp3", dir);
    FILE *f = fopen(path, "wb");
    for (int32_t i = 0; i < frames; i++) assert(f && fwrite(frame, sizeof(frame), 1, f) == 1);
    assert(fclose(f) == 0);
}

static void a_seek_in_an_mp3_reads_only_what_it_plays(const char *dir) {
    char path[sizeof(tone)];
    write_quiet_mp3(path, dir, 6891);
    BflEngine *e = load_gated(path, 1, 0);
    int64_t before = e->cur->fmt->pb->bytes_read;
    fake.gate_at = 2;
    bfl_seek_ms(e, 0, 120000);
    raise_signal(&released);
    await_signal(&gated);
    int64_t read = e->cur->fmt->pb->bytes_read - before;
    printf("a jump of two minutes in an MP3 reads %lld KB, stands at %lld ms\n", (long long)read / 1024, (long long)e->cur->end_ms);
    assert(read < 512 * 1024 && llabs(e->cur->end_ms - 120000) < 100);
    fake.gate_at = 0;
    bfl_stop(e);
    raise_signal(&released);
    bfl_wait_done(e);
    bfl_destroy(e);
}

static void await_ready(BflEngine *e) {
    pthread_mutex_lock(&e->mu);
    while (!e->next_ready) pthread_cond_wait(&e->cv, &e->mu);
    pthread_mutex_unlock(&e->mu);
}

static void await_opened_or_dropped(BflEngine *e) {
    pthread_mutex_lock(&e->mu);
    while (e->has_next_job || (e->next && !e->next_ready && !has_dropped_next(e))) pthread_cond_wait(&e->cv, &e->mu);
    pthread_mutex_unlock(&e->mu);
}

static BflEngine *load_pair(int64_t latency) {
    BflEngine *e = load_gated(first_half, 1, latency);
    bfl_prepare(e, 7, second_half, "");
    await_ready(e);
    return e;
}

static void release_until(int write) {
    fake.gate_at = write;
    raise_signal(&released);
    await_signal(&gated);
}

static void expect_whole_tone(void) {
    assert(fake.kept == TONE_FRAMES);
    for (int32_t i = 0; i < TONE_FRAMES * 2; i++) assert(heard_pcm[i] == (float)tone_sample(i / 2) / 32768.0f);
}

static int writes_of_first_half(void) {
    memset(&fake, 0, sizeof(fake));
    expect_end(load(first_half), BFL_ENDED, BFL_FAILURE_NONE, TONE_MS / 2);
    return fake.writes;
}

static void a_ready_song_follows_without_a_gap(void) {
    BflEngine *e = load_pair(0);
    raise_signal(&released);
    assert(bfl_wait_done(e) == BFL_ENDED);
    Seen last = look(e);
    assert(last.track == 7 && last.pos == TONE_MS / 2 && last.dur == TONE_MS / 2);
    bfl_destroy(e);
    expect_whole_tone();
    assert(fake.opens == 1 && fake.flushes == 0 && fake.drains == 1);
}

static BflEngine *hold_at_boundary(int split) {
    BflEngine *e = load_pair(100);
    release_until(split + 2);
    Seen now = look(e);
    assert(now.state == BFL_PLAYING && now.track == 0 && now.pos >= 400 && now.pos < 500);
    return e;
}

static void the_next_song_shows_only_once_it_is_heard(int split) {
    BflEngine *e = hold_at_boundary(split);
    uint64_t seq = bfl_state_seq(e);
    fake.gate_at = 0;
    raise_signal(&released);
    assert(bfl_wait_change(e, seq) > seq && look(e).track == 7);
    expect_end(e, BFL_ENDED, BFL_FAILURE_NONE, TONE_MS / 2);
    expect_whole_tone();
}

static void a_seek_at_the_boundary_stays_in_the_song_that_is_heard(int split) {
    BflEngine *e = hold_at_boundary(split);
    bfl_seek_ms(e, 7, 50);
    assert(look(e).pos >= 400);
    bfl_seek_ms(e, 0, 0);
    release_until(split + 4);
    assert(look(e).track == 0 && look(e).pos < 400 && fake.flushes == 1);
    await_ready(e);
    raise_signal(&released);
    assert(bfl_wait_done(e) == BFL_ENDED && look(e).track == 7);
    bfl_destroy(e);
    expect_whole_tone();
    assert(fake.opens == 1);
}

static void a_device_lost_at_the_boundary_replays_what_was_not_heard(int split) {
    BflEngine *e = hold_at_boundary(split);
    fake.fail_at = split + 2;
    fake.gate_at = split + 3;
    raise_signal(&released);
    await_signal(&gated);
    assert(look(e).track == 0 && fake.opens == 2);
    await_ready(e);
    raise_signal(&released);
    assert(bfl_wait_done(e) == BFL_ENDED && look(e).track == 7);
    bfl_destroy(e);
}

static void a_pause_at_the_boundary_holds_and_resumes(int split) {
    BflEngine *e = hold_at_boundary(split);
    bfl_set_paused(e, 1);
    assert(look(e).state == BFL_PAUSED && look(e).track == 0 && fake.held == 1);
    raise_signal(&released);
    bfl_set_paused(e, 0);
    expect_end(e, BFL_ENDED, BFL_FAILURE_NONE, TONE_MS / 2);
    expect_whole_tone();
    assert(fake.held == 0 && fake.flushes == 0);
}

static void a_stop_at_the_boundary_stops_both_songs(int split) {
    BflEngine *e = hold_at_boundary(split);
    bfl_stop(e);
    raise_signal(&released);
    assert(bfl_wait_done(e) == BFL_STOPPED);
    bfl_destroy(e);
}

static void expect_only_first_half(BflEngine *e) {
    raise_signal(&released);
    assert(bfl_wait_done(e) == BFL_ENDED && look(e).track == 0);
    bfl_destroy(e);
    assert(fake.frames == TONE_FRAMES / 2 && fake.drains == 1);
}

static void a_withdrawn_or_broken_next_song_ends_as_before(void) {
    BflEngine *e = load_pair(0);
    bfl_prepare(e, 0, "", "");
    expect_only_first_half(e);
    e = load_gated(first_half, 1, 0);
    bfl_prepare(e, 7, "missing.wav", "");
    await_opened_or_dropped(e);
    expect_only_first_half(e);
}

static void the_last_song_prepared_is_the_one_that_follows(void) {
    BflEngine *e = load_pair(0);
    bfl_prepare(e, 8, resampled_tone, "");
    await_ready(e);
    raise_signal(&released);
    assert(bfl_wait_done(e) == BFL_ENDED && look(e).track == 8 && look(e).dur == TONE_MS);
    bfl_destroy(e);
    assert(fake.frames == TONE_FRAMES / 2 + TONE_FRAMES && fake.opens == 1);
}

static void check_boundary(void) {
    int split = writes_of_first_half();
    a_ready_song_follows_without_a_gap();
    the_next_song_shows_only_once_it_is_heard(split);
    a_seek_at_the_boundary_stays_in_the_song_that_is_heard(split);
    a_device_lost_at_the_boundary_replays_what_was_not_heard(split);
    a_pause_at_the_boundary_holds_and_resumes(split);
    a_stop_at_the_boundary_stops_both_songs(split);
    a_withdrawn_or_broken_next_song_ends_as_before();
    the_last_song_prepared_is_the_one_that_follows();
}

static void a_lost_device_reopens_and_replays(void) {
    memset(&fake, 0, sizeof(fake));
    fake.fail_at = 3;
    expect_end(load(tone), BFL_ENDED, BFL_FAILURE_NONE, TONE_MS);
    assert(fake.opens == 2 && fake.frames > TONE_FRAMES - BFL_RATE / 1000);
}

static void a_dead_device_gives_up_where_it_was_heard(void) {
    memset(&fake, 0, sizeof(fake));
    fake.fail_from = 4;
    fake.latency = 20;
    BflEngine *e = load(tone);
    assert(bfl_wait_done(e) == BFL_FAILED);
    int64_t pos = look(e).pos;
    int64_t written_ms = fake.frames * 1000 / BFL_RATE;
    assert(pos > 0 && llabs(pos - (written_ms - fake.latency)) <= 1);
    expect_end(e, BFL_FAILED, BFL_FAILURE_OUTPUT, pos);
    assert(fake.opens == BFL_OUTPUT_TRIES);
}

static void a_missing_device_reports_output(void) {
    memset(&fake, 0, sizeof(fake));
    fake.refuse_open = 1;
    BflEngine *e = load(tone);
    bfl_wait_done(e);
    uint8_t why[32];
    bfl_last_error(e, why, sizeof(why));
    assert(strcmp((char *)why, "no device") == 0);
    expect_end(e, BFL_FAILED, BFL_FAILURE_OUTPUT, 0);
    assert(fake.opens == BFL_OUTPUT_TRIES);
}

static void stop_interrupts_a_blocked_write(void) {
    memset(&fake, 0, sizeof(fake));
    fake.block_at = 1;
    BflEngine *e = load(tone);
    await_signal(&blocked);
    bfl_stop(e);
    expect_end(e, BFL_STOPPED, BFL_FAILURE_NONE, 0);
    assert(fake.opens == 1);
}

static void pause_holds_sink_immediately_and_wakes_waiter(void) {
    memset(&fake, 0, sizeof(fake));
    fake.block_at = 2;
    BflEngine *e = load(tone);
    await_signal(&blocked);
    uint64_t seq = bfl_state_seq(e);
    bfl_set_paused(e, 1);
    assert(fake.held == 1 && look(e).state == BFL_PAUSED);
    assert(bfl_wait_change(e, seq) > seq);
    bfl_unwatch(e);
    assert(bfl_wait_change(e, bfl_state_seq(e)) == 0);
    bfl_stop(e);
    assert(bfl_wait_done(e) == BFL_STOPPED && look(e).failure == BFL_FAILURE_NONE);
    bfl_destroy(e);
}

static void a_new_song_interrupts_output_retries(void) {
    memset(&fake, 0, sizeof(fake));
    fake.fail_at = 1;
    hold_retries = 1;
    BflEngine *e = load(tone);
    await_signal(&retrying);
    assert(bfl_load(e, tone, "") == 0);
    expect_end(e, BFL_ENDED, BFL_FAILURE_NONE, TONE_MS);
    hold_retries = 0;
}

static void quit_interrupts_output_retries(void) {
    memset(&fake, 0, sizeof(fake));
    fake.refuse_open = 1;
    hold_retries = 1;
    BflEngine *e = load(tone);
    await_signal(&retrying);
    bfl_destroy(e);
    hold_retries = 0;
}

static void expect_undecodable(const char *dir, const uint8_t *head, size_t head_len, int copies) {
    char path[256];
    snprintf(path, sizeof(path), "%s/unreadable", dir);
    FILE *f = fopen(path, "wb");
    assert(f);
    uint8_t body[64];
    memset(body, 0xFF, sizeof(body));
    memcpy(body, head, head_len);
    for (int i = 0; i < copies; i++) fwrite(body, 1, sizeof(body), f);
    fclose(f);
    expect_end(load(path), BFL_FAILED, BFL_FAILURE_DECODE, 0);
}

static void unreadable_audio_reports_decode(const char *dir) {
    memset(&fake, 0, sizeof(fake));
    static const uint8_t adts[7] = { 0xFF, 0xF1, 0x50, 0x80, 0x08, 0x1F, 0xFC };
    expect_undecodable(dir, (const uint8_t *)"plain", 5, 4);
    expect_undecodable(dir, adts, sizeof(adts), 400);
}

static int by_size(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a;
    int64_t y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

static void report(const char *name, int64_t *us) {
    qsort(us, RUNS, sizeof(*us), by_size);
    printf("%s: median %lld us, max %lld us (%d runs)\n", name, (long long)us[RUNS / 2], (long long)us[RUNS - 1], RUNS);
}

static int64_t play_fixture(BflEngine *e, int fail_at) {
    memset(&fake, 0, sizeof(fake));
    fake.fail_at = fail_at;
    int64_t asked_us = av_gettime_relative();
    assert(bfl_load(e, tone, "") == 0);
    assert(bfl_wait_done(e) == BFL_ENDED);
    return asked_us;
}

static void measure_latency(void) {
    int64_t play[RUNS], recovery[RUNS];
    BflEngine *e = load(tone);
    bfl_wait_done(e);
    backoffs = 0;
    for (int i = 0; i < RUNS; i++) {
        int64_t asked_us = play_fixture(e, 0);
        play[i] = fake.first_pcm_us - asked_us;
        play_fixture(e, 3);
        assert(fake.opens == 1 && fake.back_us >= fake.lost_us && fake.frames > TONE_FRAMES - BFL_RATE / 1000);
        recovery[i] = fake.back_us - fake.lost_us;
    }
    assert(backoffs == 0);
    bfl_destroy(e);
    report("play to first PCM", play);
    report("lost output to next PCM", recovery);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    write_tone(tone, argv[1], "tone", BFL_RATE, 0, TONE_FRAMES);
    write_tone(resampled_tone, argv[1], "resampled", 44100, 0, 44100);
    write_tone(first_half, argv[1], "first", BFL_RATE, 0, TONE_FRAMES / 2);
    write_tone(second_half, argv[1], "second", BFL_RATE, TONE_FRAMES / 2, TONE_FRAMES / 2);
    a_resampled_song_plays_to_its_last_frame();
    a_seek_leaves_nothing_in_the_resampler();
    a_seek_in_an_mp3_reads_only_what_it_plays(argv[1]);
    check_boundary();
    a_lost_device_reopens_and_replays();
    a_dead_device_gives_up_where_it_was_heard();
    a_missing_device_reports_output();
    stop_interrupts_a_blocked_write();
    pause_holds_sink_immediately_and_wakes_waiter();
    a_new_song_interrupts_output_retries();
    quit_interrupts_output_retries();
    unreadable_audio_reports_decode(argv[1]);
    measure_latency();
    return 0;
}
