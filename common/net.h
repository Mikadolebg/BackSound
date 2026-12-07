#ifndef BACKSOUND_NET_H
#define BACKSOUND_NET_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* Local stream sockets between the app and the service.

   The PS4 kernel is FreeBSD 9, but the OpenOrbis headers give
   struct sockaddr_un the Linux layout (no sun_len) and the MSG_ flags their
   Linux values (0x40, their MSG_DONTWAIT, is MSG_WAITALL for FreeBSD). The
   console build (BS_PS4) uses the FreeBSD definitions; the host tests use
   the host's. */
#ifdef BS_PS4
struct net_sockaddr_un
{
    uint8_t sun_len;
    uint8_t sun_family;
    char sun_path[104];
};
#define NET_MSG_DONTWAIT 0x80
#define NET_MSG_NOSIGNAL 0x20000
#else
#include <sys/un.h>
#define net_sockaddr_un sockaddr_un
#define NET_MSG_DONTWAIT MSG_DONTWAIT
#define NET_MSG_NOSIGNAL MSG_NOSIGNAL
#endif

static inline int net_address(struct net_sockaddr_un* a, const char* path, socklen_t* len)
{
    size_t n = strlen(path);
    if(n >= sizeof(a->sun_path))
        return -1;
    memset(a, 0, sizeof(*a));
    a->sun_family = AF_UNIX;
    memcpy(a->sun_path, path, n + 1);
    *len = (socklen_t)(offsetof(struct net_sockaddr_un, sun_path) + n + 1);
#ifdef BS_PS4
    a->sun_len = (uint8_t)*len;
#endif
    return 0;
}

/* A listening socket at path, replacing a stale one: fd, or -1. */
static inline int net_listen(const char* path, int backlog)
{
    struct net_sockaddr_un a;
    socklen_t len;
    if(net_address(&a, path, &len) != 0)
        return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if(fd < 0)
        return -1;
    unlink(path);
    if(bind(fd, (struct sockaddr*)&a, len) != 0 || listen(fd, backlog) != 0)
    {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

/* A socket connected to path: fd, or -1. */
static inline int net_connect(const char* path)
{
    struct net_sockaddr_un a;
    socklen_t len;
    if(net_address(&a, path, &len) != 0)
        return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if(fd < 0)
        return -1;
    if(connect(fd, (struct sockaddr*)&a, len) != 0)
    {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

/* Exactly n bytes: 0, or -1 at the end of the stream or on an error. */
static inline int net_recv_all(int fd, void* buf, size_t n)
{
    size_t done = 0;
    while(done < n)
    {
        ssize_t got = recv(fd, (char*)buf + done, n - done, 0);
        if(got < 0 && errno == EINTR)
            continue;
        if(got <= 0)
            return -1;
        done += (size_t)got;
    }
    return 0;
}

static inline int net_send_all(int fd, const void* buf, size_t n)
{
    size_t done = 0;
    while(done < n)
    {
        ssize_t put = send(fd, (const char*)buf + done, n - done, NET_MSG_NOSIGNAL);
        if(put < 0 && errno == EINTR)
            continue;
        if(put <= 0)
            return -1;
        done += (size_t)put;
    }
    return 0;
}

#endif
