#include "http.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#include "clock.h"
#include "inet.h"
#include "json.h"
#include "net.h"
#include "trace.h"

/* After the alert, the rest of the hello is read and dropped until the
   browser closes: a socket closed with unread data resets the connection,
   which can discard the alert before the browser reads it. */
#define TLS_DRAIN_MS  1000
#define TLS_DRAIN_MAX 16384

static const char* reason(int code)
{
    switch(code)
    {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Content Too Large";
    case 414: return "URI Too Long";
    case 415: return "Unsupported Media Type";
    case 431: return "Request Header Fields Too Large";
    case 503: return "Service Unavailable";
    case 507: return "Insufficient Storage";
    default: return "Internal Server Error";
    }
}

void http_respond(struct io* io, int code, const char* type, const char* body, size_t len)
{
    /* A 204 has no body, and so no length (RFC 9110). */
    char length[48] = "";
    if(code != 204)
        snprintf(length, sizeof(length), "Content-Length: %zu\r\n", len);
    char head[512];
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.1 %d %s\r\n"
                     "%s"
                     "%s%s%s"
                     "Cache-Control: no-store\r\n"
                     "X-Content-Type-Options: nosniff\r\n"
                     "Referrer-Policy: no-referrer\r\n"
                     "Connection: close\r\n\r\n",
                     code, reason(code), length, type ? "Content-Type: " : "", type ? type : "", type ? "\r\n" : "");
    if(n > 0 && n < (int)sizeof(head) && io_write(io, head, (size_t)n) == 0 && len)
        io_write(io, body, len);
}

void http_respond_code(struct io* io, int code)
{
    http_respond(io, code, NULL, NULL, 0);
}

void http_respond_jbuf(struct io* io, int code, const char* type, struct jbuf* b)
{
    http_respond(io, b->failed ? 500 : code, type, b->p, b->failed ? 0 : b->n);
    free(b->p);
}

int http_peek_first(int fd)
{
    unsigned char b;
    inet_recv_timeout(fd, HTTP_HEAD_TIMEOUT_MS);
    for(;;)
    {
        ssize_t n = recv(fd, &b, 1, MSG_PEEK);
        if(n == 1)
            return b;
        if(n < 0 && errno == EINTR)
            continue;
        return n < 0 && errno == EAGAIN ? HTTP_HEAD_LATE : HTTP_PEEK_GONE;
    }
}

int http_read_head(struct io* io, char* buf, size_t cap, size_t* got_all)
{
    long long deadline = clock_now_ms() + HTTP_HEAD_TIMEOUT_MS;
    size_t n = 0;
    *got_all = 0;
    while(n + 1 < cap)
    {
        long long left = deadline - clock_now_ms();
        if(left <= 0)
            return HTTP_HEAD_LATE;
        int got = io_read(io, buf + n, cap - 1 - n, (int)left);
        if(got == IO_TIMEOUT)
            return HTTP_HEAD_LATE;
        if(got <= 0)
            return HTTP_HEAD_GONE;
        /* The blank line may straddle two reads. */
        size_t from = n > 3 ? n - 3 : 0;
        n += (size_t)got;
        buf[n] = 0;
        char* end = strstr(buf + from, "\r\n\r\n");
        if(end)
        {
            end[2] = 0;
            *got_all = n;
            return (int)(end + 2 - buf);
        }
    }
    return HTTP_HEAD_TOO_BIG;
}

int http_header(const char* head, const char* name, char* out, size_t len)
{
    size_t nl = strlen(name);
    for(const char* line = strstr(head, "\r\n"); line && line[2]; line = strstr(line + 2, "\r\n"))
    {
        const char* s = line + 2;
        if(strncasecmp(s, name, nl) != 0 || s[nl] != ':')
            continue;
        s += nl + 1;
        while(*s == ' ' || *s == '\t')
            s++;
        size_t n = strcspn(s, "\r\n");
        if(n >= len)
            return -2;
        memcpy(out, s, n);
        out[n] = 0;
        return 0;
    }
    return -1;
}

int http_request_line(const char* head, char* method, size_t method_len, char* target, size_t target_len)
{
    size_t line = strcspn(head, "\r\n");
    size_t m = strcspn(head, " ");
    if(m == 0 || m >= method_len || m >= line)
        return 400;
    const char* t = head + m + 1;
    size_t tl = strcspn(t, " \r\n");
    if(tl == 0 || t[tl] != ' ' || strncmp(t + tl + 1, "HTTP/", 5) != 0)
        return 400;
    if(tl >= target_len)
        return 414;
    memcpy(method, head, m);
    method[m] = 0;
    memcpy(target, t, tl);
    target[tl] = 0;
    return 0;
}

int http_origin_allowed(const char* head, const char* host, int secure, int required)
{
    char origin[160];
    int rc = http_header(head, "Origin", origin, sizeof(origin));
    if(rc == -1)
        return !required;
    const char* scheme = secure ? "https://" : "http://";
    size_t sl = strlen(scheme);
    return rc == 0 && !strncmp(origin, scheme, sl) && !strcasecmp(origin + sl, host);
}

int http_host_allowed(const char* host)
{
    if(!strncasecmp(host, "localhost", 9) && (host[9] == 0 || host[9] == ':'))
        return 1;
    if(!host[0])
        return 0;
    for(const char* c = host; *c; c++)
        if(!((*c >= '0' && *c <= '9') || *c == '.' || *c == ':'))
            return 0;
    return 1;
}

int http_query_long(const char* query, const char* name, long* out)
{
    size_t nl = strlen(name);
    for(const char* p = query; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL)
    {
        if(strncmp(p, name, nl) != 0 || p[nl] != '=')
            continue;
        char* end;
        errno = 0;
        long v = strtol(p + nl + 1, &end, 10);
        if(errno || end == p + nl + 1 || (*end && *end != '&'))
            return -1;
        *out = v;
        return 0;
    }
    return -1;
}

static int hex(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

int http_query_text(const char* query, const char* name, char* out, size_t len)
{
    size_t nl = strlen(name);
    for(const char* p = query; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL)
    {
        if(strncmp(p, name, nl) != 0 || p[nl] != '=')
            continue;
        size_t n = 0;
        for(const char* s = p + nl + 1; *s && *s != '&'; s++)
        {
            int c = (unsigned char)*s;
            if(c == '%')
            {
                int hi = hex(s[1]), lo = hi < 0 ? -1 : hex(s[2]);
                if(lo < 0)
                    return -1;
                c = hi * 16 + lo;
                s += 2;
            }
            if(c == 0 || n + 1 >= len)
                return -1;
            out[n++] = (char)c;
        }
        out[n] = 0;
        return 0;
    }
    return -1;
}

void http_refuse(struct io* io, int code, const char* ip, const char* why)
{
    trace("web: %d to %s: %s", code, ip, why);
    http_respond_code(io, code);
}

void http_refuse_tls(int fd, const char* ip)
{
    static const unsigned char kAlert[] = {0x15, 0x03, 0x01, 0x00, 0x02, 0x02, 0x28};
    trace("web: %s tried https://, refused", ip);
    if(net_send_all(fd, kAlert, sizeof(kAlert)) != 0)
        return;
    shutdown(fd, SHUT_WR);
    /* TLS_DRAIN_MS in all: a client sending a byte at a time must not hold
       the connection. */
    long long deadline = clock_now_ms() + TLS_DRAIN_MS;
    char drop[512];
    for(size_t n = 0; n < TLS_DRAIN_MAX;)
    {
        long long left = deadline - clock_now_ms();
        if(left <= 0)
            break;
        inet_recv_timeout(fd, (int)left);
        ssize_t got = recv(fd, drop, sizeof(drop), 0);
        if(got <= 0)
            break;
        n += (size_t)got;
    }
}
