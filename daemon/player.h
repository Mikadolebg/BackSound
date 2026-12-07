#ifndef BACKSOUND_PLAYER_H
#define BACKSOUND_PLAYER_H

#include <stdint.h>

#include "protocol.h"

/* The playback engine: one audio thread reads a file's units, has them
   decoded, converts them to 48 kHz and feeds the output port, paced by
   the port itself. It sleeps on a condition variable while nothing plays. */

struct player_settings
{
    uint32_t volume; /* 0 to 100 */
    uint32_t repeat; /* enum bs_repeat */
    uint32_t seek_back_s, seek_forward_s; /* the page's jumps, kept for it */
};

/* Called after a command changed a setting, to save it. */
typedef void (*player_settings_fn)(const struct player_settings* s);

/* Called after every change of the status (state, track, settings,
   error) and once per second of playback, from the audio thread or from
   player_request()'s caller, with no player lock held. */
typedef void (*player_notify_fn)(void* ctx);

struct player;
struct mic;

int player_create(struct player** out, const struct player_settings* s, player_notify_fn notify, void* ctx);

/* Stops playback, closes the port and joins the audio thread. */
void player_destroy(struct player* p);

/* Hands a command (enum bs_command, PLAY to REPEAT, or SEEK_STEPS) to the
   audio thread and returns at once. path is used by BS_CMD_PLAY only. */
void player_request(struct player* p, uint32_t command, int32_t arg, const char* path);

/* Current state; magic, version, seq and pid are left to the caller. */
void player_status(struct player* p, struct bs_status* st);

void player_get_settings(struct player* p, struct player_settings* s);

/* The microphone to mix in (daemon/mic.h): heard over the file, or alone
   while none plays; its state comes with the status. */
void player_set_mic(struct player* p, struct mic* m);

#endif
