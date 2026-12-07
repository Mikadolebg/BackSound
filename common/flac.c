#include "flac.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "file.h"
#include "mp3.h"

#define MAX_BLOCKS   64          /* metadata blocks looked at */
#define COMMENTS_MAX (64 * 1024) /* of a VORBIS_COMMENT block, read for titles */
#define ID3_MAX      (64 * 1024)
#define TYPE_STREAMINFO 0
#define TYPE_COMMENTS   4
/* Syncs looked at for the expected header past another one (frame_end). */
#define FALLBACK_LOOK 16

static const uint32_t kRates[] = {16000, 22050, 24000, 32000, 44100, 48000, 88200, 96000, 176400, 192000};

/* Frame header sample rates by code; 0: from STREAMINFO, or coded after. */
static const uint32_t kCodeRates[12] = {0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000};
static const uint8_t kCodeBits[8] = {0, 8, 12, 0, 16, 20, 24, 32};

static uint8_t crc8(const uint8_t* p, size_t n)
{
    uint8_t c = 0;
    for(size_t i = 0; i < n; i++)
    {
        c ^= p[i];
        for(int b = 0; b < 8; b++)
            c = (uint8_t)(c & 0x80 ? c << 1 ^ 0x07 : c << 1);
    }
    return c;
}

static int rate_ok(uint32_t rate)
{
    for(size_t i = 0; i < sizeof(kRates) / sizeof(kRates[0]); i++)
        if(kRates[i] == rate)
            return 1;
    return 0;
}

/* The STREAMINFO fields, and whether the coprocessor takes them. */
static int parse_streaminfo(const uint8_t* s, struct flac_info* f)
{
    memcpy(f->streaminfo, s, 34);
    f->min_block = (uint16_t)(s[0] << 8 | s[1]);
    f->max_block = (uint16_t)(s[2] << 8 | s[3]);
    f->min_frame = (uint32_t)s[4] << 16 | (uint32_t)s[5] << 8 | s[6];
    f->max_frame = (uint32_t)s[7] << 16 | (uint32_t)s[8] << 8 | s[9];
    f->sample_rate = (uint32_t)s[10] << 12 | (uint32_t)s[11] << 4 | s[12] >> 4;
    f->channels = (uint8_t)((s[12] >> 1 & 7) + 1);
    f->bits = (uint8_t)(((s[12] & 1) << 4 | s[13] >> 4) + 1);
    f->total_samples = (uint64_t)(s[13] & 15) << 32 | (uint64_t)s[14] << 24 | (uint64_t)s[15] << 16 |
                       (uint64_t)s[16] << 8 | s[17];
    return f->min_block >= 16 && f->max_block <= FLAC_MAX_BLOCK && f->min_block <= f->max_block &&
           f->min_frame <= FLAC_MAX_FRAME && f->max_frame <= FLAC_MAX_FRAME && rate_ok(f->sample_rate) &&
           f->channels <= 2 && (f->bits == 16 || f->bits == 24);
}

void flac_parse_comments(const uint8_t* d, size_t n, struct audio_tags* t)
{
    if(n < 8)
        return;
    uint64_t pos = 4 + (uint64_t)le32(d); /* past the vendor string */
    if(pos + 4 > n)
        return;
    uint32_t count = le32(d + pos);
    pos += 4;
    for(uint32_t i = 0; i < count && pos + 4 <= n; i++)
    {
        uint32_t len = le32(d + pos);
        pos += 4;
        if(len > n - pos)
            return;
        const char* c = (const char*)d + pos;
        const char* eq = memchr(c, '=', len);
        if(eq)
        {
            size_t key = (size_t)(eq - c);
            char* dst = key == 5 && !strncasecmp(c, "TITLE", 5)    ? t->title
                        : key == 6 && !strncasecmp(c, "ARTIST", 6) ? t->artist
                        : key == 5 && !strncasecmp(c, "ALBUM", 5)  ? t->album
                                                                   : NULL;
            if(dst && !dst[0])
                tags_text(dst, (const uint8_t*)eq + 1, len - key - 1, TAGS_UTF8);
        }
        pos += len;
    }
}

static void read_comments(int fd, uint64_t at, uint32_t len, struct audio_tags* t)
{
    size_t n = len < COMMENTS_MAX ? len : COMMENTS_MAX;
    uint8_t* d = malloc(n ? n : 1);
    if(!d)
        return;
    flac_parse_comments(d, file_pread(fd, d, n, at), t);
    free(d);
}

/* Past a leading ID3v2 tag, whose titles count when the stream has none. */
static uint64_t skip_id3(int fd, struct audio_tags* tags)
{
    uint8_t head[10];
    if(file_pread(fd, head, sizeof(head), 0) != sizeof(head))
        return 0;
    size_t size = mp3_id3v2_size(head, sizeof(head));
    if(size && tags)
    {
        size_t n = size < ID3_MAX ? size : ID3_MAX;
        uint8_t* d = malloc(n);
        if(d)
        {
            mp3_parse_id3v2(d, file_pread(fd, d, n, 0), tags);
            free(d);
        }
    }
    return size;
}

int flac_probe_fd(int fd, struct flac_info* f, struct audio_tags* tags)
{
    memset(f, 0, sizeof(*f));
    struct audio_tags id3;
    memset(&id3, 0, sizeof(id3));
    struct stat st;
    uint8_t magic[4];
    uint64_t pos = skip_id3(fd, &id3);
    if(fstat(fd, &st) != 0 || file_pread(fd, magic, 4, pos) != 4 || memcmp(magic, "fLaC", 4))
        return -1;
    if(tags)
        memset(tags, 0, sizeof(*tags));
    uint64_t size = (uint64_t)st.st_size;
    pos += 4;
    int have_info = 0, last = 0;
    for(int i = 0; i < MAX_BLOCKS && !last; i++)
    {
        uint8_t h[4], s[34];
        if(file_pread(fd, h, 4, pos) != 4)
            return -1;
        last = h[0] & 0x80;
        uint32_t len = (uint32_t)h[1] << 16 | (uint32_t)h[2] << 8 | h[3];
        if(len > size - pos - 4)
            return -1;
        int type = h[0] & 0x7f;
        if(type == TYPE_STREAMINFO && !have_info)
        {
            if(len < 34 || file_pread(fd, s, 34, pos + 4) != 34 || !parse_streaminfo(s, f))
                return -1;
            have_info = 1;
        }
        else if(type == TYPE_COMMENTS && tags)
            read_comments(fd, pos + 4, len, tags);
        pos += 4 + (uint64_t)len;
    }
    uint8_t frame[16];
    uint32_t samples;
    uint64_t number;
    size_t got = file_pread(fd, frame, sizeof(frame), pos);
    if(!have_info || !last || !flac_frame_header(frame, got, f, &samples, &number))
        return -1;
    f->variable = frame[1] & 1;
    f->audio_start = pos;
    f->audio_end = size;
    /* An ID3v1 tag some writers append. */
    uint8_t tail[3];
    if(size >= pos + 128 && file_pread(fd, tail, 3, size - 128) == 3 && !memcmp(tail, "TAG", 3))
        f->audio_end = size - 128;
    if(tags)
    {
        if(!tags->title[0])
            memcpy(tags->title, id3.title, sizeof(id3.title));
        if(!tags->artist[0])
            memcpy(tags->artist, id3.artist, sizeof(id3.artist));
        if(!tags->album[0])
            memcpy(tags->album, id3.album, sizeof(id3.album));
    }
    return 0;
}

/* The coded frame or sample number (UTF-8-like, 1 to 7 bytes) into *value:
   its length in bytes, 0 when malformed. */
static size_t coded_number(const uint8_t* p, size_t len, uint64_t* value)
{
    if(!len)
        return 0;
    unsigned first = p[0], n = 1;
    if(first >= 0x80)
    {
        if((first & 0xe0) == 0xc0)
            n = 2;
        else if((first & 0xf0) == 0xe0)
            n = 3;
        else if((first & 0xf8) == 0xf0)
            n = 4;
        else if((first & 0xfc) == 0xf8)
            n = 5;
        else if((first & 0xfe) == 0xfc)
            n = 6;
        else if(first == 0xfe)
            n = 7;
        else
            return 0;
    }
    if(n > len)
        return 0;
    uint64_t v = n == 1 ? first : first & (0x7fu >> n);
    for(unsigned i = 1; i < n; i++)
    {
        if((p[i] & 0xc0) != 0x80)
            return 0;
        v = v << 6 | (p[i] & 0x3f);
    }
    *value = v;
    return n;
}

int flac_frame_header(const uint8_t* p, size_t len, const struct flac_info* f, uint32_t* samples, uint64_t* number)
{
    if(len < 6 || p[0] != 0xff || (p[1] & 0xfe) != 0xf8 || (p[3] & 1))
        return 0;
    unsigned bs = p[2] >> 4, rate = p[2] & 15, ch = p[3] >> 4, bits = p[3] >> 1 & 7;
    if(!bs || rate == 15 || ch > 10 || bits == 3)
        return 0;
    size_t pos = 4, n = coded_number(p + pos, len - pos, number);
    if(!n || (n == 7 && !(p[1] & 1)))
        return 0;
    pos += n;
    uint32_t block;
    if(bs == 1)
        block = 192;
    else if(bs <= 5)
        block = 576u << (bs - 2);
    else if(bs == 6 || bs == 7)
    {
        size_t k = bs == 6 ? 1 : 2;
        if(pos + k > len)
            return 0;
        block = (bs == 6 ? p[pos] : (uint32_t)p[pos] << 8 | p[pos + 1]) + 1u;
        pos += k;
    }
    else
        block = 256u << (bs - 8);
    uint32_t hz = rate < 12 ? kCodeRates[rate] : 0;
    if(rate >= 12)
    {
        size_t k = rate == 12 ? 1 : 2;
        if(pos + k > len)
            return 0;
        uint32_t v = rate == 12 ? p[pos] : (uint32_t)p[pos] << 8 | p[pos + 1];
        hz = rate == 12 ? v * 1000 : rate == 13 ? v : v * 10;
        pos += k;
    }
    if(pos >= len || crc8(p, pos) != p[pos])
        return 0;
    unsigned channels = ch < 8 ? ch + 1 : 2;
    if((hz && hz != f->sample_rate) || channels != f->channels || (bits && kCodeBits[bits] != f->bits) ||
       block > FLAC_MAX_BLOCK || block > f->max_block)
        return 0;
    *samples = block;
    return 1;
}

void flac_reader_init(struct flac_reader* r, int fd, const struct flac_info* f, uint64_t start)
{
    r->info = f;
    file_window_init(&r->w, fd, start, f->audio_end);
}

/* The first sample of the frame whose header starts at p (n bytes there),
   or -1 when no frame of the stream starts there. */
static int64_t frame_sample(const uint8_t* p, size_t n, const struct flac_info* f)
{
    uint32_t s;
    uint64_t num;
    if(n < 6 || p[0] != 0xff || (p[1] & 0xfe) != 0xf8 || !flac_frame_header(p, n, f, &s, &num))
        return -1;
    uint64_t first = f->variable ? num : num * f->max_block;
    return f->total_samples && first >= f->total_samples ? -1 : (int64_t)first;
}

/* The first frame at or after pos, before end, searched over a frame's
   length: 1 with its offset and first sample (a file_probe; ctx is the
   reader). */
static int frame_near(void* ctx, uint64_t pos, uint64_t end, uint64_t* at, uint64_t* first)
{
    struct flac_reader* r = ctx;
    uint64_t left = end > pos ? end - pos : 0;
    size_t n = file_pread(r->w.fd, r->buf, left < FLAC_MAX_FRAME + 16 ? (size_t)left : FLAC_MAX_FRAME + 16, pos);
    for(size_t i = 0; i + 6 <= n; i++)
    {
        int64_t s = frame_sample(r->buf + i, n - i, r->info);
        if(s >= 0)
        {
            *at = pos + i;
            *first = (uint64_t)s;
            return 1;
        }
    }
    return 0;
}

uint64_t flac_reader_seek(struct flac_reader* r, int fd, const struct flac_info* f, uint64_t sample)
{
    if(f->total_samples && sample >= f->total_samples)
    {
        flac_reader_init(r, fd, f, f->audio_end);
        return f->total_samples;
    }
    /* lo: a frame at or before sample. */
    uint64_t lo = f->audio_start, lo_sample = 0;
    flac_reader_init(r, fd, f, lo);
    if(sample)
        file_bisect(frame_near, r, sample, FLAC_MAX_FRAME, &lo, &lo_sample, f->audio_end);
    /* Within a frame's length of it: the last frame there that starts at
       or before sample, its numbers rising. */
    uint64_t left = f->audio_end - lo;
    size_t n = file_pread(fd, r->buf, left < sizeof(r->buf) ? (size_t)left : sizeof(r->buf), lo);
    uint64_t best = lo, best_sample = lo_sample;
    for(size_t i = 1; sample && i + 6 <= n; i++)
    {
        int64_t s = frame_sample(r->buf + i, n - i, f);
        if(s < 0 || (uint64_t)s <= best_sample)
            continue;
        if((uint64_t)s > sample)
            break;
        best = lo + i, best_sample = (uint64_t)s;
    }
    flac_reader_init(r, fd, f, best);
    return best_sample;
}

/* Where the frame at off ends: the next header with the number expected,
   else another header (the expected one is damaged), else the end of the
   audio when the rest fits in a frame; 0 when none (a false header, or
   damage). Past another header, FALLBACK_LOOK more syncs at most are
   looked at for the expected one: a file of headers with other numbers
   would otherwise cost a whole frame's search each. */
static size_t frame_end(const struct flac_reader* r, uint64_t expect)
{
    const struct file_window* w = &r->w;
    size_t fallback = 0, last = w->off + FLAC_MAX_FRAME, looked = 0;
    for(size_t i = w->off + 2; i + 6 <= w->len && i <= last && looked <= FALLBACK_LOOK; i++)
    {
        uint32_t s;
        uint64_t num;
        if(r->buf[i] != 0xff || (r->buf[i + 1] & 0xfe) != 0xf8)
            continue;
        if(fallback)
            looked++;
        if(!flac_frame_header(r->buf + i, w->len - i, r->info, &s, &num))
            continue;
        if(num == expect)
            return i;
        if(!fallback)
            fallback = i;
    }
    if(fallback)
        return fallback;
    return file_window_at_end(w) && w->len - w->off <= FLAC_MAX_FRAME ? w->len : 0;
}

int flac_reader_next(struct flac_reader* r, const uint8_t** frame, uint32_t* size, uint32_t* samples)
{
    struct file_window* w = &r->w;
    for(;;)
    {
        /* Room for the longest frame and the next header, unless the audio
           ends before. */
        long left = file_window_fill(w, r->buf, sizeof(r->buf), FLAC_MAX_FRAME + 16);
        if(left < 0)
            return -1;
        if(left < 6)
            return 0;
        const uint8_t* p = r->buf + w->off;
        uint32_t s;
        uint64_t num;
        size_t end = 0;
        if(flac_frame_header(p, (size_t)left, r->info, &s, &num))
            end = frame_end(r, r->info->variable ? num + s : num + 1);
        if(!end)
        {
            /* On to the next byte that could start a header. */
            const uint8_t* ff = memchr(p + 1, 0xff, (size_t)left - 1);
            w->off = ff ? (size_t)(ff - r->buf) : w->len;
            continue;
        }
        *frame = p;
        *size = (uint32_t)(end - w->off);
        *samples = s;
        w->off = end;
        return 1;
    }
}
