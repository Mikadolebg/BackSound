#ifndef BACKSOUND_WS_H
#define BACKSOUND_WS_H

#include <stddef.h>

#include "io.h"

/* The server side of WebSocket (RFC 6455), for the microphone the page
   sends: binary messages carry its audio. */

/* The largest payload of a frame taken: 64 KB, about 340 ms of the
   microphone's audio. */
#define WS_MAX_PAYLOAD 65536

/* Answers an upgrade whose Sec-WebSocket-Key is key: 101 and the accept
   key. 0, or -1 (key malformed, or the connection failed). */
int ws_accept(struct io* io, const char* key);

/* The payload of a binary frame (or of its continuation): 0, or -1 to
   end the stream. */
typedef int (*ws_data_fn)(void* ctx, const void* data, size_t len);

/* Reads the client's frames until the stream ends: binary payloads to
   on_data, pings answered, a close answered then the end. Ends too after
   idle_ms without data (pings do not count), on a frame larger than
   WS_MAX_PAYLOAD or not masked (a client always masks), and on any error. */
void ws_run(struct io* io, int idle_ms, ws_data_fn on_data, void* ctx);

#endif
