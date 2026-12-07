#ifndef BACKSOUND_INET_H
#define BACKSOUND_INET_H

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

/* IPv4 sockets: the remote control page (daemon/web.c) and the console's
   address shown in the app.

   As for local sockets (net.h), the OpenOrbis headers give struct
   sockaddr_in the Linux layout (no sin_len) and the socket options their
   Linux values (SOL_SOCKET 1, SO_REUSEADDR 2, ...), while the PS4 kernel is
   FreeBSD 9: the console build (BS_PS4) uses FreeBSD's definitions, the
   host tests the host's. */
#ifdef BS_PS4
struct inet_addr4
{
    uint8_t sin_len;
    uint8_t sin_family;
    uint16_t sin_port; /* network order */
    uint32_t sin_addr; /* network order */
    uint8_t sin_zero[8];
};
#define INET_SOL_SOCKET   0xffff
#define INET_SO_REUSEADDR 0x0004
#define INET_SO_SNDTIMEO  0x1005
#define INET_SO_RCVTIMEO  0x1006
#else
struct inet_addr4
{
    uint16_t sin_family;
    uint16_t sin_port;
    uint32_t sin_addr;
    uint8_t sin_zero[8];
};
#define INET_SOL_SOCKET   SOL_SOCKET
#define INET_SO_REUSEADDR SO_REUSEADDR
#define INET_SO_SNDTIMEO  SO_SNDTIMEO
#define INET_SO_RCVTIMEO  SO_RCVTIMEO
#endif

/* Both machines are little-endian. */
static inline uint16_t inet_order16(uint16_t v)
{
    return (uint16_t)((v >> 8) | (v << 8));
}

static inline uint32_t inet_order32(uint32_t v)
{
    return (v >> 24) | ((v >> 8) & 0xff00u) | ((v << 8) & 0xff0000u) | (v << 24);
}

static inline void inet_addr_set(struct inet_addr4* a, uint32_t host_order_ip, int port)
{
    memset(a, 0, sizeof(*a));
#ifdef BS_PS4
    a->sin_len = sizeof(*a);
#endif
    a->sin_family = AF_INET;
    a->sin_port = inet_order16((uint16_t)port);
    a->sin_addr = inet_order32(host_order_ip);
}

/* A TCP socket listening on every address at port: fd, or -1. */
static inline int inet_listen(int port, int backlog)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0)
        return -1;
    int on = 1;
    setsockopt(fd, INET_SOL_SOCKET, INET_SO_REUSEADDR, &on, sizeof(on));
    struct inet_addr4 a;
    inet_addr_set(&a, 0, port);
    if(bind(fd, (struct sockaddr*)&a, sizeof(a)) != 0 || listen(fd, backlog) != 0)
    {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

/* A TCP connection to 127.0.0.1:port: fd, or -1. */
static inline int inet_connect_local(int port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0)
        return -1;
    struct inet_addr4 a;
    inet_addr_set(&a, 0x7f000001u, port);
    if(connect(fd, (struct sockaddr*)&a, sizeof(a)) != 0)
    {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

/* Receives give up after ms milliseconds (EAGAIN). */
static inline void inet_recv_timeout(int fd, int ms)
{
    struct timeval tv = {ms / 1000, (ms % 1000) * 1000};
    setsockopt(fd, INET_SOL_SOCKET, INET_SO_RCVTIMEO, &tv, sizeof(tv));
}

/* Sends give up after ms milliseconds. */
static inline void inet_send_timeout(int fd, int ms)
{
    struct timeval tv = {ms / 1000, (ms % 1000) * 1000};
    setsockopt(fd, INET_SOL_SOCKET, INET_SO_SNDTIMEO, &tv, sizeof(tv));
}

/* "a.b.c.d" of a host-order address; snprintf's result. */
static inline int inet_ip_text(uint32_t ip, char* out, size_t len)
{
    return snprintf(out, len, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 0xff, (ip >> 8) & 0xff, ip & 0xff);
}

/* The address the console is reached at on its network, as "a.b.c.d":
   the local end of a UDP socket connected towards an outside address,
   which sends nothing. 0, or -1 without a route. */
static inline int inet_local_address(char* out, size_t len)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if(fd < 0)
        return -1;
    struct inet_addr4 a;
    inet_addr_set(&a, 0x08080808u, 53);
    int rc = -1;
    socklen_t n = sizeof(a);
    if(connect(fd, (struct sockaddr*)&a, sizeof(a)) == 0 && getsockname(fd, (struct sockaddr*)&a, &n) == 0)
    {
        uint32_t ip = inet_order32(a.sin_addr);
        if(ip && inet_ip_text(ip, out, len) < (int)len)
            rc = 0;
    }
    close(fd);
    return rc;
}

#endif
