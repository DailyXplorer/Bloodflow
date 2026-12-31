#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include "chunk_io.h"
#include "deadline.h"
#include "engine.h"
#include "meter.h"
#include "sink.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __APPLE__
#include <mach/mach.h>
#include <pthread/qos.h>
#endif

#ifdef _WIN32
#include <psapi.h>
#endif

#define BFL_STOPPED 0
#define BFL_LOADING 1
#define BFL_PLAYING 2
#define BFL_PAUSED 3
#define BFL_ENDED 4
#define BFL_FAILED 5
#define BFL_RATE 48000
#define BFL_URL_CAP 4096
#define BFL_SEAL_CAP 64
#define BFL_ERR_CAP 256
#define BFL_AT_END 1
#define BFL_CUT_OFF 2
#define BFL_BROKEN 3
#define BFL_GO_ON 4
#define BFL_PCM_SAMPLES 8192
#define BFL_BAD_PACKETS 50
#define BFL_SILENCE_US "10000000"
#define BFL_OUTPUT_TRIES 5
#define BFL_OUTPUT_RETRY_MS 250
#define BFL_OUTPUT_PROVEN_MS 1000

#define BFL_FAILURE_NONE 0
#define BFL_FAILURE_NETWORK 1
#define BFL_FAILURE_DECODE 2
#define BFL_FAILURE_OUTPUT 3

typedef struct {
    BflEngine *engine;
    uint64_t track;
    atomic_int ahead;
    atomic_int dropped;
    AVFormatContext *fmt;
    BflChunkIo *chunk;
    AVCodecContext *dec;
    SwrContext *swr;
    AVPacket *pkt;
    AVFrame *frame;
    float *pcm;
    int32_t stream_idx;
    int64_t skip_to_ms;
    int64_t end_ms;
    int64_t heard_ms;
    int64_t lost_ms;
    int32_t output_tries;
    int32_t bad_packets;
    int32_t has_decoded;
} DecodeCtx;

struct BflEngine {
    pthread_t thread;
    pthread_t preparer;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    pthread_rwlock_t sink_rw;
    BflSink *sink;
    DecodeCtx *cur;
    DecodeCtx *tail;
    DecodeCtx *next;
    int32_t next_ready;
    int32_t has_next_job;
    uint64_t next_track;
    char next_url[BFL_URL_CAP];
    char next_seal[BFL_SEAL_CAP];
    uint64_t track;
    int32_t null_output;
    int32_t has_job;
    int32_t busy;
    uint64_t generation;
    char url[BFL_URL_CAP];
    char seal[BFL_SEAL_CAP];
    char err_msg[BFL_ERR_CAP];
    atomic_int state;
    atomic_int failure;
    atomic_int paused;
    atomic_int stop_req;
    atomic_int quit_req;
    atomic_int unwatched;
    atomic_int opened;
    atomic_int volume_pct;
    atomic_int muted;
    atomic_llong pos_ms;
    atomic_llong dur_ms;
    atomic_llong seek_ms;
    atomic_ullong frames_decoded;
    atomic_ullong state_seq;
};

static void copy_cstr(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    snprintf(dst, cap, "%s", src);
}

static int32_t is_aborted(BflEngine *e) {
    return atomic_load(&e->stop_req) || atomic_load(&e->quit_req);
}

static int32_t has_seek(BflEngine *e) {
    return atomic_load(&e->seek_ms) >= 0;
}

static int is_interrupted(void *opaque) {
    DecodeCtx *c = (DecodeCtx *)opaque;
    BflEngine *e = c->engine;
    if (atomic_load(&c->ahead)) return atomic_load(&c->dropped);
    return is_aborted(e) || (atomic_load(&e->opened) && has_seek(e));
}

static int is_sink_interrupted(void *opaque) {
    BflEngine *e = (BflEngine *)opaque;
    return is_aborted(e) || has_seek(e);
}

static void bump_state(BflEngine *e, int32_t state) {
    atomic_store(&e->state, state);
    atomic_fetch_add(&e->state_seq, 1);
    pthread_cond_broadcast(&e->cv);
}

static void record_error(BflEngine *e, int32_t failure, const char *msg) {
    pthread_mutex_lock(&e->mu);
    if (!e->has_job && !is_aborted(e)) {
        copy_cstr(e->err_msg, BFL_ERR_CAP, msg);
        atomic_store(&e->failure, failure);
        bump_state(e, BFL_FAILED);
    }
    pthread_mutex_unlock(&e->mu);
}

static void set_state(BflEngine *e, int32_t state) {
    pthread_mutex_lock(&e->mu);
    if (!e->has_job) bump_state(e, state);
    pthread_mutex_unlock(&e->mu);
}

static void hold_sink(BflEngine *e, int32_t on) {
    pthread_rwlock_rdlock(&e->sink_rw);
    if (e->sink) bfl_sink_hold(e->sink, on);
    pthread_rwlock_unlock(&e->sink_rw);
    bfl_meter_hold(on);
}

static void flush_sink(BflEngine *e) {
    bfl_sink_flush(e->sink);
    bfl_meter_clear();
}

static void wake_sink(BflEngine *e) {
    pthread_rwlock_rdlock(&e->sink_rw);
    if (e->sink) bfl_sink_wake(e->sink);
    pthread_rwlock_unlock(&e->sink_rw);
}

static void poke_source(DecodeCtx *c) {
    if (c && c->chunk) bfl_chunk_io_poke(c->chunk);
}

static void drop_next(BflEngine *e) {
    e->has_next_job = 0;
    e->next_ready = 0;
    e->next_track = 0;
    if (!e->next) return;
    atomic_store(&e->next->dropped, 1);
    poke_source(e->next);
    pthread_cond_broadcast(&e->cv);
}

static void close_sink(BflEngine *e) {
    pthread_rwlock_wrlock(&e->sink_rw);
    BflSink *s = e->sink;
    e->sink = NULL;
    pthread_rwlock_unlock(&e->sink_rw);
    if (s) bfl_sink_close(s);
}

static int32_t wait_before_try(BflEngine *e, int32_t tries) {
    if (tries == 0) return !is_aborted(e);
    struct timespec at = bfl_deadline((int64_t)BFL_OUTPUT_RETRY_MS << (tries - 1));
    pthread_mutex_lock(&e->mu);
    while (!is_aborted(e) && pthread_cond_timedwait(&e->cv, &e->mu, &at) == 0) {}
    pthread_mutex_unlock(&e->mu);
    return !is_aborted(e);
}

static void try_outputs(BflEngine *e, DecodeCtx *c, char *err) {
    BflStop stop = { is_sink_interrupted, e };
    while (!e->sink && c->output_tries < BFL_OUTPUT_TRIES && wait_before_try(e, c->output_tries)) {
        c->output_tries += 1;
        BflSink *s = bfl_sink_open(BFL_RATE, stop, err, BFL_ERR_CAP);
        pthread_rwlock_wrlock(&e->sink_rw);
        e->sink = s;
        pthread_rwlock_unlock(&e->sink_rw);
    }
}

static int32_t open_output(BflEngine *e, DecodeCtx *c) {
    if (e->null_output || e->sink) return 0;
    char err[BFL_ERR_CAP] = {0};
    try_outputs(e, c, err);
    if (e->sink) return 0;
    record_error(e, BFL_FAILURE_OUTPUT, err[0] ? err : "audio output failed");
    return -1;
}

static void replay_from(BflEngine *e, int64_t ms) {
    pthread_mutex_lock(&e->mu);
    if (!e->has_job && atomic_load(&e->seek_ms) < 0) atomic_store(&e->seek_ms, ms);
    pthread_mutex_unlock(&e->mu);
}

static int32_t recover_output(BflEngine *e) {
    DecodeCtx *c = e->tail ? e->tail : e->cur;
    close_sink(e);
    if (llabs(c->heard_ms - c->lost_ms) >= BFL_OUTPUT_PROVEN_MS) c->output_tries = 0;
    c->lost_ms = c->heard_ms;
    if (open_output(e, c) < 0) return -1;
    replay_from(e, c->heard_ms);
    return 0;
}

static void free_source(DecodeCtx *c) {
    if (!c) return;
    free(c->pcm);
    av_frame_free(&c->frame);
    av_packet_free(&c->pkt);
    swr_free(&c->swr);
    avcodec_free_context(&c->dec);
    avformat_close_input(&c->fmt);
    bfl_chunk_io_close(c->chunk);
    free(c);
}

static AVDictionary *build_probe_opts(void) {
    AVDictionary *opts = NULL;
    av_dict_set(&opts, "probesize", "65536", 0);
    av_dict_set(&opts, "analyzeduration", "500000", 0);
    av_dict_set(&opts, "fflags", "fastseek", 0);
    return opts;
}

static AVDictionary *build_open_opts(const char *url) {
    AVDictionary *opts = build_probe_opts();
    if (strncmp(url, "http://", 7) == 0 || strncmp(url, "https://", 8) == 0) {
        av_dict_set(&opts, "icy", "0", 0);
        av_dict_set(&opts, "reconnect", "1", 0);
        av_dict_set(&opts, "reconnect_streamed", "1", 0);
        av_dict_set(&opts, "reconnect_delay_max", "2", 0);
        av_dict_set(&opts, "rw_timeout", BFL_SILENCE_US, 0);
        av_dict_set(&opts, "user_agent", BFL_AGENT, 0);
    }
    return opts;
}

static int32_t open_chunked(DecodeCtx *c, const char *url, const char *seal) {
    BflChunkIo *chunk = bfl_chunk_io_open(url, seal, (AVIOInterruptCB){ is_interrupted, c }, &c->fmt);
    if (!chunk) return AVERROR(ENOMEM);
    pthread_mutex_lock(&c->engine->mu);
    c->chunk = chunk;
    pthread_mutex_unlock(&c->engine->mu);
    AVDictionary *opts = build_probe_opts();
    int32_t rc = avformat_open_input(&c->fmt, NULL, NULL, &opts);
    av_dict_free(&opts);
    return rc;
}

static int32_t open_direct(DecodeCtx *c, const char *url) {
    c->fmt = avformat_alloc_context();
    if (!c->fmt) return AVERROR(ENOMEM);
    c->fmt->interrupt_callback = (AVIOInterruptCB){ is_interrupted, c };
    AVDictionary *opts = build_open_opts(url);
    int rc = avformat_open_input(&c->fmt, url, NULL, &opts);
    av_dict_free(&opts);
    return rc;
}

static int32_t open_input_fmt(DecodeCtx *c, const char *url, const char *seal) {
    int32_t rc = bfl_needs_chunk_io(seal) ? open_chunked(c, url, seal) : open_direct(c, url);
    return rc < 0 ? rc : avformat_find_stream_info(c->fmt, NULL);
}

static int32_t open_failure(DecodeCtx *c, int32_t rc) {
    if (c->chunk && bfl_chunk_io_failed(c->chunk)) return BFL_FAILURE_NETWORK;
    return rc == AVERROR_INVALIDDATA || rc == AVERROR(EINVAL) ? BFL_FAILURE_DECODE : BFL_FAILURE_NETWORK;
}

static int32_t open_decoder(DecodeCtx *c) {
    const AVCodec *codec = NULL;
    c->stream_idx = av_find_best_stream(c->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    if (c->stream_idx < 0 || !codec) return -1;
    c->dec = avcodec_alloc_context3(codec);
    if (!c->dec) return -1;
    AVStream *st = c->fmt->streams[c->stream_idx];
    if (avcodec_parameters_to_context(c->dec, st->codecpar) < 0) return -1;
    c->dec->thread_count = 1;
    return avcodec_open2(c->dec, codec, NULL);
}

static int32_t open_resampler(DecodeCtx *c) {
    AVChannelLayout out_layout = AV_CHANNEL_LAYOUT_STEREO;
    AVChannelLayout in_layout = c->dec->ch_layout;
    if (in_layout.nb_channels <= 0) av_channel_layout_default(&in_layout, 2);
    int rc = swr_alloc_set_opts2(
        &c->swr, &out_layout, AV_SAMPLE_FMT_FLT, BFL_RATE,
        &in_layout, c->dec->sample_fmt, c->dec->sample_rate, 0, NULL
    );
    if (rc < 0 || !c->swr) return -1;
    return swr_init(c->swr);
}

static int32_t alloc_decode_buffers(DecodeCtx *c) {
    c->pkt = av_packet_alloc();
    c->frame = av_frame_alloc();
    c->pcm = (float *)malloc(BFL_PCM_SAMPLES * 2 * sizeof(float));
    return (c->pkt && c->frame && c->pcm) ? 0 : -1;
}

static DecodeCtx *new_source(BflEngine *e, uint64_t track, int32_t ahead) {
    DecodeCtx *c = (DecodeCtx *)calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->engine = e;
    c->track = track;
    atomic_init(&c->ahead, ahead);
    atomic_init(&c->dropped, 0);
    return c;
}

static int32_t open_source(DecodeCtx *c, const char *url, const char *seal) {
    if (alloc_decode_buffers(c) < 0) return BFL_FAILURE_DECODE;
    int32_t rc = open_input_fmt(c, url, seal);
    if (rc < 0) return open_failure(c, rc);
    return open_decoder(c) < 0 || open_resampler(c) < 0 ? BFL_FAILURE_DECODE : BFL_FAILURE_NONE;
}

static void apply_gain(float *pcm, int32_t total_samples, int32_t vol, int32_t muted) {
    if (muted || vol <= 0) {
        memset(pcm, 0, (size_t)total_samples * sizeof(float));
        return;
    }
    if (vol >= 100) return;
    float scale = (float)vol / 100.0f;
    for (int32_t i = 0; i < total_samples; i++) pcm[i] *= scale;
}

static int32_t write_pcm(BflEngine *e, DecodeCtx *c, int32_t frames) {
    int32_t vol = atomic_load(&e->volume_pct);
    int32_t muted = atomic_load(&e->muted);
    bfl_meter_feed(c->pcm, frames, BFL_RATE, bfl_sink_latency_ms(e->sink));
    apply_gain(c->pcm, frames * 2, vol, muted);
    atomic_fetch_add(&e->frames_decoded, (uint64_t)frames);
    if (e->null_output) return 0;
    if (bfl_sink_write(e->sink, c->pcm, frames, NULL, 0) == 0) return 0;
    if (has_seek(e)) return 0;
    return is_aborted(e) ? -1 : recover_output(e);
}

static int64_t frame_start_us(DecodeCtx *c, AVFrame *f) {
    if (f->best_effort_timestamp == AV_NOPTS_VALUE) return c->end_ms * 1000;
    AVRational tb = c->fmt->streams[c->stream_idx]->time_base;
    return av_rescale_q(f->best_effort_timestamp, tb, (AVRational){1, 1000000});
}

static int64_t frame_end_ms(DecodeCtx *c, AVFrame *f) {
    int64_t length = f->sample_rate > 0 ? (int64_t)f->nb_samples * 1000000 / f->sample_rate : 0;
    return av_rescale(frame_start_us(c, f) + length, 1, 1000);
}

static int32_t is_before_target(DecodeCtx *c) {
    if (c->skip_to_ms > 0 && c->end_ms <= c->skip_to_ms) return 1;
    c->skip_to_ms = 0;
    return 0;
}

static int64_t duration_ms(DecodeCtx *c) {
    int64_t us = c->fmt->duration;
    return us != AV_NOPTS_VALUE && us > 0 ? us / 1000 : 0;
}

static void show_next(BflEngine *e) {
    e->track = e->cur->track;
    atomic_store(&e->dur_ms, duration_ms(e->cur));
    bump_state(e, atomic_load(&e->state));
}

static int32_t publish_place(BflEngine *e, DecodeCtx *heard) {
    pthread_mutex_lock(&e->mu);
    int32_t shown = !e->has_job && !has_seek(e);
    int32_t crossed = shown && e->tail && heard == e->cur;
    if (shown) atomic_store(&e->pos_ms, heard->heard_ms);
    if (crossed) show_next(e);
    pthread_mutex_unlock(&e->mu);
    return crossed;
}

static void publish_heard(BflEngine *e, DecodeCtx *c, int64_t ms) {
    DecodeCtx *heard = c;
    if (e->tail && ms < 0) {
        heard = e->tail;
        ms += heard->end_ms;
    }
    if (ms > heard->heard_ms) heard->heard_ms = ms;
    if (!publish_place(e, heard)) return;
    free_source(e->tail);
    e->tail = NULL;
}

static int32_t play_frame(BflEngine *e, DecodeCtx *c) {
    if (has_seek(e)) return 0;
    c->end_ms = frame_end_ms(c, c->frame);
    if (is_before_target(c)) return 0;
    uint8_t *out_planes[1] = { (uint8_t *)c->pcm };
    int32_t out_n = swr_convert(
        c->swr, out_planes, BFL_PCM_SAMPLES,
        (const uint8_t **)c->frame->extended_data, c->frame->nb_samples
    );
    if (out_n > 0 && write_pcm(e, c, out_n) < 0) return -1;
    publish_heard(e, c, c->end_ms - bfl_sink_latency_ms(e->sink));
    return 0;
}

static int32_t drain_frames(BflEngine *e, DecodeCtx *c) {
    int rc;
    while ((rc = avcodec_receive_frame(c->dec, c->frame)) == 0) {
        c->has_decoded = 1;
        c->bad_packets = 0;
        int32_t res = play_frame(e, c);
        av_frame_unref(c->frame);
        if (res < 0) return -1;
    }
    if (rc != AVERROR(EAGAIN) && rc != AVERROR_EOF) c->bad_packets += 1;
    return 0;
}

static int32_t wait_while_paused(BflEngine *e, DecodeCtx *c) {
    if (!atomic_load(&e->paused)) return 0;
    set_state(e, BFL_PAUSED);
    hold_sink(e, 1);
    publish_heard(e, c, c->end_ms - bfl_sink_latency_ms(e->sink));
    pthread_mutex_lock(&e->mu);
    while (atomic_load(&e->paused) && !is_aborted(e)) {
        pthread_cond_wait(&e->cv, &e->mu);
    }
    pthread_mutex_unlock(&e->mu);
    if (is_aborted(e)) return 1;
    if (has_seek(e)) flush_sink(e);
    else hold_sink(e, 0);
    set_state(e, BFL_PLAYING);
    return 0;
}

static int64_t take_seek(BflEngine *e) {
    pthread_mutex_lock(&e->mu);
    int64_t target = is_aborted(e) ? -1 : atomic_exchange(&e->seek_ms, -1);
    pthread_mutex_unlock(&e->mu);
    return target;
}

static void clear_pb_error(AVFormatContext *fmt) {
    if (!fmt || !fmt->pb) return;
    fmt->pb->error = 0;
    fmt->pb->eof_reached = 0;
}

static void return_to_tail(BflEngine *e) {
    if (!e->tail) return;
    DecodeCtx *early = e->cur;
    pthread_mutex_lock(&e->mu);
    e->cur = e->tail;
    if (e->next_track == early->track) e->has_next_job = 1;
    pthread_cond_broadcast(&e->cv);
    pthread_mutex_unlock(&e->mu);
    e->tail = NULL;
    free_source(early);
}

static void handle_seek(BflEngine *e) {
    int64_t target = take_seek(e);
    if (target < 0) return;
    return_to_tail(e);
    DecodeCtx *c = e->cur;
    flush_sink(e);
    clear_pb_error(c->fmt);
    AVStream *st = c->fmt->streams[c->stream_idx];
    int64_t ts = av_rescale_q(target, (AVRational){1, 1000}, st->time_base);
    if (av_seek_frame(c->fmt, c->stream_idx, ts, AVSEEK_FLAG_BACKWARD) >= 0) {
        avcodec_flush_buffers(c->dec);
        swr_init(c->swr);
        c->skip_to_ms = target;
        c->end_ms = target;
        c->heard_ms = target;
    }
}

static int32_t has_read_error(DecodeCtx *c) {
    return c->fmt->pb && c->fmt->pb->error < 0 && c->fmt->pb->error != AVERROR_EOF;
}

static int32_t end_reason(DecodeCtx *c, int rc) {
    if (has_read_error(c)) return BFL_CUT_OFF;
    if (rc == AVERROR_INVALIDDATA) return BFL_BROKEN;
    if (rc != AVERROR_EOF) return BFL_CUT_OFF;
    return c->bad_packets > 0 && !c->has_decoded ? BFL_BROKEN : BFL_AT_END;
}

static int32_t decode_packet(BflEngine *e, DecodeCtx *c) {
    if (avcodec_send_packet(c->dec, c->pkt) < 0) c->bad_packets += 1;
    else if (drain_frames(e, c) < 0) return -1;
    return c->bad_packets >= BFL_BAD_PACKETS ? BFL_BROKEN : 0;
}

static int32_t step_packet(BflEngine *e, DecodeCtx *c) {
    int rc = av_read_frame(c->fmt, c->pkt);
    if (rc < 0) return end_reason(c, rc);
    int32_t res = c->pkt->stream_index == c->stream_idx ? decode_packet(e, c) : 0;
    av_packet_unref(c->pkt);
    return res;
}

static int32_t drain_resampler(BflEngine *e, DecodeCtx *c) {
    uint8_t *out_planes[1] = { (uint8_t *)c->pcm };
    int32_t frames = 0;
    while (!has_seek(e) && (frames = swr_convert(c->swr, out_planes, BFL_PCM_SAMPLES, NULL, 0)) > 0) {
        if (write_pcm(e, c, frames) < 0) return -1;
    }
    return 0;
}

static int32_t write_last_frames(BflEngine *e, DecodeCtx *c) {
    avcodec_send_packet(c->dec, NULL);
    return drain_frames(e, c) < 0 ? -1 : drain_resampler(e, c);
}

static int32_t take_next(BflEngine *e) {
    pthread_mutex_lock(&e->mu);
    int32_t ready = e->next_ready && !e->tail && !is_sink_interrupted(e);
    if (ready) {
        atomic_store(&e->next->ahead, 0);
        e->tail = e->cur;
        e->cur = e->next;
        e->next = NULL;
        e->next_ready = 0;
    }
    pthread_mutex_unlock(&e->mu);
    return ready;
}

static int32_t play_out(BflEngine *e, int32_t done) {
    bfl_sink_drain(e->sink);
    if (!is_aborted(e)) publish_heard(e, e->cur, e->cur->end_ms);
    return has_seek(e) ? BFL_GO_ON : done;
}

static void finish_track(BflEngine *e, int32_t done) {
    if (is_aborted(e)) flush_sink(e);
    else if (done == BFL_AT_END) set_state(e, BFL_ENDED);
    else if (done == BFL_CUT_OFF) record_error(e, BFL_FAILURE_NETWORK, "stream interrupted");
    else if (done == BFL_BROKEN) record_error(e, BFL_FAILURE_DECODE, "audio could not be decoded");
}

static int32_t decode_loop(BflEngine *e) {
    int32_t done = 0;
    while (!done && !is_aborted(e)) {
        if (wait_while_paused(e, e->cur)) break;
        handle_seek(e);
        done = step_packet(e, e->cur);
        if (done > 0 && has_seek(e)) done = 0;
    }
    return done;
}

static int32_t goes_on(BflEngine *e, int32_t done) {
    return has_seek(e) || (done == BFL_AT_END && take_next(e));
}

static int32_t play_once(BflEngine *e) {
    int32_t done = decode_loop(e);
    if (done <= 0 || is_aborted(e)) return done;
    if (write_last_frames(e, e->cur) < 0) return -1;
    return goes_on(e, done) ? BFL_GO_ON : play_out(e, done);
}

static int32_t play_track(BflEngine *e) {
    int32_t done = play_once(e);
    while (done == BFL_GO_ON && !is_aborted(e)) done = play_once(e);
    return done;
}

static void mark_idle(BflEngine *e) {
    pthread_mutex_lock(&e->mu);
    e->busy = 0;
    if (!e->has_job && is_aborted(e)) bump_state(e, BFL_STOPPED);
    else pthread_cond_broadcast(&e->cv);
    pthread_mutex_unlock(&e->mu);
}

static void set_current(BflEngine *e, DecodeCtx *c) {
    pthread_mutex_lock(&e->mu);
    e->cur = c;
    pthread_mutex_unlock(&e->mu);
}

static void close_track(BflEngine *e) {
    DecodeCtx *last = e->cur;
    atomic_store(&e->opened, 0);
    set_current(e, NULL);
    free_source(last);
    free_source(e->tail);
    e->tail = NULL;
}

static void run_track(BflEngine *e, const char *url, const char *seal) {
    atomic_store(&e->opened, 0);
    DecodeCtx *c = new_source(e, 0, 0);
    set_current(e, c);
    int32_t failure = c ? open_source(c, url, seal) : BFL_FAILURE_DECODE;
    if (failure != BFL_FAILURE_NONE) {
        record_error(e, failure, "ffmpeg open failed");
    } else if (open_output(e, c) == 0) {
        atomic_store(&e->opened, 1);
        atomic_store(&e->dur_ms, duration_ms(c));
        set_state(e, BFL_PLAYING);
        finish_track(e, play_track(e));
    }
    close_track(e);
    mark_idle(e);
}

static int32_t take_job(BflEngine *e, char *url, char *seal) {
    pthread_mutex_lock(&e->mu);
    while (!e->has_job && !atomic_load(&e->quit_req)) {
        pthread_cond_wait(&e->cv, &e->mu);
    }
    if (atomic_load(&e->quit_req)) {
        pthread_mutex_unlock(&e->mu);
        return 0;
    }
    copy_cstr(url, BFL_URL_CAP, e->url);
    copy_cstr(seal, BFL_SEAL_CAP, e->seal);
    e->has_job = 0;
    e->busy = 1;
    atomic_store(&e->stop_req, 0);
    pthread_mutex_unlock(&e->mu);
    return 1;
}

static void raise_priority(void) {
#ifdef __APPLE__
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
}

static void *worker_main(void *arg) {
    BflEngine *e = (BflEngine *)arg;
    raise_priority();
    char url[BFL_URL_CAP];
    char seal[BFL_SEAL_CAP];
    while (take_job(e, url, seal)) {
        run_track(e, url, seal);
    }
    close_sink(e);
    return NULL;
}

static int32_t has_dropped_next(BflEngine *e) {
    return e->next && atomic_load(&e->next->dropped);
}

static int32_t await_next_job(BflEngine *e) {
    pthread_mutex_lock(&e->mu);
    while (!atomic_load(&e->quit_req) && !e->has_next_job && !has_dropped_next(e)) {
        pthread_cond_wait(&e->cv, &e->mu);
    }
    pthread_mutex_unlock(&e->mu);
    return !atomic_load(&e->quit_req);
}

static DecodeCtx *take_dropped(BflEngine *e) {
    pthread_mutex_lock(&e->mu);
    DecodeCtx *c = has_dropped_next(e) ? e->next : NULL;
    if (c) e->next = NULL;
    pthread_mutex_unlock(&e->mu);
    return c;
}

static DecodeCtx *claim_next(BflEngine *e, char *url, char *seal) {
    pthread_mutex_lock(&e->mu);
    if (e->has_next_job && !e->next) {
        e->next = new_source(e, e->next_track, 1);
        copy_cstr(url, BFL_URL_CAP, e->next_url);
        copy_cstr(seal, BFL_SEAL_CAP, e->next_seal);
        e->has_next_job = 0;
    }
    DecodeCtx *c = e->next;
    pthread_mutex_unlock(&e->mu);
    return c;
}

static void settle_next(BflEngine *e, DecodeCtx *c, int32_t failure) {
    pthread_mutex_lock(&e->mu);
    if (failure != BFL_FAILURE_NONE) atomic_store(&c->dropped, 1);
    e->next_ready = !atomic_load(&c->dropped);
    pthread_cond_broadcast(&e->cv);
    pthread_mutex_unlock(&e->mu);
}

static void *prepare_main(void *arg) {
    BflEngine *e = (BflEngine *)arg;
    char url[BFL_URL_CAP];
    char seal[BFL_SEAL_CAP];
    while (await_next_job(e)) {
        free_source(take_dropped(e));
        DecodeCtx *c = claim_next(e, url, seal);
        if (c) settle_next(e, c, open_source(c, url, seal));
    }
    return NULL;
}

static int32_t start_threads(BflEngine *e) {
    if (pthread_create(&e->thread, NULL, worker_main, e) != 0) return -1;
    if (pthread_create(&e->preparer, NULL, prepare_main, e) == 0) return 0;
    pthread_mutex_lock(&e->mu);
    atomic_store(&e->quit_req, 1);
    pthread_cond_broadcast(&e->cv);
    pthread_mutex_unlock(&e->mu);
    pthread_join(e->thread, NULL);
    return -1;
}

static int32_t fits_ffmpeg(void) {
    return AV_VERSION_MAJOR(avformat_version()) == LIBAVFORMAT_VERSION_MAJOR &&
        AV_VERSION_MAJOR(avcodec_version()) == LIBAVCODEC_VERSION_MAJOR;
}

BflEngine *bfl_create(int32_t null_output) {
    if (!fits_ffmpeg()) return NULL;
    av_log_set_level(AV_LOG_QUIET);
    avformat_network_init();
    BflEngine *e = (BflEngine *)calloc(1, sizeof(BflEngine));
    if (!e) return NULL;
    pthread_mutex_init(&e->mu, NULL);
    pthread_cond_init(&e->cv, NULL);
    pthread_rwlock_init(&e->sink_rw, NULL);
    e->null_output = null_output;
    atomic_init(&e->state, BFL_STOPPED);
    atomic_init(&e->failure, BFL_FAILURE_NONE);
    atomic_init(&e->paused, 0);
    atomic_init(&e->stop_req, 0);
    atomic_init(&e->quit_req, 0);
    atomic_init(&e->unwatched, 0);
    atomic_init(&e->opened, 0);
    atomic_init(&e->volume_pct, 80);
    atomic_init(&e->muted, 0);
    atomic_init(&e->pos_ms, 0);
    atomic_init(&e->dur_ms, 0);
    atomic_init(&e->seek_ms, -1);
    atomic_init(&e->frames_decoded, 0);
    atomic_init(&e->state_seq, 0);
    if (!null_output) bfl_sink_warm();
    if (start_threads(e) < 0) {
        pthread_rwlock_destroy(&e->sink_rw);
        free(e);
        return NULL;
    }
    return e;
}

void bfl_destroy(BflEngine *e) {
    if (!e) return;
    atomic_store(&e->quit_req, 1);
    atomic_store(&e->stop_req, 1);
    pthread_mutex_lock(&e->mu);
    poke_source(e->cur);
    drop_next(e);
    pthread_cond_broadcast(&e->cv);
    pthread_mutex_unlock(&e->mu);
    wake_sink(e);
    pthread_join(e->thread, NULL);
    pthread_join(e->preparer, NULL);
    free_source(e->next);
    pthread_rwlock_destroy(&e->sink_rw);
    pthread_cond_destroy(&e->cv);
    pthread_mutex_destroy(&e->mu);
    free(e);
}

int32_t bfl_load(BflEngine *e, const char *url, const char *seal) {
    if (!e || !url || !url[0]) return -1;
    pthread_mutex_lock(&e->mu);
    atomic_store(&e->stop_req, 1);
    atomic_store(&e->paused, 0);
    atomic_store(&e->seek_ms, -1);
    atomic_store(&e->pos_ms, 0);
    atomic_store(&e->dur_ms, 0);
    copy_cstr(e->url, BFL_URL_CAP, url);
    copy_cstr(e->seal, BFL_SEAL_CAP, seal);
    e->has_job = 1;
    e->track = 0;
    drop_next(e);
    e->generation += 1;
    atomic_store(&e->failure, BFL_FAILURE_NONE);
    bump_state(e, BFL_LOADING);
    poke_source(e->cur);
    pthread_mutex_unlock(&e->mu);
    wake_sink(e);
    return 0;
}

static void sync_pause_state(BflEngine *e, int32_t flag) {
    int32_t cur = atomic_load(&e->state);
    if (flag && cur == BFL_PLAYING) bump_state(e, BFL_PAUSED);
    else if (!flag && cur == BFL_PAUSED) bump_state(e, BFL_PLAYING);
    else pthread_cond_broadcast(&e->cv);
}

void bfl_set_paused(BflEngine *e, int32_t paused) {
    if (!e) return;
    int32_t flag = paused != 0;
    atomic_store(&e->paused, flag);
    if (flag || !has_seek(e)) hold_sink(e, flag);
    pthread_mutex_lock(&e->mu);
    sync_pause_state(e, flag);
    pthread_mutex_unlock(&e->mu);
}

void bfl_stop(BflEngine *e) {
    if (!e) return;
    pthread_mutex_lock(&e->mu);
    atomic_store(&e->stop_req, 1);
    atomic_store(&e->paused, 0);
    e->has_job = 0;
    drop_next(e);
    atomic_store(&e->failure, BFL_FAILURE_NONE);
    if (!e->busy) bump_state(e, BFL_STOPPED);
    else pthread_cond_broadcast(&e->cv);
    poke_source(e->cur);
    pthread_mutex_unlock(&e->mu);
    wake_sink(e);
}

void bfl_prepare(BflEngine *e, uint64_t track, const char *url, const char *seal) {
    if (!e || !url) return;
    pthread_mutex_lock(&e->mu);
    drop_next(e);
    e->next_track = track;
    copy_cstr(e->next_url, BFL_URL_CAP, url);
    copy_cstr(e->next_seal, BFL_SEAL_CAP, seal);
    e->has_next_job = url[0] != '\0';
    pthread_cond_broadcast(&e->cv);
    pthread_mutex_unlock(&e->mu);
}

static void request_seek(BflEngine *e, int64_t target_ms) {
    atomic_store(&e->seek_ms, target_ms);
    atomic_store(&e->pos_ms, target_ms);
    poke_source(e->cur);
    if (!atomic_load(&e->paused)) pthread_cond_broadcast(&e->cv);
}

void bfl_seek_ms(BflEngine *e, uint64_t track, int64_t target_ms) {
    if (!e || target_ms < 0) return;
    pthread_mutex_lock(&e->mu);
    if (track == e->track) request_seek(e, target_ms);
    pthread_mutex_unlock(&e->mu);
    wake_sink(e);
}

void bfl_set_volume(BflEngine *e, int32_t volume_pct, int32_t muted) {
    if (!e) return;
    int32_t clamped = volume_pct < 0 ? 0 : (volume_pct > 100 ? 100 : volume_pct);
    atomic_store(&e->volume_pct, clamped);
    atomic_store(&e->muted, muted ? 1 : 0);
}

void bfl_snapshot(BflEngine *e, int64_t *out) {
    pthread_mutex_lock(&e->mu);
    out[BFL_SNAP_STATE] = atomic_load(&e->state);
    out[BFL_SNAP_FAILURE] = atomic_load(&e->failure);
    out[BFL_SNAP_POS] = atomic_load(&e->pos_ms);
    out[BFL_SNAP_DUR] = atomic_load(&e->dur_ms);
    out[BFL_SNAP_FRAMES] = (int64_t)atomic_load(&e->frames_decoded);
    out[BFL_SNAP_TRACK] = (int64_t)e->track;
    pthread_mutex_unlock(&e->mu);
}

uint64_t bfl_state_seq(BflEngine *e) {
    return e ? atomic_load(&e->state_seq) : 0;
}

static int32_t watch_stopped(BflEngine *e) {
    return atomic_load(&e->quit_req) || atomic_load(&e->unwatched);
}

void bfl_unwatch(BflEngine *e) {
    if (!e) return;
    pthread_mutex_lock(&e->mu);
    atomic_store(&e->unwatched, 1);
    pthread_cond_broadcast(&e->cv);
    pthread_mutex_unlock(&e->mu);
}

uint64_t bfl_wait_change(BflEngine *e, uint64_t seen_seq) {
    if (!e) return 0;
    pthread_mutex_lock(&e->mu);
    while (atomic_load(&e->state_seq) == seen_seq && !watch_stopped(e)) {
        pthread_cond_wait(&e->cv, &e->mu);
    }
    uint64_t next = watch_stopped(e) ? 0 : atomic_load(&e->state_seq);
    pthread_mutex_unlock(&e->mu);
    return next;
}

int32_t bfl_wait_done(BflEngine *e) {
    if (!e) return BFL_STOPPED;
    pthread_mutex_lock(&e->mu);
    while ((e->has_job || e->busy) && !atomic_load(&e->quit_req)) {
        pthread_cond_wait(&e->cv, &e->mu);
    }
    pthread_mutex_unlock(&e->mu);
    return atomic_load(&e->state);
}

int32_t bfl_last_error(BflEngine *e, uint8_t *buf, int32_t cap) {
    if (!e || !buf || cap <= 0) return 0;
    pthread_mutex_lock(&e->mu);
    size_t n = strlen(e->err_msg);
    if (n >= (size_t)cap) n = (size_t)cap - 1;
    memcpy(buf, e->err_msg, n);
    buf[n] = '\0';
    pthread_mutex_unlock(&e->mu);
    return (int32_t)n;
}

uint64_t bfl_rss_kb(void) {
#ifdef __APPLE__
    struct mach_task_basic_info info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &count) == KERN_SUCCESS) {
        return (uint64_t)(info.resident_size / 1024u);
    }
    return 0;
#elif defined(_WIN32)
    PROCESS_MEMORY_COUNTERS info = { .cb = sizeof(info) };
    K32GetProcessMemoryInfo(GetCurrentProcess(), &info, sizeof(info));
    return info.WorkingSetSize / 1024u;
#else
    FILE *f = fopen("/proc/self/statm", "r");
    if (!f) return 0;
    unsigned long size = 0;
    unsigned long resident = 0;
    int ok = fscanf(f, "%lu %lu", &size, &resident);
    fclose(f);
    return ok == 2 ? (uint64_t)resident * 4u : 0;
#endif
}
