#ifndef BLOODFLOW_STRIPE_H
#define BLOODFLOW_STRIPE_H

#include <stdint.h>

#define BFL_STRIPE_BLOCK 2048

typedef struct BflStripe BflStripe;

BflStripe *bfl_stripe_new(const char *seal);
void bfl_stripe_free(BflStripe *stripe);
void bfl_unstripe(BflStripe *stripe, uint8_t *data, int32_t len, int64_t offset);

#endif
