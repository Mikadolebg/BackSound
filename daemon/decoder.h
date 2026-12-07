#ifndef BACKSOUND_DECODER_H
#define BACKSOUND_DECODER_H

#include <stdint.h>

#include "audio.h"

/* Decoder of the units common/audio.h reads. On the console it is the
   system's audio coprocessor (decoder_ps4.c); the host tests link a fake
   with the same interface. */

/* Room for the PCM of one call. The most a call writes is the largest
   FLAC block the coprocessor takes, DECODER_MAX_FRAMES stereo samples of
   16 bits, but for a 24-bit stream it wants room for 32-bit ones (8192 x
   2 x 4 bytes, the size libSceAudiodec passes on at most): with half of
   it, it refuses the block (0x807f0012, seen on the console). */
#define DECODER_MAX_FRAMES 8192
#define DECODER_PCM_BYTES  0x10000

struct decoder;

/* Once per process: loads and initialises the decoding library. 0, or
   the first negative error code (the formats it concerns cannot play). */
int decoder_global_init(void);

/* A decoder for the stream info describes. 0 or a negative error code. */
int decoder_open(struct decoder** out, const struct audio_info* info);
void decoder_close(struct decoder* d);

/* Decodes the unit's bytes from offset on into interleaved signed 16-bit
   PCM (room for DECODER_PCM_BYTES). *consumed receives the input bytes
   used (a unit may take more than one call), *pcm_bytes the bytes
   written. 0, or a negative error code (a damaged unit). */
int decoder_unit(struct decoder* d, const struct audio_unit* u, uint32_t offset, int16_t* pcm, uint32_t* consumed,
                 uint32_t* pcm_bytes);

/* Drops the state carried between units, after a seek. */
void decoder_reset(struct decoder* d);

#endif
