#ifndef BACKSOUND_WEB_H
#define BACKSOUND_WEB_H

#include "library.h"
#include "player.h"

/* The remote control page: an HTTP server in the service, for a phone or a
   computer on the console's network, that works while a game runs and the
   app is closed.

   GET  /                the page (web/index.html)
   GET  /api/status      the player's status, JSON, with the language of
                         the page (common/i18n.h)
   GET  /api/strings     the page's texts in that language, JSON
   GET  /api/library     the files, JSON, scanned again when they changed
   GET  /api/events      the status at once, then at each change
                         (Server-Sent Events): the page never polls
   POST /api/play?i=N&v=V, /api/toggle, /api/stop, /api/skip?d=±1,
        /api/seek?ms=±N, /api/volume?v=0..100, /api/repeat?r=0..2
   POST /api/mic_mute?m=0|1, /api/mic_volume?v=0..100
   POST /api/upload_check?name=N&size=S
                         whether that audio file would be taken: 204,
                         or 415 (not an audio file's name), 413 (too
                         large), 507 (no room), 404 (uploads off)
   POST /api/upload?name=N
                         the file as the body (Content-Length), stored in
                         the library folder of /data (daemon/upload.h):
                         201 and its name as stored, or the codes above,
                         408, 503 (two already coming)
   GET  /api/mic         a WebSocket carrying the microphone of the page's
                         computer (daemon/mic.h), over TLS only

   The same port serves HTTPS too (daemon/tls.h, web_set_tls()), whatever
   the microphone's setting: browsers open a microphone only on a secure
   page, and a page opened over https:// keeps working once it is off.

   Commands need the header "X-BackSound: 1", which a page of another site
   cannot send without a preflight this server never grants, and every
   request must name the console by its address (Host), which turns away
   pages reaching it through a borrowed name (DNS rebinding). There is no
   password: the page is meant for the home network, and is off until the
   user turns it on. */

struct web;

/* Fills the library folders to list. */
typedef void (*web_roots_fn)(struct library_roots* r);

/* Listens on the first free port from first_port to last_port. 0, or -1
   (traced). */
int web_start(struct web** out, struct player* p, int first_port, int last_port, player_settings_fn on_settings,
              web_roots_fn roots);
int web_port(const struct web* w);

/* The microphone. */
void web_set_mic(struct web* w, struct mic* m);

/* The folder of the TLS key and certificate: the port then serves HTTPS
   too, told from HTTP by the first byte. Without this call, a browser
   trying https:// is refused at once. */
void web_set_tls(struct web* w, const char* dir);

/* Files from the page: dir writes the folder they go to (0, or -1 when
   there is none), limits bound them (daemon/upload.h). Without this call
   the page cannot add files. */
struct upload_limits;
typedef int (*web_upload_dir_fn)(char* out, size_t len);
void web_set_uploads(struct web* w, web_upload_dir_fn dir, const struct upload_limits* limits);

/* Closes the pages' connections and waits for the requests under way. */
void web_stop(struct web* w);

/* The status changed: it is sent to the pages listening, without ever
   blocking (a page that does not read is dropped and reconnects). */
void web_push(struct web* w);

#endif
