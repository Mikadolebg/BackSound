#ifndef BACKSOUND_CORE_H
#define BACKSOUND_CORE_H

/* The service as the system's audio server (NPXS21007, "Music Core
   Server") knows it: the app's companion, /app0/eboot2.bin of its package,
   which that server launches when the app signs up (app/service.c), as it
   does Spotify's. The service tells it what plays, and the quick menu shows
   the app's icon and name with the title, the state and the position. The
   quick menu's buttons come back here and go to the player; its volume is
   BackSound's, stored as the system's background volume so that the menu
   shows it, and saved as the app's is. One companion plays at a time: the
   server stops this one when another app's, or the system's USB player,
   starts. */

#include <stdint.h>

#include "player.h"

/* The system's background volume, which the quick menu shows and sets:
   steps of 1 dB, 0 silent, CORE_VOLUME_STEPS full scale. */
#define CORE_VOLUME_STEPS 25

/* libSceCustomMusicCore functions the companion and its port
   (daemon/output_core.c) both call. */
int sceCustomMusicCoreBgmSetAudioVolume(uint32_t step);
int sceCustomMusicCoreGetBgmAuthorityStatus(uint32_t* banned);

/* Loads libSceCustomMusicCore, whose server the audio server connects to
   once, within 10 s of the launch: the first thing the service does. 0 or
   a negative error. */
int core_load(void);

/* Registers the buttons and starts answering the audio server; save keeps
   the settings a button changed. 0 or a negative error (traced). */
int core_start(struct player* p, player_settings_fn save);

/* The player's status changed: the audio server is told the title, the
   state and the position, from a thread of the companion's own (the
   title's tags are read there, away from the audio thread). */
void core_update(void);

/* Stops answering the audio server, before the service ends. */
void core_stop(void);

#endif
