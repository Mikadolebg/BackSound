#ifndef BACKSOUND_TLS_CLIENT_H
#define BACKSOUND_TLS_CLIENT_H

#include <stddef.h>

/* A TLS client for the host tests, over Mbed TLS: it trusts only the
   given certificate and checks that it names host, as a browser does once
   the certificate is installed. */

struct tls_client;

/* Connects to 127.0.0.1:port; tls12_only caps the version at TLS 1.2.
   NULL on failure, with *err the Mbed TLS code. */
struct tls_client* tls_client_open(int port, const unsigned char* cert, size_t cert_len, const char* host,
                                   int tls12_only, int* err);

/* The negotiated version ("TLSv1.3"). */
const char* tls_client_version(struct tls_client* c);

int tls_client_write(struct tls_client* c, const void* buf, size_t len);

/* Up to len bytes within 5 s: their count, 0 at the end, -1 on error. */
int tls_client_read(struct tls_client* c, void* buf, size_t len);

/* Reads until the server closes; the count read (out NUL-terminated). */
size_t tls_client_read_all(struct tls_client* c, char* out, size_t cap);

void tls_client_close(struct tls_client* c);

#endif
