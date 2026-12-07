#ifndef BACKSOUND_MP3_H
#define BACKSOUND_MP3_H

#include <stddef.h>
#include <stdint.h>

#include "file.h"
#include "tags.h"

/* MPEG-1, 2 and 2.5 Layer III streams, and MPEG-1 and 2 Layer II ones
   (MP2): frame headers, the ID3v2, ID3v1 and APEv2 tags around them, and
   the Xing/Info/VBRI header frame. Nothing is decoded here: the decoder
   receives whole frames. */

/* Largest Layer III frame: MPEG-1 at 320 kbit/s and 32 kHz, or MPEG-2 at
   160 kbit/s and 8 kHz, with padding. */
#define MP3_MAX_FRAME 1441

struct mp3_header
{
    uint8_t version;      /* 10 (MPEG-1), 20 (MPEG-2) or 25 (MPEG-2.5) */
    uint8_t layer;        /* 2 or 3 */
    uint8_t channels;     /* 1 or 2 */
    uint8_t padding;
    uint8_t crc;          /* a 16-bit CRC follows the header */
    uint16_t bitrate;     /* kbit/s */
    uint16_t samples;     /* per channel: 1152, or 576 for MPEG-2/2.5 */
    uint32_t sample_rate;
    uint32_t bytes;       /* whole frame, header included */
    uint32_t side_info;   /* bytes of side information after header and CRC */
};

/* 1 when p[0..3] is a valid Layer III or II frame header (free format and
   the reserved values are refused), else 0. */
int mp3_parse_header(const uint8_t* p, struct mp3_header* h);

/* Size of the ID3v2 tag that starts at p (header, footer included), or 0
   when p does not start with one. len is what p holds (10 bytes suffice). */
size_t mp3_id3v2_size(const uint8_t* p, size_t len);

/* Reads title, artist and album from an ID3v2.2, 2.3 or 2.4 tag. tag holds
   the start of the tag (len bytes, possibly less than the whole tag):
   frames past len are ignored. */
void mp3_parse_id3v2(const uint8_t* tag, size_t len, struct audio_tags* t);

/* Fills the fields still empty from a 128-byte ID3v1 tag ("TAG..."). */
void mp3_parse_id3v1(const uint8_t* p, struct audio_tags* t);

struct mp3_info
{
    struct mp3_header first;
    uint64_t audio_start;  /* offset of the first frame */
    uint64_t audio_end;    /* end of the audio, trailing tags excluded */
    uint32_t frames;       /* from the Xing/VBRI header, 0 if unknown */
    uint32_t stream_bytes; /* from the Xing/VBRI header, 0 if unknown */
    uint8_t toc[100];      /* Xing seek table */
    uint8_t has_toc;
    uint8_t header_frame;  /* the first frame is a Xing/Info/VBRI frame */
    uint64_t duration_ms;  /* 0 if unknown */
};

/* Looks for a Xing, Info or VBRI header in the first frame (len bytes at
   frame) and fills frames, stream_bytes, toc and header_frame. */
void mp3_parse_vbr_header(const uint8_t* frame, size_t len, const struct mp3_header* h,
                          struct mp3_info* info);

/* Duration from the frame count, else from the bitrate of the first frame
   (exact for constant bitrate). */
uint64_t mp3_duration_ms(const struct mp3_info* info);

/* File offset to read from to start near ms: the Xing table when there is
   one, else proportional. The reader resynchronises from there. */
uint64_t mp3_seek_offset(const struct mp3_info* info, uint64_t ms);

/* Fills info and tags from an open file (pread only: the file offset is
   unchanged). Returns 0, or -1 when no MPEG audio frame is found. tags may
   be NULL. */
int mp3_probe_fd(int fd, struct mp3_info* info, struct audio_tags* tags);

/* Sequential frame reader over [start, end) of a file. */
struct mp3_reader
{
    struct file_window w;
    int synced; /* the previous frame ended where the next one starts */
    uint8_t buf[64 * 1024];
};

void mp3_reader_init(struct mp3_reader* r, int fd, uint64_t start, uint64_t end);

/* Next frame: 1 with *h and *frame set (valid until the next call), 0 at
   the end of the audio, -1 on a read error. Bytes that are not a frame are
   skipped; after such bytes, a header counts only if the next frame's
   header follows it, which rules out false syncs inside garbage. */
int mp3_reader_next(struct mp3_reader* r, struct mp3_header* h, const uint8_t** frame);

#endif
