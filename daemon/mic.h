#ifndef BACKSOUND_MIC_H
#define BACKSOUND_MIC_H

#include <stddef.h>
#include <stdint.h>

/* The microphone of a computer, sent by the remote control page: 48 kHz
   stereo 16-bit little-endian PCM, mixed by the player into the BGM port,
   so it is heard during a game. One stream at a time; a new one replaces
   the previous.

   The audio waits in a queue that absorbs the network's jitter: mixing
   starts once MIC_PRIME_FRAMES are there, and beyond MIC_MAX_FRAMES the
   oldest audio is dropped, so the delay never grows (the computer's sound
   card and the console run on clocks of their own). */

#define MIC_RATE         48000
#define MIC_FRAME_BYTES  4    /* stereo 16-bit */
#define MIC_PRIME_FRAMES 2048 /* about 43 ms */
#define MIC_MAX_FRAMES   9600 /* 200 ms */

struct mic;

struct mic_state
{
    int enabled; /* the setting: streams are taken */
    int live;    /* a stream is connected */
    int muted;
    uint32_t volume; /* 0 to 100 */
};

/* A change of the state, called with no mic lock held. */
typedef void (*mic_notify_fn)(void* ctx);

int mic_create(struct mic** out, int enabled, uint32_t volume, mic_notify_fn notify, void* ctx);
void mic_destroy(struct mic* m);

/* Called when audio arrives, to wake the player. */
void mic_set_wake(struct mic* m, void (*wake)(void* ctx), void* ctx);

/* Turning the setting off ends the stream. */
void mic_set_enabled(struct mic* m, int enabled);
void mic_set_muted(struct mic* m, int muted);
void mic_set_volume(struct mic* m, uint32_t volume);
void mic_get(struct mic* m, struct mic_state* s);

/* A stream: its id, or 0 when the setting is off. */
unsigned mic_begin(struct mic* m);

/* Adds PCM bytes, in any count (a frame may straddle two pushes). 0, or -1
   once the stream was replaced or the setting turned off. */
int mic_push(struct mic* m, unsigned id, const void* data, size_t bytes);

/* The stream closed; nothing when another one replaced it. */
void mic_end(struct mic* m, unsigned id);

/* Ends the stream from the service's side (the port failed): its pushes
   fail, so the page sees it end. */
void mic_stop(struct mic* m);

/* For the player: a stream is on, so the port must run. */
int mic_streaming(struct mic* m);

/* Adds the queued audio, at its volume, into frames of stereo floats, and
   keeps the result within full scale. Silence while the queue fills. */
void mic_mix(struct mic* m, float* grain, size_t frames);

#endif
