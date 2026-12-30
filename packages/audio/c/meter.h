#ifndef BLOODFLOW_METER_H
#define BLOODFLOW_METER_H

#include <stdint.h>

enum { BFL_METER_BARS = 5 };

void bfl_meter_feed(const float *pcm, int32_t frames, int32_t rate, int64_t delay_ms);
void bfl_meter_hold(int32_t on);
void bfl_meter_clear(void);
void bfl_meter_read(float *out);

#endif
