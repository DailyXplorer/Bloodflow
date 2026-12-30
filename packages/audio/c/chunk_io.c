#define _POSIX_C_SOURCE 200809L

#include "chunk_io.h"
#include "deadline.h"
#include "stripe.h"

#include <errno.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BFL_CHUNK_BYTES 1048576
#define BFL_KEEP_BYTES 4194304
#define BFL_KEEP_UNKNOWN 4194304
#define BFL_HEAD_BYTES 65536
#define BFL_EARLY_READ 262144
#define BFL_AHEAD_EARLY 524288
#define BFL_AHEAD_STEADY 2097152
#define BFL_PIECE_BYTES 16384
#define BFL_IO_BUF 32768
#define BFL_IO_URL_CAP 4096
#define BFL_FETCH_TRIES 5
#define BFL_RETRY_MS 250
#define BFL_BACKOFF_STEPS 4
#define BFL_WAIT_MS 100
#define BFL_SILENCE_US 10000000
#define BFL_STARTUP_BYTES 65536
#define BFL_REFILL_BYTES 65536
#define BFL_REFILL_MAX 262144

struct BflChunkIo {
    char url[BFL_IO_URL_CAP];
    BflStripe *stripe;
    AVIOContext *avio;
    AVIOInterruptCB stop;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    uint8_t *ring;
    uint8_t head[BFL_HEAD_BYTES];
    int64_t head_len;
    int64_t cap;
    int64_t low_pos;
    int64_t read_pos;
    int64_t write_pos;
    int64_t total;
    int64_t jump_pos;
    int64_t refill;
    int64_t wanted;
    int32_t status;
    int32_t running;
    int32_t orphan;
    atomic_int quit;
    atomic_int epoch;
};

typedef struct {
    BflChunkIo *io;
    AVIOContext *seg;
    int64_t pos;
    int64_t seg_end;
    int32_t held;
    int32_t skip;
    int32_t epoch;
    int32_t failures;
} Fetch;

int32_t bfl_needs_chunk_io(const char *seal) {
    return (seal && strchr(seal, '.') != NULL) ? 1 : 0;
}

static int64_t min64(int64_t a, int64_t b) {
    return a < b ? a : b;
}

static int is_stale(void *opaque) {
    Fetch *f = (Fetch *)opaque;
    return atomic_load(&f->io->quit) || atomic_load(&f->io->epoch) != f->epoch;
}

static AVDictionary *chunk_opts(int64_t pos, int64_t end) {
    AVDictionary *opts = NULL;
    av_dict_set_int(&opts, "offset", pos, 0);
#if LIBAVFORMAT_VERSION_MAJOR >= 62
    (void)end;
    av_dict_set(&opts, "multiple_requests", "1", 0);
    av_dict_set(&opts, "seekable", "1", 0);
    av_dict_set_int(&opts, "request_size", BFL_CHUNK_BYTES, 0);
#else
    av_dict_set_int(&opts, "end_offset", end, 0);
    av_dict_set(&opts, "seekable", "0", 0);
#endif
    av_dict_set(&opts, "icy", "0", 0);
    av_dict_set_int(&opts, "rw_timeout", BFL_SILENCE_US, 0);
    av_dict_set(&opts, "user_agent", BFL_AGENT, 0);
    return opts;
}

static int64_t seg_limit(BflChunkIo *r, int64_t pos) {
#if LIBAVFORMAT_VERSION_MAJOR >= 62
    (void)pos;
    return r->total > 0 ? r->total : INT64_MAX;
#else
    int64_t end = pos + BFL_CHUNK_BYTES;
    return r->total > 0 ? min64(end, r->total) : end;
#endif
}

static int open_seg(Fetch *f) {
    BflChunkIo *r = f->io;
    avio_closep(&f->seg);
    int64_t end = seg_limit(r, f->pos);
    AVDictionary *opts = chunk_opts(f->pos, end);
    AVIOInterruptCB stale = { is_stale, f };
    int rc = avio_open2(&f->seg, r->url, AVIO_FLAG_READ, &stale, &opts);
    av_dict_free(&opts);
    f->seg_end = end;
    return rc;
}

static void reposition_seg(Fetch *f) {
#if LIBAVFORMAT_VERSION_MAJOR >= 62
    if (f->seg && avio_seek(f->seg, f->pos, SEEK_SET) == f->pos) return;
#endif
    avio_closep(&f->seg);
}

static int ready_seg(Fetch *f) {
    if (f->io->total > 0 && f->pos >= f->io->total) return AVERROR_EOF;
    if (f->seg && f->pos < f->seg_end) return 0;
    return open_seg(f);
}

static int read_seg(Fetch *f, uint8_t *piece) {
    int rc = ready_seg(f);
    if (rc < 0) return rc;
    int n = avio_read_partial(f->seg, piece, (int)min64(BFL_PIECE_BYTES - f->held, f->seg_end - f->pos));
    return n == 0 ? AVERROR_EOF : n;
}

static void ring_put(BflChunkIo *r, const uint8_t *src, int32_t n) {
    int32_t at = (int32_t)(r->write_pos % r->cap);
    int32_t first = (int32_t)min64(n, r->cap - at);
    memcpy(r->ring + at, src, (size_t)first);
    memcpy(r->ring, src + first, (size_t)(n - first));
    r->write_pos += n;
    if (r->write_pos - r->cap > r->low_pos) r->low_pos = r->write_pos - r->cap;
}

static void ring_take(BflChunkIo *r, uint8_t *dst, int32_t n) {
    int32_t at = (int32_t)(r->read_pos % r->cap);
    int32_t first = (int32_t)min64(n, r->cap - at);
    memcpy(dst, r->ring + at, (size_t)first);
    memcpy(dst + first, r->ring, (size_t)(n - first));
    r->read_pos += n;
}

static void cache_head(BflChunkIo *r, int64_t start, const uint8_t *src, int32_t n) {
    if (start >= BFL_HEAD_BYTES || start > r->head_len) return;
    int64_t take = min64(n, BFL_HEAD_BYTES - start);
    memcpy(r->head + start, src, (size_t)take);
    if (start + take > r->head_len) r->head_len = start + take;
}

static void keep_piece(Fetch *f, const uint8_t *piece, int32_t n) {
    BflChunkIo *r = f->io;
    pthread_mutex_lock(&r->mu);
    if (!is_stale(f)) {
        cache_head(r, r->write_pos, piece, n);
        ring_put(r, piece, n);
        f->failures = 0;
        pthread_cond_broadcast(&r->cv);
    }
    pthread_mutex_unlock(&r->mu);
}

static int32_t ready_bytes(Fetch *f) {
    int32_t ended = f->io->total > 0 && f->pos >= f->io->total;
    return ended ? f->held : f->held - f->held % BFL_STRIPE_BLOCK;
}

static void open_blocks(Fetch *f, uint8_t *piece, int32_t n) {
    int32_t drop = (int32_t)min64(f->skip, n);
    bfl_unstripe(f->io->stripe, piece, n, f->pos - f->held);
    keep_piece(f, piece + drop, n - drop);
    f->skip -= drop;
    f->held -= n;
    memmove(piece, piece + n, (size_t)f->held);
}

static void take_piece(Fetch *f, uint8_t *piece, int32_t n) {
    f->pos += n;
    if (!f->io->stripe) {
        keep_piece(f, piece, n);
        return;
    }
    f->held += n;
    open_blocks(f, piece, ready_bytes(f));
}

static void aim(Fetch *f, int64_t pos) {
    f->held = 0;
    f->skip = f->io->stripe ? (int32_t)(pos % BFL_STRIPE_BLOCK) : 0;
    f->pos = pos - f->skip;
}

static int64_t buffered(BflChunkIo *r) {
    return r->write_pos - r->read_pos;
}

static int32_t early_eof(Fetch *f, int rc) {
    return rc == AVERROR_EOF && f->io->total > 0 && f->pos < f->io->total;
}

static int32_t is_final(Fetch *f, int rc) {
    if (rc == AVERROR_HTTP_FORBIDDEN || rc == AVERROR_HTTP_NOT_FOUND) return 1;
    if (rc == AVERROR_EOF && !early_eof(f, rc)) return 1;
    return f->failures >= BFL_FETCH_TRIES && buffered(f->io) < f->io->wanted;
}

static void back_off(Fetch *f) {
    int64_t step = min64(f->failures, BFL_BACKOFF_STEPS);
    struct timespec at = bfl_deadline((int64_t)BFL_RETRY_MS << step);
    while (!is_stale(f) && pthread_cond_timedwait(&f->io->cv, &f->io->mu, &at) == 0) {}
    f->failures += 1;
}

static void handle_failure(Fetch *f, int rc) {
    BflChunkIo *r = f->io;
    avio_closep(&f->seg);
    pthread_mutex_lock(&r->mu);
    if (is_stale(f)) {
        pthread_mutex_unlock(&r->mu);
        return;
    }
    if (is_final(f, rc)) {
        r->status = early_eof(f, rc) ? AVERROR(EIO) : rc;
        pthread_cond_broadcast(&r->cv);
    } else {
        back_off(f);
    }
    pthread_mutex_unlock(&r->mu);
}

static int64_t ahead_limit(BflChunkIo *r) {
    int64_t cap = r->cap == r->total ? r->cap : r->cap * 3 / 4;
    int64_t lim = r->read_pos < BFL_EARLY_READ ? BFL_AHEAD_EARLY : BFL_AHEAD_STEADY;
    return min64(cap, lim);
}

static int32_t is_idle(BflChunkIo *r) {
    return r->status != 0 || buffered(r) >= ahead_limit(r);
}

static int32_t wait_for_room(Fetch *f) {
    BflChunkIo *r = f->io;
    pthread_mutex_lock(&r->mu);
    while (!is_stale(f) && is_idle(r)) pthread_cond_wait(&r->cv, &r->mu);
    int32_t moved = atomic_load(&r->epoch) != f->epoch;
    if (moved) {
        f->epoch = atomic_load(&r->epoch);
        aim(f, r->write_pos);
        f->failures = 0;
    }
    pthread_mutex_unlock(&r->mu);
    if (moved) reposition_seg(f);
    return !atomic_load(&r->quit);
}

static void free_chunk_io(BflChunkIo *r) {
    pthread_cond_destroy(&r->cv);
    pthread_mutex_destroy(&r->mu);
    bfl_stripe_free(r->stripe);
    free(r->ring);
    free(r);
}

static void finish_fetch(BflChunkIo *r) {
    pthread_mutex_lock(&r->mu);
    r->running = 0;
    int32_t orphan = r->orphan;
    pthread_cond_broadcast(&r->cv);
    pthread_mutex_unlock(&r->mu);
    if (orphan) free_chunk_io(r);
}

static void *fetch_main(void *arg) {
    Fetch f = { .io = (BflChunkIo *)arg };
    uint8_t piece[BFL_PIECE_BYTES];
    while (wait_for_room(&f)) {
        int n = read_seg(&f, piece + f.held);
        if (n > 0) take_piece(&f, piece, n);
        else handle_failure(&f, n);
    }
    avio_closep(&f.seg);
    finish_fetch(f.io);
    return NULL;
}

static int32_t is_stopped(BflChunkIo *r) {
    return r->stop.callback && r->stop.callback(r->stop.opaque);
}

static int32_t is_filled(BflChunkIo *r, int64_t want) {
    if (r->status != 0 || buffered(r) >= want) return 1;
    return buffered(r) > 0 && r->total > 0 && r->write_pos >= r->total;
}

static int64_t bytes_wanted(BflChunkIo *r) {
    if (buffered(r) > 0 || r->read_pos - r->jump_pos < BFL_STARTUP_BYTES) return 1;
    int64_t want = r->refill;
    r->refill = min64(want * 2, BFL_REFILL_MAX);
    return want;
}

static void wait_for_data(BflChunkIo *r) {
    r->wanted = bytes_wanted(r);
    while (!is_filled(r, r->wanted) && !is_stopped(r)) {
        struct timespec at = bfl_deadline(BFL_WAIT_MS);
        pthread_cond_timedwait(&r->cv, &r->mu, &at);
    }
    r->wanted = 1;
}

static int read_cb(void *opaque, uint8_t *buf, int size) {
    BflChunkIo *r = (BflChunkIo *)opaque;
    pthread_mutex_lock(&r->mu);
    wait_for_data(r);
    int32_t n = (int32_t)min64(size, r->write_pos - r->read_pos);
    int32_t status = r->status;
    if (n > 0) {
        ring_take(r, buf, n);
        pthread_cond_broadcast(&r->cv);
    }
    pthread_mutex_unlock(&r->mu);
    if (n > 0) return n;
    return status != 0 ? status : AVERROR_EXIT;
}

static int64_t resolve_seek_target(BflChunkIo *r, int64_t off, int whence) {
    if (whence == SEEK_SET) return off;
    if (whence == SEEK_CUR) return r->read_pos + off;
    if (whence == SEEK_END && r->total > 0) return r->total + off;
    return -1;
}

static void seed_from_head(BflChunkIo *r, int64_t next) {
    if (next >= r->head_len) return;
    ring_put(r, r->head + next, (int32_t)(r->head_len - next));
}

static void move_to(BflChunkIo *r, int64_t next) {
    pthread_mutex_lock(&r->mu);
    if (next < r->low_pos || next > r->write_pos) {
        r->low_pos = next;
        r->write_pos = next;
        r->jump_pos = next;
        r->status = 0;
        seed_from_head(r, next);
        atomic_fetch_add(&r->epoch, 1);
    }
    r->read_pos = next;
    pthread_cond_broadcast(&r->cv);
    pthread_mutex_unlock(&r->mu);
}

static int64_t seek_cb(void *opaque, int64_t off, int whence) {
    BflChunkIo *r = (BflChunkIo *)opaque;
    if (whence == AVSEEK_SIZE) return r->total > 0 ? r->total : -1;
    int64_t next = resolve_seek_target(r, off, whence);
    if (next < 0) return -1;
    move_to(r, next);
    return next;
}

static int64_t sealed_size(const char *seal) {
    const char *p = strchr(seal, '.');
    return p ? strtoll(p + 1, NULL, 10) : 0;
}

static BflChunkIo *alloc_chunk_io(const char *url, const char *seal, AVIOInterruptCB stop) {
    BflChunkIo *r = (BflChunkIo *)calloc(1, sizeof(BflChunkIo));
    if (!r) return NULL;
    pthread_mutex_init(&r->mu, NULL);
    pthread_cond_init(&r->cv, NULL);
    snprintf(r->url, BFL_IO_URL_CAP, "%s", url);
    r->stripe = bfl_stripe_new(seal);
    r->total = sealed_size(seal);
    r->stop = stop;
    r->refill = BFL_REFILL_BYTES;
    r->wanted = 1;
    r->cap = r->total > 0 ? min64(r->total, BFL_KEEP_BYTES) : BFL_KEEP_UNKNOWN;
    r->ring = (uint8_t *)malloc((size_t)r->cap);
    return r;
}

static int32_t start_fetch(BflChunkIo *r) {
    pthread_t thread;
    if (!r->ring) return -1;
    r->running = 1;
    if (pthread_create(&thread, NULL, fetch_main, r) == 0) return pthread_detach(thread);
    r->running = 0;
    return -1;
}

static AVIOContext *alloc_avio(BflChunkIo *r) {
    uint8_t *buf = (uint8_t *)av_malloc(BFL_IO_BUF);
    if (!buf) return NULL;
    AVIOContext *avio = avio_alloc_context(buf, BFL_IO_BUF, 0, r, read_cb, NULL, seek_cb);
    if (!avio) av_free(buf);
    return avio;
}

BflChunkIo *bfl_chunk_io_open(const char *url, const char *seal, AVIOInterruptCB stop, AVFormatContext **out_fmt) {
    BflChunkIo *r = alloc_chunk_io(url, seal, stop);
    if (!r) return NULL;
    r->avio = alloc_avio(r);
    AVFormatContext *fmt = avformat_alloc_context();
    if (!r->avio || !fmt || start_fetch(r) < 0) {
        avformat_free_context(fmt);
        bfl_chunk_io_close(r);
        return NULL;
    }
    fmt->pb = r->avio;
    fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
    *out_fmt = fmt;
    return r;
}

void bfl_chunk_io_poke(BflChunkIo *r) {
    if (!r) return;
    pthread_mutex_lock(&r->mu);
    pthread_cond_broadcast(&r->cv);
    pthread_mutex_unlock(&r->mu);
}

int32_t bfl_chunk_io_failed(BflChunkIo *r) {
    pthread_mutex_lock(&r->mu);
    int32_t failed = r->status != 0 && r->status != AVERROR_EOF;
    pthread_mutex_unlock(&r->mu);
    return failed;
}

static int32_t stop_fetch(BflChunkIo *r) {
    pthread_mutex_lock(&r->mu);
    atomic_store(&r->quit, 1);
    pthread_cond_broadcast(&r->cv);
    r->orphan = r->running;
    int32_t stopped = !r->running;
    pthread_mutex_unlock(&r->mu);
    return stopped;
}

void bfl_chunk_io_close(BflChunkIo *r) {
    if (!r) return;
    if (r->avio) {
        av_freep(&r->avio->buffer);
        avio_context_free(&r->avio);
    }
    if (stop_fetch(r)) free_chunk_io(r);
}
