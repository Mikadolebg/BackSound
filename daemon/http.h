#ifndef BACKSOUND_HTTP_H
#define BACKSOUND_HTTP_H

#include <stddef.h>

#include "io.h"

/* HTTP/1.1 for the remote control page (daemon/web.c): reading a request's
   head, its line and headers, the checks that keep other sites out, and
   the answers. */

#define HTTP_MAX_REQUEST 8192 /* request line and headers */
#define HTTP_MAX_METHOD  8
#define HTTP_MAX_TARGET  512
/* For the whole request line and headers: a client sending them a byte at
   a time must not hold a connection. */
#define HTTP_HEAD_TIMEOUT_MS 5000

/* The first byte of a TLS record carrying a handshake (a ClientHello). */
#define HTTP_TLS_HANDSHAKE 0x16

#define HTTP_HEAD_GONE    0
#define HTTP_HEAD_TOO_BIG (-1)
#define HTTP_HEAD_LATE    (-2)
#define HTTP_PEEK_GONE    (-3)

/* The first byte the client sends, left in the socket: a TLS client starts
   with HTTP_TLS_HANDSHAKE. The byte, or HTTP_PEEK_GONE, HTTP_HEAD_LATE. */
int http_peek_first(int fd);

/* The request line and headers, cut after the last header's line end: what
   follows the blank line is a body, and a header written in it must not
   count (a page of another site can send a body without a preflight). The
   body's first bytes may have come with the head: *got_all counts every
   byte read into buf, the body starting 2 bytes after the head's end.
   The head's length, or HTTP_HEAD_GONE, HTTP_HEAD_TOO_BIG, HTTP_HEAD_LATE
   when it took longer than HTTP_HEAD_TIMEOUT_MS in all. */
int http_read_head(struct io* io, char* buf, size_t cap, size_t* got_all);

/* The value of header name in head (lines after the request line), copied
   into out; 0, -1 when absent, -2 when longer than out (never cut: a cut
   host name could look like an address). */
int http_header(const char* head, const char* name, char* out, size_t len);

/* "METHOD TARGET HTTP/x" on the first line; 0, 400 when malformed, 414 when
   the target is longer than target_len. */
int http_request_line(const char* head, char* method, size_t method_len, char* target, size_t target_len);

/* A browser names the page's site in Origin (on every POST and WebSocket):
   only the console's own page, over the connection's scheme, may send
   commands. No Origin: not a browser's cross-site request, allowed unless
   required. 1 when allowed. */
int http_origin_allowed(const char* head, const char* host, int secure, int required);

/* The console named by an address (digits, dots, a port) or as localhost:
   never by a host name that could point elsewhere. */
int http_host_allowed(const char* host);

/* The integer value of name in a query string; 0, or -1 when absent or not
   a whole number. */
int http_query_long(const char* query, const char* name, long* out);

/* The text value of name in a query string, %XX decoded (a NUL refused),
   into out; 0, or -1 when absent, badly encoded or longer than out. */
int http_query_text(const char* query, const char* name, char* out, size_t len);

void http_respond(struct io* io, int code, const char* type, const char* body, size_t len);
void http_respond_code(struct io* io, int code);

/* Answers with b's text, or 500 when it could not be built, and frees
   it. */
struct jbuf;
void http_respond_jbuf(struct io* io, int code, const char* type, struct jbuf* b);

/* Refusals are traced with the client's address: they are what tells why a
   phone or a computer does not reach the page. */
void http_refuse(struct io* io, int code, const char* ip, const char* why);

/* A browser trying https:// while TLS is not offered, typed or upgraded on
   its own, gets a fatal TLS alert (handshake_failure) at once: it falls
   back to http:// or says why, instead of waiting for an answer that never
   comes. */
void http_refuse_tls(int fd, const char* ip);

#endif
