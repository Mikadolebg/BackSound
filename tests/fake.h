#ifndef BACKSOUND_FAKE_H
#define BACKSOUND_FAKE_H

#include <stddef.h>
#include <stdint.h>

/* Host stand-ins for the console's decoder and audio output
   (fake_decoder.c, fake_output.c), with knobs for the tests, and for the
   audio server's background port under daemon/output_core.c
   (fake_custom_music_core.c). */

/* Decoder: each frame gives a 1 kHz sine at the frame's sample rate, half
   of full scale, continuous across frames. */
void fake_decoder_set(int fail_open, int fail_frames, int upmix_mono);
long fake_decoder_frames(void);

/* Output: records the frames written. refuse: error code returned when a
   port is opened (0 accepts); delay_us: time each grain takes. */
void fake_output_set(int refuse, unsigned delay_us);
void fake_output_reset(void);
size_t fake_output_frames(void);
int fake_output_open_ports(void);
/* Copies up to max frames of the first ones written (interleaved stereo)
   into out; returns how many. */
size_t fake_output_copy(float* out, size_t max);
/* The last playing state given to the media bus, and how many were given
   since fake_output_reset(). */
int fake_output_playing(void);
int fake_output_playing_calls(void);

/* libSceCustomMusicCore: whether the port is open, whether it was started
   (and not stopped since), the 16-bit frames of the last grain given (the
   buffer it came from in *buffer), and the background bus given to another
   (banned 1) or not. */
int fake_core_port_open(void);
int fake_core_started(void);
/* The port's own volume, in the library's steps (25: full scale). */
uint32_t fake_core_port_volume(void);
const int16_t* fake_core_last_grain(const int16_t** buffer);
void fake_core_set_banned(uint32_t banned);

#endif
