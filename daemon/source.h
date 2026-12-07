#ifndef BACKSOUND_SOURCE_H
#define BACKSOUND_SOURCE_H

#include <stddef.h>
#include <stdint.h>

#include "audio.h"
#include "resample.h"

/* The file the player plays: read unit by unit, decoded on the audio
   coprocessor (daemon/decoder.h) and converted to stereo floats at
   OUTPUT_RATE, into a FIFO the player takes its grains from. */

struct decoder;

struct source_buffers
{
    float* fifo;   /* stereo frames at OUTPUT_RATE */
    int16_t* pcm;  /* a decoder call's output */
    float* conv;   /* a piece of it as stereo floats */
    float* rs_out; /* that piece resampled */
};

struct source
{
    int fd; /* -1 while no file is open */
    struct audio_info info;
    struct audio_reader* reader; /* reader->start_ms: where it was placed */
    struct decoder* dec;
    struct audio_unit unit; /* being decoded when has_unit */
    uint32_t unit_offset;   /* its bytes already taken */
    int idle_calls;         /* calls in a row that took no byte */
    int has_unit;
    struct resampler rs;
    uint32_t rs_rate; /* input rate rs was built for, 0 when none */
    int bad_frames;
    int refused;           /* units refused or left unfinished, traced or not */
    int played;            /* the file has given audio */
    size_t fifo_frames;
    /* The last failure: where (enum bs_error_site) and its code. */
    uint32_t error_site;
    int32_t error;
    struct source_buffers buf; /* kept from file to file */
};

/* Allocates the buffers, no file open: 0, or -1. */
int source_init(struct source* s);

/* Closes the file and frees the buffers. */
void source_free(struct source* s);

/* Opens path, placed at start_ms (at the start when that is outside the
   file). 0, or -1 with the error set and no file open. */
int source_open(struct source* s, const char* path, int64_t start_ms);

void source_close(struct source* s);

/* Moves to ms, a second before the end at most. */
void source_seek(struct source* s, int64_t ms);

/* Decodes until a grain (OUTPUT_GRAIN frames) is at the FIFO's head, the
   file's last one completed with silence. 1, 0 at the end of the file, or
   -1 with the error set. */
int source_fill(struct source* s);

/* Drops the grain at the FIFO's head. */
void source_take_grain(struct source* s);

#endif
