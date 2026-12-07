#ifndef BACKSOUND_IO_H
#define BACKSOUND_IO_H

#include <stddef.h>

#include "tls.h"

/* A connection of the remote control page, in plain HTTP or over TLS:
   what web.c and ws.c read and write through. */
struct io
{
    int fd;
    struct tls_conn* tls; /* NULL in plain HTTP */
};

#define IO_ERROR   (-1)
#define IO_TIMEOUT (-2)

/* Up to len bytes within timeout_ms: their count, 0 at the end of the
   stream, IO_TIMEOUT or IO_ERROR. */
int io_read(struct io* c, void* buf, size_t len, int timeout_ms);

/* Exactly len bytes within timeout_ms in all: 0, or IO_TIMEOUT, IO_ERROR
   (the end of the stream included). */
int io_read_all(struct io* c, void* buf, size_t len, int timeout_ms);

/* Writes everything, waiting as the socket's send timeout allows. 0 or -1. */
int io_write(struct io* c, const void* buf, size_t len);

/* Writes everything without waiting: 0, or -1 when the socket is full or
   broken (the connection must then be ended). */
int io_write_now(struct io* c, const void* buf, size_t len);

/* Ends TLS when there is; the socket stays the caller's to close. */
void io_end(struct io* c);

#endif
