#ifndef BACKSOUND_SERVER_H
#define BACKSOUND_SERVER_H

#include "player.h"

/* The service's control socket. One client at a time (the app); a new
   connection replaces the previous one. Each client has a thread blocked
   in recv(); statuses are pushed from whichever thread has news, never
   blocking: an app that does not read is dropped. */

struct server;

/* Turns the remote control page on (1) or off (0), for BS_CMD_WEB. */
typedef void (*server_web_fn)(int on);

int server_open(struct server** out, const char* path);
void server_set_player(struct server* s, struct player* p, player_settings_fn on_settings);
void server_set_web(struct server* s, server_web_fn on_web);

/* The remote control page's port, sent in the statuses (0: off). */
void server_set_web_port(struct server* s, int port);

/* The microphone's commands (BS_CMD_MIC, BS_CMD_MIC_MUTE,
   BS_CMD_MIC_VOLUME), for the service to apply and keep. */
typedef void (*server_mic_fn)(uint32_t command, int32_t arg);
void server_set_mic(struct server* s, server_mic_fn on_mic);

/* BS_CMD_LANG: the page's language, by its console number, for the
   service to apply and keep. */
typedef void (*server_lang_fn)(int32_t sony);
void server_set_lang(struct server* s, server_lang_fn on_lang);

/* Accepts clients until one sends BS_CMD_QUIT, then disconnects the
   client and waits for its thread. */
void server_run(struct server* s);

/* Sends the player's status to the client; player_notify_fn compatible. */
void server_push(void* server);

void server_close(struct server* s);

#endif
