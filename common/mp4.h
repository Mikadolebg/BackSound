#ifndef BACKSOUND_MP4_H
#define BACKSOUND_MP4_H

#include <stddef.h>
#include <stdint.h>

#include "adts.h"
#include "tags.h"

/* MP4 files (.m4a) of AAC-LC, one or two channels: the first audio track,
   its samples found through the sample tables (stsz, stsc, stco or co64),
   read one at a time from the file and each given an ADTS header, so that
   one decoder serves .aac and .m4a. Fragmented files are not read. */

#define MP4_MAX_SAMPLE (ADTS_MAX_FRAME - ADTS_HEADER)

struct mp4_info
{
    uint8_t rate_index;
    uint8_t channels;
    uint32_t sample_rate;
    uint32_t samples;       /* AAC frames, ADTS_BLOCK_SAMPLES samples each */
    uint32_t constant_size; /* every sample's size, or 0: the table says */
    uint32_t chunks;
    uint32_t runs;          /* entries of stsc */
    uint8_t co64;           /* 64-bit chunk offsets */
    uint64_t stsz;          /* file offsets of the tables' entries */
    uint64_t stco;
    uint64_t stsc;
    uint64_t duration_ms;
};

/* Fills m and tags (which may be NULL; the iTunes atoms give titles) from
   an open file, by pread only. 0, or -1 when it is not such a file. */
int mp4_probe_fd(int fd, struct mp4_info* m, struct audio_tags* tags);

struct mp4_reader
{
    int fd;
    const struct mp4_info* info;
    uint32_t sample;     /* the next one */
    uint32_t chunk;      /* its chunk, from 0 */
    uint32_t in_chunk;   /* its place in the chunk */
    uint32_t per_chunk;  /* samples per chunk of the current run */
    uint32_t run;        /* the current stsc entry */
    uint32_t next_run;   /* first chunk of the next run, from 0 (UINT32_MAX: none) */
    uint64_t offset;     /* file offset of the next sample */
    uint8_t buf[ADTS_HEADER + MP4_MAX_SAMPLE];
};

/* Reads from the sample that holds ms on. */
void mp4_reader_init(struct mp4_reader* r, int fd, const struct mp4_info* m, uint64_t ms);

/* The next sample as an ADTS frame: 1 with *frame and *size set (valid
   until the next call), 0 at the end, -1 on a read error (errno set).
   Samples too large for a frame, or empty, are skipped; thousands in a
   row end the file. */
int mp4_reader_next(struct mp4_reader* r, const uint8_t** frame, uint32_t* size);

#endif
