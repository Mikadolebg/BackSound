#ifndef BACKSOUND_ADTS_H
#define BACKSOUND_ADTS_H

#include <stddef.h>
#include <stdint.h>

#include "file.h"
#include "tags.h"

/* AAC-LC in ADTS frames, one or two channels: .aac files, and the frames
   made for each sample of an MP4 file (common/mp4.h). The coprocessor
   decodes ADTS (libSceAudiodec type 3, header type 1). */

#define ADTS_HEADER        7
#define ADTS_BLOCK_SAMPLES 1024 /* per channel, in each raw data block */
/* The most the coprocessor takes in one call (its input size for AAC):
   a stereo LC frame holds at most 2 x 768 bytes. The header could say up
   to 8191. */
#define ADTS_MAX_FRAME 0x1867

struct adts_header
{
    uint8_t rate_index;
    uint8_t channels;     /* the channel configuration: 1 or 2 */
    uint8_t crc;          /* a CRC follows the header */
    uint16_t bytes;       /* whole frame, header included */
    uint16_t samples;     /* per channel: ADTS_BLOCK_SAMPLES per raw data block */
    uint32_t sample_rate;
};

/* 1 when p (len bytes, 7 suffice) starts an ADTS header of AAC-LC with one
   or two channels, of a frame of ADTS_MAX_FRAME bytes at most, else 0. */
int adts_parse_header(const uint8_t* p, size_t len, struct adts_header* h);

/* The sample rate of an AAC rate index, 0 for the reserved ones. */
uint32_t adts_rate(unsigned index);

/* Writes the 7-byte header of an LC frame of payload bytes. */
void adts_make_header(uint8_t* out, unsigned rate_index, unsigned channels, size_t payload);

struct adts_info
{
    struct adts_header first;
    uint64_t audio_start;
    uint64_t audio_end;    /* trailing ID3v1 tag excluded */
    uint64_t duration_ms;  /* from the size and the first frames' average */
    uint32_t bitrate_kbps;
};

/* Fills a and tags (which may be NULL; a leading ID3v2 tag gives titles)
   from an open file, by pread only. 0, or -1 when no run of ADTS frames
   of AAC-LC is found. */
int adts_probe_fd(int fd, struct adts_info* a, struct audio_tags* tags);

/* Sequential frame reader over [start, end). After bytes that are not a
   frame, a header counts only when the next frame's header follows it. */
struct adts_reader
{
    const struct adts_info* info;
    struct file_window w;
    /* Refilled when less than a frame and a header is left: about three
       frames' worth is read at a time. */
    uint8_t buf[4 * ADTS_MAX_FRAME];
};

void adts_reader_init(struct adts_reader* r, int fd, const struct adts_info* a, uint64_t start);

/* Next frame: 1 with *frame and *h set (valid until the next call), 0 at
   the end, -1 on a read error (errno set). */
int adts_reader_next(struct adts_reader* r, const uint8_t** frame, struct adts_header* h);

/* File offset to read from to start near ms: proportional. */
uint64_t adts_seek_offset(const struct adts_info* a, uint64_t ms);

#endif
