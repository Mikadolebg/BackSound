#ifndef BACKSOUND_WAV_H
#define BACKSOUND_WAV_H

#include <stddef.h>
#include <stdint.h>

#include "tags.h"

/* RIFF WAVE files of PCM: 8-bit unsigned, 16, 24 or 32-bit signed or
   32-bit float samples, one or two channels, plain or extensible format.
   Nothing to decode: the samples are turned into 16-bit ones. */

struct wav_info
{
    uint8_t is_float;
    uint8_t channels;
    uint8_t bits;         /* of a sample: 8, 16, 24 or 32 */
    uint16_t block_align; /* bytes of a frame: channels * bits / 8 */
    uint32_t sample_rate;
    uint64_t data_start;  /* the samples' bytes */
    uint64_t data_end;
};

/* Fills w and tags (which may be NULL; RIFF INFO and an ID3v2 chunk give
   titles) from an open file, by pread only. 0, or -1 when it is not a
   WAVE file of the samples above. */
int wav_probe_fd(int fd, struct wav_info* w, struct audio_tags* tags);

/* Turns frames of w's samples at in into interleaved signed 16-bit ones,
   in the file's channels. */
void wav_to_s16(const struct wav_info* w, const uint8_t* in, size_t frames, int16_t* out);

#endif
