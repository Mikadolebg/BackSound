#ifndef BACKSOUND_CLIENT_H
#define BACKSOUND_CLIENT_H

#include <stddef.h>
#include <stdint.h>

#include "protocol.h"

/* The app's side of the control socket. Reads never block: the main loop
   collects statuses between two pad reads. */

struct client
{
    int fd;
    size_t rx_len;
    union
    {
        struct bs_status st;
        uint8_t raw[sizeof(struct bs_status)];
    } rx;
};

void client_init(struct client* c);
int client_connected(const struct client* c);

/* 0, or -1 when the service does not answer at that path. */
int client_connect(struct client* c, const char* path);
void client_close(struct client* c);

/* 0, or -1 when the connection is lost (then closed). */
int client_send(struct client* c, uint32_t command, int32_t arg, const char* path);

/* Reads what has arrived. 1 when at least one whole status came (the
   newest is copied to *out), 0 when none, -1 when the connection is lost
   or the service speaks another protocol version (then closed). */
int client_poll(struct client* c, struct bs_status* out);

#endif
