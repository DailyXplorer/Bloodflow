#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <pthread.h>

static void (*while_reader_waits)(void);

static int fake_timedwait(pthread_cond_t *cv, pthread_mutex_t *mu, const struct timespec *at) {
    (void)cv;
    (void)at;
    void (*step)(void) = while_reader_waits;
    if (!step) return ETIMEDOUT;
    while_reader_waits = NULL;
    pthread_mutex_unlock(mu);
    step();
    pthread_mutex_lock(mu);
    while_reader_waits = step;
    return 0;
}

#define pthread_cond_timedwait fake_timedwait
#include "chunk_io.c"
#include "stripe.c"
#undef NDEBUG
#include <assert.h>

static void buffered_audio_keeps_the_retries_going(void) {
    BflChunkIo *io = alloc_chunk_io("file:test", ".1000", (AVIOInterruptCB){0});
    assert(io);
    Fetch f = { .io = io, .pos = 500, .failures = BFL_FETCH_TRIES };
    io->write_pos = 500;
    assert(!is_final(&f, AVERROR(EIO)));
    assert(is_final(&f, AVERROR_HTTP_FORBIDDEN));
    io->read_pos = 500;
    assert(is_final(&f, AVERROR(EIO)));
    bfl_chunk_io_close(io);
}

static void each_stall_refills_more_up_to_a_limit(void) {
    BflChunkIo *io = alloc_chunk_io("file:test", ".1000000", (AVIOInterruptCB){0});
    assert(io);
    assert(bytes_wanted(io) == 1);
    io->read_pos = io->write_pos = BFL_STARTUP_BYTES;
    assert(bytes_wanted(io) == BFL_REFILL_BYTES);
    assert(bytes_wanted(io) == BFL_REFILL_BYTES * 2);
    assert(bytes_wanted(io) == BFL_REFILL_MAX && bytes_wanted(io) == BFL_REFILL_MAX);
    move_to(io, 900000);
    assert(bytes_wanted(io) == 1);
    bfl_chunk_io_close(io);
}

static int always(void *opaque) {
    (void)opaque;
    return 1;
}

static void stop_interrupts_an_empty_read(void) {
    BflChunkIo *io = alloc_chunk_io("file:test", ".1000", (AVIOInterruptCB){ always, NULL });
    assert(io);
    uint8_t buf[16];
    assert(read_cb(io, buf, sizeof(buf)) == AVERROR_EXIT);
    bfl_chunk_io_close(io);
}

static void a_truncated_stream_fails_and_a_whole_one_ends(void) {
    BflChunkIo *io = alloc_chunk_io("file:test", ".1000", (AVIOInterruptCB){0});
    assert(io);
    Fetch f = { .io = io, .pos = 500 };
    assert(!is_final(&f, AVERROR_EOF));
    f.failures = BFL_FETCH_TRIES;
    assert(is_final(&f, AVERROR_EOF));
    handle_failure(&f, AVERROR_EOF);
    assert(io->status == AVERROR(EIO));
    f.pos = io->total;
    f.failures = 0;
    handle_failure(&f, AVERROR_EOF);
    assert(io->status == AVERROR_EOF);
    bfl_chunk_io_close(io);
}

static Fetch broken;
static int broken_tries;

static void one_piece_then_failures(void) {
    static const uint8_t piece[BFL_PIECE_BYTES];
    assert(broken_tries <= BFL_FETCH_TRIES + 1);
    if (broken_tries++ == 0) keep_piece(&broken, piece, BFL_PIECE_BYTES);
    else handle_failure(&broken, AVERROR_EOF);
}

static void a_partial_refill_plays_before_the_failure(void) {
    static uint8_t buf[BFL_PIECE_BYTES];
    BflChunkIo *io = alloc_chunk_io("file:test", ".1000000", (AVIOInterruptCB){0});
    assert(io);
    io->read_pos = io->write_pos = BFL_STARTUP_BYTES;
    broken = (Fetch){ .io = io, .pos = BFL_STARTUP_BYTES };
    while_reader_waits = one_piece_then_failures;
    assert(read_cb(io, buf, sizeof(buf)) == BFL_PIECE_BYTES);
    assert(read_cb(io, buf, sizeof(buf)) == AVERROR(EIO));
    while_reader_waits = NULL;
    bfl_chunk_io_close(io);
}

static void head_cache_survives_seek_and_ahead_ramps(void) {
    BflChunkIo *io = alloc_chunk_io("file:test", ".5000000", (AVIOInterruptCB){0});
    assert(io);
    assert(ahead_limit(io) == BFL_AHEAD_EARLY);
    uint8_t header[BFL_PIECE_BYTES];
    for (int i = 0; i < BFL_PIECE_BYTES; i++) header[i] = (uint8_t)(i & 0xFF);
    Fetch f = { .io = io, .pos = 0 };
    keep_piece(&f, header, BFL_PIECE_BYTES);
    move_to(io, 900000);
    assert(ahead_limit(io) == BFL_AHEAD_STEADY);
    move_to(io, 0);
    assert(io->write_pos == BFL_PIECE_BYTES && memcmp(io->ring, header, BFL_PIECE_BYTES) == 0);
    bfl_chunk_io_close(io);
}

#define SEALED_BYTES (BFL_STRIPE_BLOCK * 7 + 333)
#define SEALED_KEY "00112233445566778899aabbccddeeff"

static void lock_blocks(BflStripe *stripe, uint8_t *data, int32_t len) {
    for (int32_t at = 0; at + BFL_STRIPE_BLOCK <= len; at += BFL_STRIPE_BLOCK * BFL_STRIPE_STEP) {
        uint8_t iv[BFL_CIPHER_BYTES] = { 0, 1, 2, 3, 4, 5, 6, 7 };
        av_blowfish_crypt(&stripe->cipher, data + at, data + at, BFL_STRIPE_BLOCK / BFL_CIPHER_BYTES, iv, 0);
    }
}

static void fill_plain(uint8_t *data, int32_t len) {
    for (int32_t i = 0; i < len; i++) data[i] = (uint8_t)(i & 0xFF);
}

static void the_cipher_agrees_with_openssl(void) {
    static const uint8_t first[] = { 0x36, 0xd4, 0xe2, 0x50, 0x2b, 0x00, 0x36, 0x30 };
    static const uint8_t last[] = { 0xad, 0x3c, 0xc9, 0xc8, 0xac, 0xf9, 0x62, 0x7d };
    uint8_t block[BFL_STRIPE_BLOCK];
    BflStripe *stripe = bfl_stripe_new(SEALED_KEY ".2048");
    assert(stripe && !bfl_stripe_new("") && !bfl_stripe_new(".2048") && !bfl_stripe_new("0011.2048"));
    fill_plain(block, BFL_STRIPE_BLOCK);
    lock_blocks(stripe, block, BFL_STRIPE_BLOCK);
    assert(memcmp(block, first, sizeof(first)) == 0);
    assert(memcmp(block + BFL_STRIPE_BLOCK - sizeof(last), last, sizeof(last)) == 0);
    bfl_stripe_free(stripe);
}

static void feed(Fetch *f, const uint8_t *sealed, int32_t most) {
    uint8_t piece[BFL_PIECE_BYTES];
    while (f->pos < SEALED_BYTES) {
        int32_t n = (int32_t)min64(min64(most, BFL_PIECE_BYTES - f->held), SEALED_BYTES - f->pos);
        memcpy(piece + f->held, sealed + f->pos, (size_t)n);
        take_piece(f, piece, n);
    }
}

static void a_sealed_song_opens_from_any_byte_and_in_any_pieces(void) {
    static uint8_t plain[SEALED_BYTES], sealed[SEALED_BYTES];
    static const int64_t starts[] = { 0, 1, BFL_STRIPE_BLOCK - 1, BFL_STRIPE_BLOCK * 3, BFL_STRIPE_BLOCK * 6 + 77, SEALED_BYTES - 5 };
    static const int32_t sizes[] = { 1, 700, BFL_STRIPE_BLOCK, 5000, BFL_PIECE_BYTES };
    fill_plain(plain, SEALED_BYTES);
    memcpy(sealed, plain, SEALED_BYTES);
    char seal[64];
    snprintf(seal, sizeof(seal), "%s.%d", SEALED_KEY, SEALED_BYTES);
    for (size_t i = 0; i < sizeof(starts) / sizeof(starts[0]) * 5; i++) {
        BflChunkIo *io = alloc_chunk_io("file:test", seal, (AVIOInterruptCB){0});
        assert(io && io->stripe && io->total == SEALED_BYTES);
        if (i == 0) lock_blocks(io->stripe, sealed, SEALED_BYTES);
        int64_t start = starts[i / 5];
        io->read_pos = io->write_pos = start;
        Fetch f = { .io = io };
        aim(&f, start);
        assert(f.pos % BFL_STRIPE_BLOCK == 0);
        feed(&f, sealed, sizes[i % 5]);
        assert(io->write_pos == SEALED_BYTES && f.held == 0);
        assert(memcmp(io->ring + start % io->cap, plain + start, (size_t)(SEALED_BYTES - start)) == 0);
        bfl_chunk_io_close(io);
    }
}

int main(void) {
    the_cipher_agrees_with_openssl();
    a_sealed_song_opens_from_any_byte_and_in_any_pieces();
    a_truncated_stream_fails_and_a_whole_one_ends();
    buffered_audio_keeps_the_retries_going();
    each_stall_refills_more_up_to_a_limit();
    stop_interrupts_an_empty_read();
    a_partial_refill_plays_before_the_failure();
    head_cache_survives_seek_and_ahead_ramps();
    return 0;
}
