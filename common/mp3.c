#include "mp3.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "file.h"
#include "tags.h"

/* How far past the leading tags the first frame is searched, and how much
   of an ID3v2 tag is read for its text frames. Both start small, since
   the frame usually follows the tags at once and the text frames come
   before the cover art, and grow only when that was not enough: scanning a
   library reads a few kilobytes per file. */
#define PROBE_SCAN_FIRST (16 * 1024)
#define PROBE_SCAN       (256 * 1024)
#define PROBE_TAG_FIRST  (16 * 1024)
#define PROBE_TAG_MAX    (256 * 1024)
#define PROBE_MAX_ID3    4 /* leading ID3v2 tags in a row */

static const uint16_t kBitrateV1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
static const uint16_t kBitrateV1L2[16] = {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0};
static const uint16_t kBitrateV2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
static const uint32_t kRateV1[3] = {44100, 48000, 32000};

static uint32_t syncsafe32(const uint8_t* p)
{
    return (uint32_t)(p[0] & 0x7f) << 21 | (uint32_t)(p[1] & 0x7f) << 14 | (uint32_t)(p[2] & 0x7f) << 7 | (p[3] & 0x7f);
}

int mp3_parse_header(const uint8_t* p, struct mp3_header* h)
{
    if(p[0] != 0xff || (p[1] & 0xe0) != 0xe0)
        return 0;
    unsigned ver = (p[1] >> 3) & 3;   /* 0: 2.5, 1: reserved, 2: 2, 3: 1 */
    unsigned layer = (p[1] >> 1) & 3; /* 1: Layer III, 2: Layer II */
    unsigned br = p[2] >> 4;
    unsigned sr = (p[2] >> 2) & 3;
    /* MPEG-2.5 has no Layer II. */
    if(ver == 1 || (layer != 1 && layer != 2) || (layer == 2 && ver == 0) || br == 0 || br == 15 || sr == 3 ||
       (p[3] & 3) == 2)
        return 0;
    int l2 = layer == 2;
    int v1 = ver == 3;
    int mono = (p[3] >> 6) == 3;
    h->version = v1 ? 10 : ver == 2 ? 20 : 25;
    h->channels = mono ? 1 : 2;
    h->padding = (p[2] >> 1) & 1;
    h->crc = !(p[1] & 1);
    h->layer = l2 ? 2 : 3;
    h->bitrate = v1 ? (l2 ? kBitrateV1L2[br] : kBitrateV1[br]) : kBitrateV2[br];
    h->samples = v1 || l2 ? 1152 : 576;
    h->sample_rate = kRateV1[sr] >> (v1 ? 0 : ver == 2 ? 1 : 2);
    h->bytes = (v1 || l2 ? 144000u : 72000u) * h->bitrate / h->sample_rate + h->padding;
    h->side_info = l2 ? 0 : v1 ? (mono ? 17 : 32) : (mono ? 9 : 17);
    return 1;
}

/* Frames of one stream share version and sample rate; a header that
   differs is a false sync. */
static int same_stream(const struct mp3_header* a, const struct mp3_header* b)
{
    return a->version == b->version && a->layer == b->layer && a->sample_rate == b->sample_rate;
}

size_t mp3_id3v2_size(const uint8_t* p, size_t len)
{
    if(len < 10 || memcmp(p, "ID3", 3) != 0 || p[3] == 0xff || p[4] == 0xff)
        return 0;
    if((p[6] | p[7] | p[8] | p[9]) & 0x80)
        return 0;
    /* Only version 2.4 has a footer (flag 0x10). */
    return 10 + (size_t)syncsafe32(p + 6) + ((p[3] == 4 && (p[5] & 0x10)) ? 10 : 0);
}

/* An ID3v2 text frame: an encoding byte, then the text (only the first of
   several NUL-separated values is kept). */
static void decode_text_frame(const uint8_t* d, size_t n, char* dst)
{
    dst[0] = 0;
    if(n < 2)
        return;
    uint8_t enc = d[0];
    d++;
    n--;
    if(enc == 0)
        tags_text(dst, d, n, TAGS_LATIN1);
    else if(enc == 1)
    {
        /* UTF-16 with a byte order mark; little endian when it is missing,
           as most writers produce. */
        int be = 0;
        if(n >= 2 && d[0] == 0xfe && d[1] == 0xff)
            be = 1, d += 2, n -= 2;
        else if(n >= 2 && d[0] == 0xff && d[1] == 0xfe)
            d += 2, n -= 2;
        tags_text(dst, d, n, be ? TAGS_UTF16BE : TAGS_UTF16LE);
    }
    else if(enc == 2)
        tags_text(dst, d, n, TAGS_UTF16BE);
    else if(enc == 3)
        tags_text(dst, d, n, TAGS_UTF8);
}

/* Undoes the unsynchronisation scheme (0xFF 0x00 stands for 0xFF), in
   place; returns the new length. */
static size_t unsynchronise(uint8_t* d, size_t n)
{
    size_t w = 0;
    for(size_t r = 0; r < n; r++)
    {
        d[w++] = d[r];
        if(d[r] == 0xff && r + 1 < n && d[r + 1] == 0)
            r++;
    }
    return w;
}

static char* tag_field(struct audio_tags* t, const uint8_t* id, unsigned major)
{
    if(major == 2)
    {
        if(!memcmp(id, "TT2", 3))
            return t->title;
        if(!memcmp(id, "TP1", 3))
            return t->artist;
        if(!memcmp(id, "TAL", 3))
            return t->album;
        return NULL;
    }
    if(!memcmp(id, "TIT2", 4))
        return t->title;
    if(!memcmp(id, "TPE1", 4))
        return t->artist;
    if(!memcmp(id, "TALB", 4))
        return t->album;
    return NULL;
}

/* One text frame's payload, with the per-frame flags applied: d and n
   are moved past the extra bytes the flags announce, and *copy receives a
   de-unsynchronised copy to free. Returns 0 for frames that cannot be read
   (compressed or encrypted). */
static int frame_payload(unsigned major, unsigned fflags, const uint8_t** d, size_t* n, uint8_t** copy)
{
    *copy = NULL;
    if(major == 3)
    {
        if(fflags & 0x00c0)
            return 0;
        if(fflags & 0x0020)
        {
            if(*n < 1)
                return 0;
            (*d)++, (*n)--;
        }
    }
    else if(major == 4)
    {
        if(fflags & 0x000c)
            return 0;
        if(fflags & 0x0040)
        {
            if(*n < 1)
                return 0;
            (*d)++, (*n)--;
        }
        if(fflags & 0x0001)
        {
            if(*n < 4)
                return 0;
            *d += 4, *n -= 4;
        }
        if(fflags & 0x0002)
        {
            *copy = malloc(*n);
            if(!*copy)
                return 0;
            memcpy(*copy, *d, *n);
            *n = unsynchronise(*copy, *n);
            *d = *copy;
        }
    }
    return 1;
}

void mp3_parse_id3v2(const uint8_t* tag, size_t len, struct audio_tags* t)
{
    if(!mp3_id3v2_size(tag, len))
        return;
    unsigned major = tag[3];
    unsigned flags = tag[5];
    if(major < 2 || major > 4 || (major == 2 && (flags & 0x40)))
        return; /* unknown version, or a compressed 2.2 tag */
    size_t end = 10 + (size_t)syncsafe32(tag + 6);
    if(end > len)
        end = len;
    const uint8_t* body = tag + 10;
    size_t n = end - 10;
    uint8_t* copy = NULL;
    if((flags & 0x80) && major < 4)
    {
        copy = malloc(n ? n : 1);
        if(!copy)
            return;
        memcpy(copy, body, n);
        n = unsynchronise(copy, n);
        body = copy;
    }
    size_t pos = 0;
    if((flags & 0x40) && n >= 4)
        pos = major == 3 ? 4 + (size_t)be32(body) : (size_t)syncsafe32(body);
    size_t hdr = major == 2 ? 6 : 10;
    while(pos + hdr <= n)
    {
        const uint8_t* f = body + pos;
        if(f[0] == 0)
            break; /* padding */
        size_t size;
        unsigned fflags = 0;
        if(major == 2)
            size = (size_t)f[3] << 16 | (size_t)f[4] << 8 | f[5];
        else
        {
            size = major == 4 ? syncsafe32(f + 4) : be32(f + 4);
            fflags = (unsigned)f[8] << 8 | f[9];
        }
        if(size == 0 || size > n - pos - hdr)
            break;
        char* dst = tag_field(t, f, major);
        if(dst && !dst[0])
        {
            const uint8_t* d = f + hdr;
            size_t dn = size;
            uint8_t* fcopy;
            if(frame_payload(major, fflags, &d, &dn, &fcopy))
                decode_text_frame(d, dn, dst);
            free(fcopy);
        }
        pos += hdr + size;
    }
    free(copy);
}

static void latin1_field(const uint8_t* s, size_t n, char* dst)
{
    if(!dst[0])
        tags_text(dst, s, n, TAGS_LATIN1);
}

void mp3_parse_id3v1(const uint8_t* p, struct audio_tags* t)
{
    if(memcmp(p, "TAG", 3) != 0)
        return;
    latin1_field(p + 3, 30, t->title);
    latin1_field(p + 33, 30, t->artist);
    latin1_field(p + 63, 30, t->album);
}

void mp3_parse_vbr_header(const uint8_t* frame, size_t len, const struct mp3_header* h, struct mp3_info* info)
{
    size_t off = 4 + (h->crc ? 2 : 0) + h->side_info;
    if(off + 8 <= len && (!memcmp(frame + off, "Xing", 4) || !memcmp(frame + off, "Info", 4)))
    {
        uint32_t flags = be32(frame + off + 4);
        size_t q = off + 8;
        info->header_frame = 1;
        if(flags & 1)
        {
            if(q + 4 > len)
                return;
            info->frames = be32(frame + q);
            q += 4;
        }
        if(flags & 2)
        {
            if(q + 4 > len)
                return;
            info->stream_bytes = be32(frame + q);
            q += 4;
        }
        if((flags & 4) && q + 100 <= len)
        {
            memcpy(info->toc, frame + q, 100);
            info->has_toc = 1;
        }
        return;
    }
    /* VBRI (Fraunhofer encoder): always 32 bytes after the header. */
    off = 4 + 32;
    if(off + 18 <= len && !memcmp(frame + off, "VBRI", 4))
    {
        info->header_frame = 1;
        info->stream_bytes = be32(frame + off + 10);
        info->frames = be32(frame + off + 14);
    }
}

/* First byte of audio: the header frame carries none. */
static uint64_t first_audio(const struct mp3_info* in)
{
    return in->audio_start + (in->header_frame ? in->first.bytes : 0);
}

uint64_t mp3_duration_ms(const struct mp3_info* in)
{
    const struct mp3_header* h = &in->first;
    if(in->frames && h->sample_rate)
        return (uint64_t)in->frames * h->samples * 1000 / h->sample_rate;
    uint64_t start = first_audio(in);
    if(in->audio_end <= start || !h->bitrate)
        return 0;
    /* bytes * 8 bits / (kbit/s) = milliseconds */
    return (in->audio_end - start) * 8 / h->bitrate;
}

uint64_t mp3_seek_offset(const struct mp3_info* in, uint64_t ms)
{
    uint64_t first = first_audio(in);
    uint64_t dur = in->duration_ms;
    if(ms == 0 || !dur || in->audio_end <= first)
        return first;
    if(ms >= dur)
        return in->audio_end;
    /* At a constant bit rate (the average that of the first frame, within
       1 %), the place proportional to ms is exact, while a table of
       contents has 256 steps over the file: minutes in a long one. Some
       muxers write one for a constant rate. */
    uint64_t average = (in->audio_end - first) * 8 / dur, rate = in->first.bitrate;
    int constant = rate && (average > rate ? average - rate : rate - average) * 100 <= rate;
    if(in->has_toc && !constant)
    {
        /* toc[i]: position at i % of the duration, in 256ths of the
           stream (which starts with the header frame). */
        double pct = 100.0 * (double)ms / (double)dur;
        int i = (int)pct;
        if(i > 99)
            i = 99;
        double a = in->toc[i];
        double b = i < 99 ? in->toc[i + 1] : 256.0;
        double x = a + (b - a) * (pct - i);
        uint64_t bytes = in->stream_bytes ? in->stream_bytes : in->audio_end - in->audio_start;
        uint64_t off = in->audio_start + (uint64_t)(x / 256.0 * (double)bytes);
        if(off < first)
            return first;
        return off > in->audio_end ? in->audio_end : off;
    }
    /* In floating point: a frame count read from the file can make the
       duration, hence the product, huge. */
    return first + (uint64_t)((double)(in->audio_end - first) * ((double)ms / (double)dur));
}

/* Parses the first n bytes (at most) of the ID3v2 tag of `tag` bytes at
   pos. */
static void read_id3v2(int fd, uint64_t pos, size_t tag, size_t n, struct audio_tags* tags)
{
    if(n > tag)
        n = tag;
    uint8_t* buf = malloc(n);
    if(!buf)
        return;
    mp3_parse_id3v2(buf, file_pread(fd, buf, n, pos), tags);
    free(buf);
}

/* Looks for the first frame in [pos, pos + scan) and fills info. A header
   counts when the next frame's header follows it, or when its frame ends
   the audio. 0 when found, else -1. */
static int find_first_frame(int fd, uint64_t pos, uint64_t end, size_t scan, struct mp3_info* info)
{
    size_t want = scan + MP3_MAX_FRAME + 4;
    if(want > end - pos)
        want = (size_t)(end - pos);
    uint8_t* win = malloc(want);
    if(!win)
        return -1;
    size_t n = file_pread(fd, win, want, pos);
    int found = -1;
    for(size_t i = 0; i + 4 <= n && i < scan; i++)
    {
        struct mp3_header h, next;
        if(!mp3_parse_header(win + i, &h) || i + h.bytes > n)
            continue;
        int last = pos + i + h.bytes >= end;
        if(!last && !(i + h.bytes + 4 <= n && mp3_parse_header(win + i + h.bytes, &next) && same_stream(&h, &next)))
            continue;
        info->first = h;
        info->audio_start = pos + i;
        if(h.layer == 3)
            mp3_parse_vbr_header(win + i, h.bytes, &h, info);
        found = 0;
        break;
    }
    free(win);
    return found;
}

int mp3_probe_fd(int fd, struct mp3_info* info, struct audio_tags* tags)
{
    memset(info, 0, sizeof(*info));
    if(tags)
        memset(tags, 0, sizeof(*tags));
    struct stat st;
    if(fstat(fd, &st) != 0 || st.st_size < 4)
        return -1;
    uint64_t size = (uint64_t)st.st_size;
    uint64_t pos = 0;
    for(int i = 0; i < PROBE_MAX_ID3 && pos + 10 <= size; i++)
    {
        uint8_t head[10];
        if(file_pread(fd, head, sizeof(head), pos) != sizeof(head))
            break;
        size_t tag = mp3_id3v2_size(head, sizeof(head));
        if(!tag)
            break;
        if(tags)
        {
            read_id3v2(fd, pos, tag, PROBE_TAG_FIRST, tags);
            if(tag > PROBE_TAG_FIRST && (!tags->title[0] || !tags->artist[0] || !tags->album[0]))
                read_id3v2(fd, pos, tag, PROBE_TAG_MAX, tags);
        }
        pos += tag;
    }
    uint64_t end = size;
    uint8_t tail[128];
    if(end >= 128 && file_pread(fd, tail, 128, end - 128) == 128 && !memcmp(tail, "TAG", 3))
    {
        if(tags)
            mp3_parse_id3v1(tail, tags);
        end -= 128;
    }
    if(end >= 32 && file_pread(fd, tail, 32, end - 32) == 32 && !memcmp(tail, "APETAGEX", 8))
    {
        /* APEv2 footer: the size covers items and footer, the header (flag
           bit 31) comes on top. */
        uint64_t ape = le32(tail + 12) + ((le32(tail + 20) & 0x80000000u) ? 32 : 0);
        if(ape <= end)
            end -= ape;
    }
    if(pos >= end)
        return -1;
    if(find_first_frame(fd, pos, end, PROBE_SCAN_FIRST, info) != 0
       && (end - pos <= PROBE_SCAN_FIRST || find_first_frame(fd, pos, end, PROBE_SCAN, info) != 0))
        return -1;
    /* A Xing/Info frame and nothing after it: no audio. */
    if(info->header_frame && info->audio_start + info->first.bytes >= end)
        return -1;
    info->audio_end = end;
    info->duration_ms = mp3_duration_ms(info);
    return 0;
}

void mp3_reader_init(struct mp3_reader* r, int fd, uint64_t start, uint64_t end)
{
    file_window_init(&r->w, fd, start, end);
    r->synced = 0;
}

int mp3_reader_next(struct mp3_reader* r, struct mp3_header* h, const uint8_t** frame)
{
    struct file_window* w = &r->w;
    for(;;)
    {
        long avail = file_window_fill(w, r->buf, sizeof(r->buf), 4);
        if(avail < 0)
            return -1;
        if(avail < 4)
            return 0;
        if(!mp3_parse_header(r->buf + w->off, h))
        {
            w->off++;
            r->synced = 0;
            continue;
        }
        avail = file_window_fill(w, r->buf, sizeof(r->buf), h->bytes + 4);
        if(avail < 0)
            return -1;
        if((size_t)avail < h->bytes)
            return 0; /* truncated last frame */
        const uint8_t* p = r->buf + w->off;
        if(!r->synced && (size_t)avail >= h->bytes + 4)
        {
            struct mp3_header next;
            if(!mp3_parse_header(p + h->bytes, &next) || !same_stream(h, &next))
            {
                w->off++;
                continue;
            }
        }
        *frame = p;
        w->off += h->bytes;
        r->synced = 1;
        return 1;
    }
}
