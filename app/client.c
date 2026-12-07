#include "client.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "net.h"

/* A request is small and the socket buffer empty in practice: a send that
   cannot complete within this many tries of SEND_RETRY_US means the
   service is stuck. */
#define SEND_TRIES    20
#define SEND_RETRY_US 5000

void client_init(struct client* c)
{
    c->fd = -1;
    c->rx_len = 0;
}

int client_connected(const struct client* c)
{
    return c->fd >= 0;
}

int client_connect(struct client* c, const char* path)
{
    client_close(c);
    int fd = net_connect(path);
    if(fd < 0)
        return -1;
    /* Non-blocking through the descriptor (the OpenOrbis fcntl values are
       those of FreeBSD), so that recv() never stops the main loop. */
    int fl = fcntl(fd, F_GETFL, 0);
    if(fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) != 0)
    {
        close(fd);
        return -1;
    }
    c->fd = fd;
    c->rx_len = 0;
    return 0;
}

void client_close(struct client* c)
{
    if(c->fd >= 0)
        close(c->fd);
    c->fd = -1;
    c->rx_len = 0;
}

int client_send(struct client* c, uint32_t command, int32_t arg, const char* path)
{
    if(c->fd < 0)
        return -1;
    struct bs_request rq;
    memset(&rq, 0, sizeof(rq));
    rq.magic = BS_MAGIC;
    rq.version = BS_VERSION;
    rq.command = command;
    rq.arg = arg;
    if(path)
        snprintf(rq.path, sizeof(rq.path), "%s", path);
    const char* p = (const char*)&rq;
    size_t left = sizeof(rq);
    int tries = 0;
    while(left > 0)
    {
        ssize_t n = send(c->fd, p, left, NET_MSG_NOSIGNAL);
        if(n > 0)
        {
            p += n;
            left -= (size_t)n;
            continue;
        }
        if(n < 0 && errno == EINTR)
            continue;
        if(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && ++tries < SEND_TRIES)
        {
            usleep(SEND_RETRY_US);
            continue;
        }
        client_close(c);
        return -1;
    }
    return 0;
}

int client_poll(struct client* c, struct bs_status* out)
{
    if(c->fd < 0)
        return -1;
    int got = 0;
    for(;;)
    {
        ssize_t n = recv(c->fd, c->rx.raw + c->rx_len, sizeof(c->rx.raw) - c->rx_len, 0);
        if(n < 0 && errno == EINTR)
            continue;
        if(n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return got;
        if(n <= 0)
        {
            /* A status read before the end still counts; the next call
               reports the loss. */
            client_close(c);
            return got ? 1 : -1;
        }
        c->rx_len += (size_t)n;
        if(c->rx_len < sizeof(c->rx.raw))
            continue;
        c->rx_len = 0;
        if(c->rx.st.magic != BS_MAGIC || c->rx.st.version != BS_VERSION)
        {
            client_close(c);
            return -1;
        }
        *out = c->rx.st;
        got = 1;
    }
}
