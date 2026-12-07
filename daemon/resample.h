#ifndef BACKSOUND_RESAMPLE_H
#define BACKSOUND_RESAMPLE_H

#include <stddef.h>
#include <stdint.h>

/* Stereo float sample-rate conversion, by a polyphase windowed-sinc
   filter. The BGM port only takes 48 kHz, while most files are
   44.1 kHz. Rates above the output rate (88.2 to 192 kHz) are first
   halved once or twice by a half-band filter. */

#define RS_TAPS  56   /* filter taps per output sample (even: see resample.c) */
#define RS_CHUNK 2048 /* input frames taken per internal step */

/* The output rate is at most RS_MAX_RATIO times the input rate (8 kHz to
   48 kHz), so that n input frames give at most RS_MAX_RATIO * n + 2. The
   filter has up phases, at most RS_MAX_UP (11.025 kHz to 48 kHz is
   640 / 147): a rate that is no usual one, such as 44.101 kHz, would need
   tens of thousands, and megabytes of taps. */
#define RS_MAX_RATIO 6
#define RS_MAX_UP    640

struct resampler
{
    uint32_t up, down; /* out_rate / in_rate after the halvings, reduced */
    unsigned phase;    /* position between input frames, in 1/up */
    size_t pos;        /* index in buf of the newest input frame used */
    size_t count;      /* frames in buf */
    float* coef;       /* up phases of RS_TAPS taps, oldest input first,
                          each tap twice (left, right) */
    float* buf;        /* interleaved stereo history and pending input */
    unsigned halvings; /* 0, 1 or 2 halvings of the rate before the filter */
    float* hb_coef;    /* the half-band taps: centre, then odd offsets */
    struct
    {
        float* buf;    /* history and pending input, interleaved */
        size_t count;  /* frames in buf */
        size_t pos;    /* first frame of the next output's window */
        float* out;    /* what the stage gives the next one */
    } hb[2];
};

/* 0, or -1 when the rates are not supported (an input rate above the
   output rate that two halvings do not bring under it, under a
   RS_MAX_RATIO-th of it, or needing more than RS_MAX_UP phases) or memory
   is short. */
int resampler_init(struct resampler* rs, uint32_t in_rate, uint32_t out_rate);
void resampler_free(struct resampler* rs);

/* Forgets the history (after a seek). */
void resampler_reset(struct resampler* rs);

/* Most output frames n input frames can produce. */
size_t resampler_max_out(const struct resampler* rs, size_t n);

/* Converts n interleaved stereo frames; writes every output frame they
   complete to out (room for resampler_max_out(rs, n)) and returns how
   many. The output lags the input by RS_TAPS / 2 frames of the filter's
   input, plus 35 input frames per halving. */
size_t resampler_process(struct resampler* rs, const float* in, size_t n, float* out);

#endif
