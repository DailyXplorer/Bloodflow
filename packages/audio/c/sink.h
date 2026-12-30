#ifndef BLOODFLOW_SINK_H
#define BLOODFLOW_SINK_H

#include <stdint.h>

typedef struct BflSink BflSink;

typedef struct {
    int (*callback)(void *opaque);
    void *opaque;
} BflStop;

BflSink *bfl_sink_open(int32_t sample_rate, BflStop stop, char *err_buf, int32_t err_cap);
void bfl_sink_warm(void);
int32_t bfl_sink_write(BflSink *sink, const float *pcm, int32_t frames, char *err_buf, int32_t err_cap);
int64_t bfl_sink_latency_ms(BflSink *sink);
void bfl_sink_hold(BflSink *sink, int32_t on);
void bfl_sink_wake(BflSink *sink);
void bfl_sink_drain(BflSink *sink);
void bfl_sink_flush(BflSink *sink);
void bfl_sink_close(BflSink *sink);

#endif
