#include "upload.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "audio.h"
#include "clock.h"
#include "file.h"
#include "http.h"
#include "json.h"
#include "trace.h"
#include "utf8.h"

#define IDLE_MS     30000       /* the page sends nothing for this long: given up */
#define CHUNK       (64 * 1024) /* read and written at a time, from the heap (a connection has a 64 KB stack) */
#define COPIES_MAX  99          /* "name (99).ext" at most */
#define TEMP_PREFIX ".backsound-upload-"
#define TEMP_SUFFIX ".part"
/* After refusing a file whose body is on its way: what is read and
   dropped so that the page reads the answer (closing on unread data
   resets the connection), within this time. */
#define DRAIN_MS  2000
#define DRAIN_MAX (1 << 20)

const struct upload_limits upload_console_limits = {
    .max_bytes = 2LL << 30,
    .reserve_bytes = 1LL << 30,
    .rate_window_ms = 30000,
    .rate_min_bytes = 256 * 1024,
};

/* The bytes the uploads under way have still to write: space promised to
   them is not free for another. */
static pthread_mutex_t g_promise_lock = PTHREAD_MUTEX_INITIALIZER;
static long long g_promised;

#ifdef BS_PS4
/* FreeBSD 9's struct statfs, as far as the free blocks: libkernel exports
   no statfs (the OpenOrbis headers describe Linux's), so the system call
   itself fills a buffer larger than the structure, whose version says the
   layout is the one expected. */
#define STATFS_VERSION 0x20030518u
struct fbsd_statfs
{
    uint32_t version;
    uint32_t type;
    uint64_t flags;
    uint64_t bsize;
    uint64_t iosize;
    uint64_t blocks;
    uint64_t bfree;
    int64_t bavail;
};
/* 0, or the errno value. */
asm("bs_statfs:\nmov $396, %eax\nsyscall\nret");
int bs_statfs(const char* path, void* buf);

static long long free_bytes(const char* dir)
{
    union
    {
        struct fbsd_statfs st;
        char room[4096]; /* the whole structure is 472 bytes */
    } u;
    memset(&u, 0, sizeof(u));
    int rc = bs_statfs(dir, &u);
    if(rc != 0 || u.st.version != STATFS_VERSION)
    {
        trace("upload: statfs %d, version 0x%x", rc, u.st.version);
        return -1;
    }
    return u.st.bavail * (long long)u.st.bsize;
}
#else
#include <sys/statvfs.h>

static long long free_bytes(const char* dir)
{
    struct statvfs st;
    if(statvfs(dir, &st) != 0)
        return -1;
    return (long long)st.f_bavail * (long long)st.f_frsize;
}
#endif

/* Whether length bytes fit beside the promised ones, keeping the reserve
   free; promised to the caller too when keep. */
static int fits(const char* dir, long long length, const struct upload_limits* lim, int keep)
{
    pthread_mutex_lock(&g_promise_lock);
    long long free_now = free_bytes(dir);
    long long promised = g_promised;
    int ok = free_now >= 0 && free_now - promised - length >= lim->reserve_bytes;
    if(ok && keep)
        g_promised += length;
    pthread_mutex_unlock(&g_promise_lock);
    if(!ok)
        trace("upload: %lld bytes refused, %lld free, %lld promised", length, free_now, promised);
    return ok;
}

/* n bytes of a promise written, or given up. */
static void spend(long long* promise, long long n)
{
    pthread_mutex_lock(&g_promise_lock);
    g_promised -= n;
    pthread_mutex_unlock(&g_promise_lock);
    *promise -= n;
}

int upload_space_ok(const char* dir, long long length, const struct upload_limits* lim)
{
    return fits(dir, length, lim, 0);
}

int upload_sweep(const char* dir)
{
    DIR* d = opendir(dir);
    if(!d)
        return 0;
    int n = 0;
    const size_t prefix = strlen(TEMP_PREFIX), suffix = strlen(TEMP_SUFFIX);
    struct dirent* de;
    while((de = readdir(d)))
    {
        size_t len = strlen(de->d_name);
        if(len < prefix + suffix || strncmp(de->d_name, TEMP_PREFIX, prefix) != 0 ||
           strcmp(de->d_name + len - suffix, TEMP_SUFFIX) != 0)
            continue;
        char path[512];
        int w = snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        if(w > 0 && (size_t)w < sizeof(path) && unlink(path) == 0)
            n++;
    }
    closedir(d);
    return n;
}

int upload_name_ok(const char* name)
{
    size_t len = strlen(name);
    if(len > UPLOAD_NAME_MAX || !audio_is_name(name))
        return 0;
    const unsigned char* s = (const unsigned char*)name;
    for(size_t i = 0; i < len;)
    {
        uint32_t cp;
        size_t n = utf8_decode(s + i, len - i, &cp);
        /* A replacement character stands for bad UTF-8 unless written. */
        if(cp == UTF8_REPLACEMENT && !(n == 3 && !memcmp(s + i, "\xef\xbf\xbd", 3)))
            return 0;
        if(cp < 0x20 || cp == 0x7f || cp == '/' || cp == '\\')
            return 0;
        i += n;
    }
    return 1;
}

/* How fast a file comes: silence for IDLE_MS ends it, and so does less
   than lim->rate_min_bytes in a window of lim->rate_window_ms. */
struct pace
{
    long long idle_end;   /* when silence ends the upload */
    long long window_end; /* when the current window closes */
    long long window_bytes;
};

static void pace_start(struct pace* p, const struct upload_limits* lim)
{
    long long now = clock_now_ms();
    p->idle_end = now + IDLE_MS;
    p->window_end = now + lim->rate_window_ms;
    p->window_bytes = 0;
}

static void pace_got(struct pace* p, int n)
{
    p->idle_end = clock_now_ms() + IDLE_MS;
    p->window_bytes += n;
}

/* How long the next read may wait, in ms; 0 when the file comes too
   slowly or no longer comes. */
static int pace_wait(struct pace* p, const struct upload_limits* lim)
{
    long long now = clock_now_ms();
    if(lim->rate_window_ms && now >= p->window_end)
    {
        if(p->window_bytes < lim->rate_min_bytes)
        {
            trace("upload: %lld bytes in %d ms, too slow", p->window_bytes, lim->rate_window_ms);
            return 0;
        }
        p->window_end = now + lim->rate_window_ms;
        p->window_bytes = 0;
    }
    long long until = lim->rate_window_ms && p->window_end < p->idle_end ? p->window_end : p->idle_end;
    return until > now ? (int)(until - now) : 0;
}

/* The file's bytes, from first then from io, into fd, each one taken off
   the promise: 0, or the HTTP code of the failure, -1 when the connection
   broke. */
static int receive(struct io* io, int fd, long long length, const char* first, size_t have,
                   const struct upload_limits* lim, long long* promise)
{
    size_t take = (long long)have < length ? have : (size_t)length;
    if(take && file_write_all(fd, first, take) != 0)
        return errno == ENOSPC ? 507 : 500;
    spend(promise, (long long)take);
    long long left = length - (long long)take;
    char* buf = left ? malloc(CHUNK) : NULL;
    if(left && !buf)
        return 500;
    struct pace pace;
    pace_start(&pace, lim);
    int rc = 0;
    while(!rc && left > 0)
    {
        int wait = pace_wait(&pace, lim);
        if(wait <= 0)
        {
            rc = 408;
            break;
        }
        int got = io_read(io, buf, left < CHUNK ? (size_t)left : CHUNK, wait);
        if(got == IO_TIMEOUT)
            continue;
        if(got <= 0)
            rc = -1;
        else if(file_write_all(fd, buf, (size_t)got) != 0)
            rc = errno == ENOSPC ? 507 : 500;
        else
        {
            left -= got;
            spend(promise, got);
            pace_got(&pace, got);
        }
    }
    free(buf);
    return rc;
}

static int holds_audio(const char* path)
{
    int fd = open(path, O_RDONLY);
    if(fd < 0)
        return 0;
    struct audio_info info;
    int ok = audio_probe_fd(fd, &info, NULL) == 0;
    close(fd);
    return ok;
}

/* A free name in dir for name, made as an empty file (O_EXCL) so that no
   other upload takes it before the rename: its path in path, the name in
   saved. 0 or -1. */
static int reserve_name(const char* dir, const char* name, char* path, size_t len, char* saved, size_t saved_len)
{
    size_t base = audio_name_base(name); /* before the extension */
    for(int copy = 1; copy <= COPIES_MAX; copy++)
    {
        char candidate[UPLOAD_NAME_MAX + 16];
        if(copy == 1)
            snprintf(candidate, sizeof(candidate), "%s", name);
        else
            snprintf(candidate, sizeof(candidate), "%.*s (%d)%s", (int)base, name, copy, name + base);
        int n = snprintf(path, len, "%s/%s", dir, candidate);
        if(n < 0 || (size_t)n >= len)
            return -1;
        int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
        if(fd >= 0)
        {
            close(fd);
            snprintf(saved, saved_len, "%s", candidate);
            return 0;
        }
        if(errno != EEXIST)
            return -1;
    }
    return -1;
}

/* What upload_receive does once the space is promised: 0, the HTTP code
   of the failure, or -1 when the connection broke. */
static int store(struct io* io, const char* dir, const char* name, long long length, const char* first,
                 size_t have, const struct upload_limits* lim, long long* promise, char* saved, size_t saved_len)
{
    static unsigned g_count;
    char tmp[512], final[512];
    int n = snprintf(tmp, sizeof(tmp), "%s/" TEMP_PREFIX "%d-%u" TEMP_SUFFIX, dir, (int)getpid(),
                     __atomic_add_fetch(&g_count, 1, __ATOMIC_RELAXED));
    if(n < 0 || (size_t)n >= sizeof(tmp))
        return 500;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if(fd < 0)
    {
        int err = errno;
        trace("upload: %s not created (errno %d)", tmp, err);
        return err == ENOSPC ? 507 : 500;
    }
    int rc = receive(io, fd, length, first, have, lim, promise);
    if(!rc && fsync(fd) != 0)
        rc = 500;
    close(fd);
    if(!rc && !holds_audio(tmp))
        rc = 415;
    if(!rc && reserve_name(dir, name, final, sizeof(final), saved, saved_len) != 0)
        rc = 500;
    else if(!rc && rename(tmp, final) != 0)
    {
        unlink(final);
        rc = 500;
    }
    if(rc)
        unlink(tmp);
    return rc;
}

int upload_receive(struct io* io, const char* dir, const char* name, long long length, const char* first,
                   size_t have, const struct upload_limits* lim, char* saved, size_t saved_len)
{
    if(!upload_name_ok(name) || length <= 0)
        return 400;
    if(length > lim->max_bytes)
        return 413;
    if(!fits(dir, length, lim, 1))
        return 507;
    long long promise = length;
    int rc = store(io, dir, name, length, first, have, lim, &promise, saved, saved_len);
    spend(&promise, promise); /* what was not written */
    return rc == 0 ? 201 : rc < 0 ? 0 : rc;
}

/* The length of a request's body: Content-Length, digits only, without
   Transfer-Encoding. 0 with *length, or the HTTP code to answer. */
static int body_length(const char* head, long long* length)
{
    char text[24];
    if(http_header(head, "Transfer-Encoding", text, sizeof(text)) != -1)
        return 411;
    if(http_header(head, "Content-Length", text, sizeof(text)) != 0)
        return 411;
    if(!text[0] || strspn(text, "0123456789") != strlen(text) || strlen(text) > 18)
        return 400;
    *length = strtoll(text, NULL, 10);
    return 0;
}

/* Reads and drops what the page still sends, within DRAIN_MS and
   DRAIN_MAX bytes. */
static void drain(struct io* io, long long left)
{
    char drop[4096];
    long long deadline = clock_now_ms() + DRAIN_MS;
    for(long long n = 0; left > 0 && n < DRAIN_MAX;)
    {
        long long wait = deadline - clock_now_ms();
        if(wait <= 0)
            break;
        int got = io_read(io, drop, left < (long long)sizeof(drop) ? (size_t)left : sizeof(drop), (int)wait);
        if(got <= 0)
            break;
        n += got;
        left -= got;
    }
}

/* What the page needs to know before sending a file: 0 when name and
   size may come, else the HTTP code of the refusal. */
static int upload_allowed(const char* name, long long size, const struct upload_limits* lim)
{
    if(!upload_name_ok(name))
        return 415;
    if(size <= 0)
        return 400;
    return size > lim->max_bytes ? 413 : 0;
}

void upload_request(struct io* io, const char* ip, const char* head, const char* query, int check, int busy,
                    int (*dir_fn)(char* out, size_t len), const struct upload_limits* lim, const char* body,
                    size_t have)
{
    char name[UPLOAD_NAME_MAX + 1], dir[256], saved[UPLOAD_NAME_MAX + 16];
    long size = 0;
    long long length = 0;
    int code = busy ? 503 : http_query_text(query, "name", name, sizeof(name)) != 0 ? 415 : 0;
    if(check && !code)
        code = http_query_long(query, "size", &size) != 0 ? 400 : upload_allowed(name, size, lim);
    if(!check && !code)
        code = body_length(head, &length);
    if(!check && !code)
        code = upload_allowed(name, length, lim);
    if(!code && dir_fn(dir, sizeof(dir)) != 0)
        code = 500;
    if(!check && !code)
    {
        long long t0 = clock_now_ms();
        code = upload_receive(io, dir, name, length, body, have, lim, saved, sizeof(saved));
        trace("upload: %s sent %lld bytes in %lld ms, answer %d", ip, length, clock_now_ms() - t0, code);
        if(code == 201)
        {
            struct jbuf b = {0};
            jb_raw(&b, "{\"name\":");
            jb_str(&b, saved);
            jb_raw(&b, "}");
            http_respond_jbuf(io, 201, "application/json", &b);
        }
        else if(code)
            http_respond_code(io, code);
    }
    else if(check && !code)
    {
        /* The space left: the same test the upload will make. */
        code = upload_space_ok(dir, size, lim) ? 204 : 507;
        http_respond_code(io, code);
    }
    else
    {
        http_refuse(io, code, ip, check ? "file refused before sending" : "file refused");
        if(!check && length > 0)
            drain(io, length - (long long)have);
    }
}
