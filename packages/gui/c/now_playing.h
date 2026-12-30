#ifndef BLOODFLOW_NOW_PLAYING_H
#define BLOODFLOW_NOW_PLAYING_H

#include <stddef.h>
#include <stdint.h>

enum { BFL_NOW_STOPPED, BFL_NOW_WAITING, BFL_NOW_PLAYING, BFL_NOW_PAUSED };
enum { BFL_CAN_PLAY = 1, BFL_CAN_NEXT = 2, BFL_CAN_PREV = 4, BFL_CAN_SEEK = 8 };
enum { BFL_ORDER_NONE, BFL_ORDER_PLAY, BFL_ORDER_PAUSE, BFL_ORDER_TOGGLE, BFL_ORDER_NEXT, BFL_ORDER_PREV, BFL_ORDER_SEEK };

typedef struct {
    uint64_t pos_ms;
    uint64_t dur_ms;
    uint32_t state;
    uint32_t allows;
} BflNowFacts;

typedef struct {
    uint64_t pos_ms;
    uint32_t kind;
    uint32_t spare;
} BflNowOrder;

int32_t bfl_now_open(int32_t wake_fd);
void bfl_now_close(void);
void bfl_now_show(const uint8_t *title, size_t title_len, const uint8_t *artist, size_t artist_len,
                  const uint8_t *album, size_t album_len, const BflNowFacts *facts);
void bfl_now_art(const uint8_t *rgba, size_t len, uint32_t side);
int32_t bfl_now_take(BflNowOrder *out);

#endif
