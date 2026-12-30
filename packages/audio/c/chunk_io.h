#ifndef BLOODFLOW_CHUNK_IO_H
#define BLOODFLOW_CHUNK_IO_H

#include <libavformat/avformat.h>
#include <stdint.h>

#define BFL_AGENT "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36"

typedef struct BflChunkIo BflChunkIo;

int32_t bfl_needs_chunk_io(const char *seal);
BflChunkIo *bfl_chunk_io_open(const char *url, const char *seal, AVIOInterruptCB stop, AVFormatContext **out_fmt);
void bfl_chunk_io_poke(BflChunkIo *io);
int32_t bfl_chunk_io_failed(BflChunkIo *io);
void bfl_chunk_io_close(BflChunkIo *io);

#endif
