#include "adts.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "file.h"
#include "mp3.h"

#define PROBE_SCAN   (64 * 1024) /* searched past the leading tags for the first frame */
#define PROBE_FRAMES 32          /* frames averaged for the duration, per window */
#define PROBE_WINDOWS 3          /* places of the file they are read at */
#define ID3_MAX      (64 * 1024)
#define MAX_ID3      4           /* leading ID3v2 tags in a row */

/* By index; the last, 7.35 kHz, is left out: under a sixth of 48 kHz (see
   resample.h). */
static const uint32_t kRates[12] = {96000, 88200, 64000, 48000, 44100, 32000,
                                    24000, 22050, 16000, 12000, 11025, 8000};

uint32_t adts_rate(unsigned index)
{
    return index < 12 ? kRates[index] : 0;
}

int adts_parse_header(const uint8_t* p, size_t len, struct adts_header* h)
{
    /* Sync, any MPEG version, layer 0. */
    if(len < ADTS_HEADER || p[0] != 0xff || (p[1] & 0xf6) != 0xf0)
        return 0;
    unsigned profile = p[2] >> 6, index = p[2] >> 2 & 15, channels = (unsigned)(p[2] & 1) << 2 | p[3] >> 6;
    unsigned bytes = (unsigned)(p[3] & 3) << 11 | (unsigned)p[4] << 3 | p[5] >> 5;
    unsigned crc = !(p[1] & 1);
    if(profile != 1 || !adts_rate(index) || channels < 1 || channels > 2 || bytes <= ADTS_HEADER + 2 * crc ||
       bytes > ADTS_MAX_FRAME)
        return 0;
    h->rate_index = (uint8_t)index;
    h->channels = (uint8_t)channels;
    h->crc = (uint8_t)crc;
    h->bytes = (uint16_t)bytes;
    h->samples = (uint16_t)(ADTS_BLOCK_SAMPLES * ((p[6] & 3) + 1));
    h->sample_rate = kRates[index];
    return 1;
}

void adts_make_header(uint8_t* out, unsigned rate_index, unsigned channels, size_t payload)
{
    size_t len = payload + ADTS_HEADER;
    out[0] = 0xff;
    out[1] = 0xf1; /* MPEG-4, layer 0, no CRC */
    out[2] = (uint8_t)(1u << 6 | (rate_index & 15) << 2 | (channels >> 2 & 1));
    out[3] = (uint8_t)((channels & 3) << 6 | (len >> 11 & 3));
    out[4] = (uint8_t)(len >> 3);
    out[5] = (uint8_t)((len & 7) << 5 | 0x1f); /* buffer fullness 0x7ff: variable rate */
    out[6] = 0xfc;                             /* one raw data block */
}

static int same_stream(const struct adts_header* a, const struct adts_header* b)
{
    return a->rate_index == b->rate_index && a->channels == b->channels;
}

/* Past the leading ID3v2 tags, the first of which gives titles. */
static uint64_t skip_tags(int fd, struct audio_tags* tags)
{
    uint64_t pos = 0;
    for(int i = 0; i < MAX_ID3; i++)
    {
        uint8_t head[10];
        size_t size = file_pread(fd, head, sizeof(head), pos) == sizeof(head) ? mp3_id3v2_size(head, sizeof(head)) : 0;
        if(!size)
            break;
        if(tags && i == 0)
        {
            size_t n = size < ID3_MAX ? size : ID3_MAX;
            uint8_t* d = malloc(n);
            if(d)
            {
                mp3_parse_id3v2(d, file_pread(fd, d, n, pos), tags);
                free(d);
            }
        }
        pos += size;
    }
    return pos;
}

/* The first frame at or after pos whose next frame follows it. */
static int find_first(int fd, uint64_t pos, uint64_t end, struct adts_info* a)
{
    uint8_t* win = malloc(PROBE_SCAN + ADTS_MAX_FRAME + ADTS_HEADER);
    if(!win)
        return -1;
    size_t n = file_pread(fd, win, PROBE_SCAN + ADTS_MAX_FRAME + ADTS_HEADER, pos);
    int rc = -1;
    for(size_t i = 0; i < n && i < PROBE_SCAN && rc; i++)
    {
        struct adts_header h, next;
        if(!adts_parse_header(win + i, n - i, &h))
            continue;
        int last = pos + i + h.bytes >= end;
        int room = i + h.bytes + ADTS_HEADER <= n;
        if(last || (room && adts_parse_header(win + i + h.bytes, n - i - h.bytes, &next) && same_stream(&h, &next)))
        {
            a->first = h;
            a->audio_start = pos + i;
            rc = 0;
        }
    }
    free(win);
    return rc;
}

int adts_probe_fd(int fd, struct adts_info* a, struct audio_tags* tags)
{
    memset(a, 0, sizeof(*a));
    if(tags)
        memset(tags, 0, sizeof(*tags));
    struct stat st;
    if(fstat(fd, &st) != 0)
        return -1;
    uint64_t end = (uint64_t)st.st_size;
    uint8_t tail[3];
    if(end >= 128 && file_pread(fd, tail, 3, end - 128) == 3 && !memcmp(tail, "TAG", 3))
        end -= 128;
    uint64_t pos = skip_tags(fd, tags);
    if(pos >= end || find_first(fd, pos, end, a) != 0)
        return -1;
    a->audio_end = end;
    /* The average frame gives the duration: frames read at the start, a
       third and two thirds in, for a start often quieter (smaller frames)
       than the rest. */
    uint64_t bytes = 0;
    int frames = 0;
    for(int w = 0; w < PROBE_WINDOWS; w++)
    {
        struct adts_info at_window;
        uint64_t at = a->audio_start + (end - a->audio_start) / PROBE_WINDOWS * (uint64_t)w;
        if(w && find_first(fd, at, end, &at_window) != 0)
            continue;
        at = w ? at_window.audio_start : a->audio_start;
        for(int i = 0; i < PROBE_FRAMES && at < end; i++, frames++)
        {
            uint8_t head[ADTS_HEADER];
            struct adts_header h;
            if(file_pread(fd, head, sizeof(head), at) != sizeof(head) || !adts_parse_header(head, sizeof(head), &h))
                break;
            bytes += h.bytes;
            at += h.bytes;
        }
    }
    if(frames && bytes)
    {
        double per_frame = (double)bytes / frames, count = (double)(end - a->audio_start) / per_frame;
        a->duration_ms = (uint64_t)(count * a->first.samples * 1000.0 / a->first.sample_rate);
        a->bitrate_kbps = (uint32_t)(per_frame * 8.0 * a->first.sample_rate / a->first.samples / 1000.0);
    }
    return 0;
}

uint64_t adts_seek_offset(const struct adts_info* a, uint64_t ms)
{
    if(!a->duration_ms || ms >= a->duration_ms)
        return ms ? a->audio_end : a->audio_start;
    return a->audio_start + (uint64_t)((double)(a->audio_end - a->audio_start) * ((double)ms / a->duration_ms));
}

void adts_reader_init(struct adts_reader* r, int fd, const struct adts_info* a, uint64_t start)
{
    r->info = a;
    file_window_init(&r->w, fd, start, a->audio_end);
}

int adts_reader_next(struct adts_reader* r, const uint8_t** frame, struct adts_header* h)
{
    struct file_window* w = &r->w;
    for(;;)
    {
        long left = file_window_fill(w, r->buf, sizeof(r->buf), ADTS_MAX_FRAME + ADTS_HEADER);
        if(left < 0)
            return -1;
        size_t have = (size_t)left;
        if(have < ADTS_HEADER)
            return 0;
        const uint8_t* p = r->buf + w->off;
        struct adts_header next;
        /* A frame counts when the stream's next header follows it, or when
           it ends the audio (bar a few bytes too short for a header). */
        int ends = file_window_at_end(w);
        if(adts_parse_header(p, have, h) && same_stream(h, &r->info->first) && h->bytes <= have &&
           ((ends && have - h->bytes < ADTS_HEADER) ||
            (adts_parse_header(p + h->bytes, have - h->bytes, &next) && same_stream(h, &next))))
        {
            *frame = p;
            w->off += h->bytes;
            return 1;
        }
        /* On to the next byte that could start a header. */
        const uint8_t* ff = memchr(p + 1, 0xff, have - 1);
        w->off = ff ? (size_t)(ff - r->buf) : w->len;
    }
}
