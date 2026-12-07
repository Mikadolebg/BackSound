#include "io.h"

#include <errno.h>
#include <sys/socket.h>

#include "clock.h"
#include "inet.h"
#include "net.h"

int io_read(struct io* c, void* buf, size_t len, int timeout_ms)
{
    if(c->tls)
    {
        int n = tls_read(c->tls, buf, len, timeout_ms);
        return n == TLS_TIMEOUT ? IO_TIMEOUT : n;
    }
    inet_recv_timeout(c->fd, timeout_ms > 0 ? timeout_ms : 1);
    for(;;)
    {
        ssize_t n = recv(c->fd, buf, len, 0);
        if(n >= 0)
            return (int)n;
        if(errno == EINTR)
            continue;
        return errno == EAGAIN ? IO_TIMEOUT : IO_ERROR;
    }
}

int io_read_all(struct io* c, void* buf, size_t len, int timeout_ms)
{
    long long deadline = clock_now_ms() + timeout_ms;
    size_t got = 0;
    while(got < len)
    {
        long long left = deadline - clock_now_ms();
        if(left <= 0)
            return IO_TIMEOUT;
        int n = io_read(c, (char*)buf + got, len - got, (int)left);
        if(n <= 0)
            return n == IO_TIMEOUT ? IO_TIMEOUT : IO_ERROR;
        got += (size_t)n;
    }
    return 0;
}

int io_write(struct io* c, const void* buf, size_t len)
{
    return c->tls ? tls_write(c->tls, buf, len) : net_send_all(c->fd, buf, len);
}

int io_write_now(struct io* c, const void* buf, size_t len)
{
    if(c->tls)
        return tls_write_now(c->tls, buf, len);
    ssize_t n = send(c->fd, buf, len, NET_MSG_DONTWAIT | NET_MSG_NOSIGNAL);
    return n == (ssize_t)len ? 0 : -1;
}

void io_end(struct io* c)
{
    tls_end(c->tls);
    c->tls = NULL;
}
