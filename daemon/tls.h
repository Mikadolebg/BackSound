#ifndef BACKSOUND_TLS_H
#define BACKSOUND_TLS_H

#include <stddef.h>

/* TLS for the remote control page, through Mbed TLS: browsers open the
   microphone only on a secure page. The only file that knows Mbed TLS.

   The service makes its own ECDSA P-256 key once, and a self-signed
   certificate naming the console's address, made again only when the
   address changes: a browser asks to accept it once, not at every start
   of the service. */

struct tls;
struct tls_conn;

/* Loads or makes the key and the certificate in dir, for ip ("a.b.c.d").
   0, or -1 (traced). */
int tls_open(struct tls** out, const char* dir, const char* ip);
void tls_close(struct tls* t);

/* The certificate, DER: what a client trusts (the tests). */
const unsigned char* tls_certificate(const struct tls* t, size_t* len);

/* The handshake on an accepted socket, within timeout_ms in all: the
   connection, or NULL (traced). The socket stays the caller's. */
struct tls_conn* tls_accept(struct tls* t, int fd, int timeout_ms);

/* Reads up to len bytes within timeout_ms: their count, 0 at the end of
   the stream, TLS_TIMEOUT when the time passed, -1 on an error. */
#define TLS_TIMEOUT (-2)
int tls_read(struct tls_conn* c, void* buf, size_t len, int timeout_ms);

/* Writes everything, waiting as the socket's send timeout allows. 0 or -1. */
int tls_write(struct tls_conn* c, const void* buf, size_t len);

/* Writes without waiting: 0, or -1 when the socket is full or broken. After
   -1 a record may be half sent: the connection can only be ended. */
int tls_write_now(struct tls_conn* c, const void* buf, size_t len);

/* Says goodbye to the peer when possible, and frees the connection. */
void tls_end(struct tls_conn* c);

/* The SHA-1 of data, for the WebSocket handshake. 0 or -1. */
int tls_sha1(const void* data, size_t len, unsigned char out[20]);

/* Base64 of data into out (NUL-terminated). 0, or -1 when out is too
   small. */
int tls_base64(const void* data, size_t len, char* out, size_t out_len);

#endif
