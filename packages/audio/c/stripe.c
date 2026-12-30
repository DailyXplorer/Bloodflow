#include "stripe.h"

#include <libavutil/blowfish.h>
#include <libavutil/mem.h>
#include <stdio.h>
#include <string.h>

#define BFL_KEY_BYTES 16
#define BFL_CIPHER_BYTES 8
#define BFL_STRIPE_STEP 3

struct BflStripe {
    AVBlowfish cipher;
};

static int32_t read_key(const char *seal, uint8_t *key) {
    if (strspn(seal, "0123456789abcdef") != BFL_KEY_BYTES * 2) return 0;
    for (int32_t i = 0; i < BFL_KEY_BYTES; i++) {
        unsigned value = 0;
        if (sscanf(seal + i * 2, "%2x", &value) != 1) return 0;
        key[i] = (uint8_t)value;
    }
    return 1;
}

BflStripe *bfl_stripe_new(const char *seal) {
    uint8_t key[BFL_KEY_BYTES];
    if (!read_key(seal, key)) return NULL;
    BflStripe *stripe = (BflStripe *)av_mallocz(sizeof(*stripe));
    if (stripe) av_blowfish_init(&stripe->cipher, key, BFL_KEY_BYTES);
    return stripe;
}

void bfl_stripe_free(BflStripe *stripe) {
    av_free(stripe);
}

void bfl_unstripe(BflStripe *stripe, uint8_t *data, int32_t len, int64_t offset) {
    for (int32_t at = 0; at + BFL_STRIPE_BLOCK <= len; at += BFL_STRIPE_BLOCK) {
        if ((offset + at) / BFL_STRIPE_BLOCK % BFL_STRIPE_STEP != 0) continue;
        uint8_t iv[BFL_CIPHER_BYTES] = { 0, 1, 2, 3, 4, 5, 6, 7 };
        av_blowfish_crypt(&stripe->cipher, data + at, data + at, BFL_STRIPE_BLOCK / BFL_CIPHER_BYTES, iv, 1);
    }
}
