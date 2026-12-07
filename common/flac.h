#ifndef BACKSOUND_FLAC_H
#define BACKSOUND_FLAC_H

#include <stddef.h>
#include <stdint.h>

#include "file.h"
#include "tags.h"

/* FLAC streams the console's audio coprocessor decodes: 16 or 24 bits, one
   or two channels, blocks of 16 to 8192 samples, frames of at most
   FLAC_MAX_FRAME bytes, and the rates below (libSceAudiodec checks the
   same, daemon/decoder_ps4.c). The decoder receives whole frames. */

#define FLAC_MAX_FRAME 0x1000f /* the coprocessor's limit */
#define FLAC_MAX_BLOCK 8192

struct flac_info
{
    uint8_t streaminfo[34]; /* the STREAMINFO block, as the decoder wants it */
    uint16_t min_block, max_block;
    uint32_t min_frame, max_frame; /* 0 when unknown */
    uint32_t sample_rate;
    uint8_t channels;
    uint8_t bits;
    uint8_t variable;       /* blocks of varying size (the frames say) */
    uint64_t total_samples; /* 0 when unknown */
    uint64_t audio_start;   /* the first frame */
    uint64_t audio_end;
};

/* Fills f and tags (which may be NULL; Vorbis comments, else a leading
   ID3v2 tag, give titles) from an open file, by pread only. 0, or -1 when
   it is not a FLAC stream the coprocessor decodes. */
int flac_probe_fd(int fd, struct flac_info* f, struct audio_tags* tags);

/* 1 when the len bytes at p start a frame header of f's stream (sync,
   fields within f's limits, CRC-8), with the frame's samples per channel
   in *samples and its number in *number (of the frame for blocks of fixed
   size, of its first sample otherwise); else 0. */
int flac_frame_header(const uint8_t* p, size_t len, const struct flac_info* f, uint32_t* samples, uint64_t* number);

/* Reads title, artist and album from a VORBIS_COMMENT block (also the
   comment header of Ogg Vorbis and Opus, after their own marker). */
void flac_parse_comments(const uint8_t* d, size_t n, struct audio_tags* t);

/* Frame reader over [start, audio_end). A frame ends where the next
   header starts that carries the next number, so that a header-like run
   of bytes inside a frame does not cut it; damaged bytes are skipped. */
struct flac_reader
{
    const struct flac_info* info;
    struct file_window w;
    uint8_t buf[2 * FLAC_MAX_FRAME + 64];
};

void flac_reader_init(struct flac_reader* r, int fd, const struct flac_info* f, uint64_t start);

/* Places the reader on the frame that holds sample, found by bisection on
   the frames' numbers (the bytes of a frame vary with the sound, so a
   place proportional to the size can be minutes off in a long file).
   Returns that frame's first sample. */
uint64_t flac_reader_seek(struct flac_reader* r, int fd, const struct flac_info* f, uint64_t sample);

/* Next frame: 1 with *frame, *size and *samples set (valid until the next
   call), 0 at the end of the audio, -1 on a read error (errno set). */
int flac_reader_next(struct flac_reader* r, const uint8_t** frame, uint32_t* size, uint32_t* samples);

#endif
