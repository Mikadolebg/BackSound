#ifndef BACKSOUND_OUTPUT_H
#define BACKSOUND_OUTPUT_H

#include <stdint.h>

/* Audio output port, given 48 kHz stereo float. On the console it is the
   background port of the system's audio server (output_core.c, 16-bit
   there); the host tests link a recording fake. */

#define OUTPUT_RATE  48000
/* Frames per output call: the port's grain. 1024 frames is 21.3 ms per
   wake-up of the audio thread, the grain the system's BGM player
   (BgmPlayerCore) uses. */
#define OUTPUT_GRAIN 1024

struct output;

/* A volume from 0 to 100 as a gain: its square, since perceived loudness
   follows it better than the slider itself. The file's and the
   microphone's. */
static inline float output_gain(uint32_t volume)
{
    float v = (float)volume / 100.0f;
    return v * v;
}

/* Opens the background (BGM) port. 0, or a negative error code. */
int output_open(struct output** out);
void output_close(struct output* o);

/* Queues one grain (OUTPUT_GRAIN interleaved stereo frames). Blocks until
   the port can take it, which paces the audio thread on the hardware
   clock. The buffer must stay untouched until the next call returns. */
int output_write(struct output* o, const float* frames);

/* Starts (1) or stops (0) the port at play, pause and stop, as the
   system's BGM player does: the media bus lets it be heard only while
   started. 0, or a negative error (traced). */
int output_set_playing(int playing);

/* Traces the port's status, as the media bus gives it, when it changed
   since the last call. */
void output_trace_state(struct output* o);

#endif
