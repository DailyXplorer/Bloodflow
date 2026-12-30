#ifndef BLOODFLOW_ENGINE_H
#define BLOODFLOW_ENGINE_H

#include <stdint.h>

typedef struct BflEngine BflEngine;

enum { BFL_SNAP_STATE, BFL_SNAP_FAILURE, BFL_SNAP_POS, BFL_SNAP_DUR, BFL_SNAP_FRAMES, BFL_SNAP_TRACK, BFL_SNAP_LEN };

BflEngine *bfl_create(int32_t null_output);
void bfl_destroy(BflEngine *engine);
int32_t bfl_load(BflEngine *engine, const char *url, const char *seal);
void bfl_set_paused(BflEngine *engine, int32_t paused);
void bfl_stop(BflEngine *engine);
void bfl_prepare(BflEngine *engine, uint64_t track, const char *url, const char *seal);
void bfl_seek_ms(BflEngine *engine, uint64_t track, int64_t target_ms);
void bfl_set_volume(BflEngine *engine, int32_t volume_pct, int32_t muted);
void bfl_snapshot(BflEngine *engine, int64_t *out);
uint64_t bfl_state_seq(BflEngine *engine);
uint64_t bfl_wait_change(BflEngine *engine, uint64_t seen_seq);
void bfl_unwatch(BflEngine *engine);
int32_t bfl_wait_done(BflEngine *engine);
int32_t bfl_last_error(BflEngine *engine, uint8_t *buf, int32_t cap);
uint64_t bfl_rss_kb(void);

#endif
