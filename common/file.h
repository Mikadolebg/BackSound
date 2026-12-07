#ifndef BACKSOUND_FILE_H
#define BACKSOUND_FILE_H

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Reads up to n bytes at offset at, through short reads and signals,
   without moving the file offset: what it read, less than n at the end of
   the file or on an error. A signal leaves errno at 0, so that callers
   that cleared it tell the end of the file from an error. */
static inline size_t file_pread(int fd, void* buf, size_t n, uint64_t at)
{
    size_t done = 0;
    while(done < n)
    {
        ssize_t got = pread(fd, (uint8_t*)buf + done, n - done, (off_t)(at + done));
        if(got < 0 && errno == EINTR)
        {
            errno = 0;
            continue;
        }
        if(got <= 0)
            break;
        done += (size_t)got;
    }
    return done;
}

/* A window on [base, end) of a file, read ahead into a buffer its reader
   owns: len bytes held from base, the next to look at at off. */
struct file_window
{
    int fd;
    uint64_t base; /* file offset of the buffer's first byte */
    uint64_t end;  /* end of the bytes to read */
    size_t len;    /* bytes held */
    size_t off;    /* next byte to look at */
};

static inline void file_window_init(struct file_window* w, int fd, uint64_t start, uint64_t end)
{
    w->fd = fd;
    w->base = start;
    w->end = end;
    w->len = 0;
    w->off = 0;
}

/* Whether the bytes held reach the end. */
static inline int file_window_at_end(const struct file_window* w)
{
    return w->base + w->len >= w->end;
}

/* Makes need bytes held from off, fewer at the end: when fewer are, moves
   them to the front of buf (cap bytes) and reads as many more as fit. The
   bytes held from off, or -1 on a read error (errno set); a file that got
   shorter ends where it ends now. */
static inline long file_window_fill(struct file_window* w, uint8_t* buf, size_t cap, size_t need)
{
    if(w->len - w->off >= need || file_window_at_end(w))
        return (long)(w->len - w->off);
    memmove(buf, buf + w->off, w->len - w->off);
    w->base += w->off;
    w->len -= w->off;
    w->off = 0;
    uint64_t at = w->base + w->len, left = w->end - at;
    size_t room = cap - w->len, want = left < room ? (size_t)left : room;
    errno = 0;
    size_t got = file_pread(w->fd, buf + w->len, want, at);
    w->len += got;
    if(got < want)
    {
        if(errno)
            return -1;
        w->end = at + got;
    }
    return (long)w->len;
}

/* Gives the first unit (frame, page) at or after pos and before end: 1
   with where to go on from (its offset, or just past it) in *at and its
   position (in samples) in *position, else 0. */
typedef int (*file_probe)(void* ctx, uint64_t pos, uint64_t end, uint64_t* at, uint64_t* position);

/* Narrows [*lo, hi) by halves, until span bytes are left, around the last
   unit whose position is at or before target, the units' positions
   rising with their offsets: *lo moves to where probe says to go on from,
   its position in *lo_position. */
static inline void file_bisect(file_probe probe, void* ctx, uint64_t target, uint64_t span, uint64_t* lo,
                               uint64_t* lo_position, uint64_t hi)
{
    for(int i = 0; i < 64 && hi - *lo > span; i++) /* 64 halvings reach a byte */
    {
        uint64_t mid = *lo + (hi - *lo) / 2, at, position;
        if(!probe(ctx, mid, hi, &at, &position) || position > target)
            hi = mid;
        else
        {
            *lo = at;
            *lo_position = position;
            hi = hi > at ? hi : at;
        }
    }
}

/* FNV-1a, 64 bits: h carried from one call to the next, FNV_OFFSET first. */
#define FNV_OFFSET 14695981039346656037ull
#define FNV_PRIME  1099511628211ull

static inline uint64_t file_fnv(uint64_t h, const void* data, size_t n)
{
    const unsigned char* p = data;
    for(size_t i = 0; i < n; i++)
        h = (h ^ p[i]) * FNV_PRIME;
    return h;
}

/* The FNV-1a digest of a file's content, 0 when it cannot be read. */
static inline uint64_t file_digest(const char* path)
{
    int fd = open(path, O_RDONLY);
    if(fd < 0)
        return 0;
    uint8_t buf[16384];
    uint64_t h = FNV_OFFSET, at = 0;
    size_t n;
    while((n = file_pread(fd, buf, sizeof(buf), at)) > 0)
    {
        h = file_fnv(h, buf, n);
        at += n;
    }
    close(fd);
    return h;
}

static inline uint16_t le16(const uint8_t* p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static inline uint32_t le32(const uint8_t* p)
{
    return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
}

static inline uint32_t be32(const uint8_t* p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline uint64_t le64(const uint8_t* p)
{
    return (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32;
}

static inline uint64_t be64(const uint8_t* p)
{
    return (uint64_t)be32(p) << 32 | be32(p + 4);
}

static inline void put_le32(uint8_t* p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

/* Writes n bytes at fd's offset, through short writes and signals: 0, or
   -1 with errno set. */
static inline int file_write_all(int fd, const void* buf, size_t n)
{
    size_t done = 0;
    while(done < n)
    {
        ssize_t put = write(fd, (const uint8_t*)buf + done, n - done);
        if(put < 0 && errno == EINTR)
            continue;
        if(put <= 0)
            return -1;
        done += (size_t)put;
    }
    return 0;
}

/* Writes buf as path's content through path.tmp, flushed and renamed over
   it: a power cut leaves the old file or the new one. 0, or -1. */
static inline int file_replace(const char* path, const void* buf, size_t len, int mode)
{
    char tmp[1024];
    if((size_t)snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= sizeof(tmp))
        return -1;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if(fd < 0)
        return -1;
    int ok = file_write_all(fd, buf, len) == 0 && fsync(fd) == 0;
    ok = close(fd) == 0 && ok;
    if(!ok || rename(tmp, path) != 0)
    {
        unlink(tmp);
        return -1;
    }
    return 0;
}

#endif
