#include "wav.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "file.h"
#include "mp3.h"

#define MAX_CHUNKS      64          /* chunks looked at, data included */
#define INFO_MAX        (16 * 1024) /* of a LIST chunk, read for its titles */
#define ID3_MAX         (64 * 1024) /* of an id3 chunk */
#define FORMAT_PCM      1
#define FORMAT_FLOAT    3
#define FORMAT_EXTENDED 0xfffe

static int parse_fmt(const uint8_t* f, size_t n, struct wav_info* w)
{
    if(n < 16)
        return -1;
    unsigned tag = le16(f);
    unsigned channels = le16(f + 2), align = le16(f + 12), bits = le16(f + 14);
    uint32_t rate = le32(f + 4);
    if(tag == FORMAT_EXTENDED)
    {
        /* The sub-format's GUID starts with the format's number. */
        if(n < 40)
            return -1;
        tag = le16(f + 24);
    }
    if(channels < 1 || channels > 2 || rate < 8000 || rate > 192000)
        return -1;
    if(tag == FORMAT_PCM ? bits != 8 && bits != 16 && bits != 24 && bits != 32 : tag != FORMAT_FLOAT || bits != 32)
        return -1;
    if(align != channels * bits / 8)
        return -1;
    w->is_float = tag == FORMAT_FLOAT;
    w->channels = (uint8_t)channels;
    w->bits = (uint8_t)bits;
    w->block_align = (uint16_t)align;
    w->sample_rate = rate;
    return 0;
}

/* The text chunks of a LIST INFO chunk (d starts with "INFO"). */
static void parse_info(const uint8_t* d, size_t n, struct audio_tags* t)
{
    for(size_t pos = 4; pos + 8 <= n;)
    {
        uint32_t size = le32(d + pos + 4);
        size_t room = n - pos - 8, len = size < room ? size : room;
        char* dst = !memcmp(d + pos, "INAM", 4)   ? t->title
                    : !memcmp(d + pos, "IART", 4) ? t->artist
                    : !memcmp(d + pos, "IPRD", 4) ? t->album
                                                  : NULL;
        if(dst && !dst[0])
            tags_text(dst, d + pos + 8, len, TAGS_GUESS);
        if(size > room)
            break;
        pos += 8 + size + (size & 1);
    }
}

static void read_titles(int fd, const uint8_t* id, uint64_t at, uint64_t len, struct audio_tags* t)
{
    int list = !memcmp(id, "LIST", 4);
    size_t max = list ? INFO_MAX : ID3_MAX, n = len < max ? (size_t)len : max;
    uint8_t* d = malloc(n ? n : 1);
    if(!d)
        return;
    n = file_pread(fd, d, n, at);
    if(list && n >= 4 && !memcmp(d, "INFO", 4))
        parse_info(d, n, t);
    else if(!list)
        mp3_parse_id3v2(d, n, t);
    free(d);
}

int wav_probe_fd(int fd, struct wav_info* w, struct audio_tags* tags)
{
    memset(w, 0, sizeof(*w));
    if(tags)
        memset(tags, 0, sizeof(*tags));
    struct stat st;
    uint8_t head[12];
    if(fstat(fd, &st) != 0 || file_pread(fd, head, 12, 0) != 12 || memcmp(head, "RIFF", 4) ||
       memcmp(head + 8, "WAVE", 4))
        return -1;
    uint64_t size = (uint64_t)st.st_size, pos = 12;
    int have_fmt = 0, have_data = 0;
    for(int i = 0; i < MAX_CHUNKS && pos + 8 <= size; i++)
    {
        uint8_t ch[8];
        if(file_pread(fd, ch, 8, pos) != 8)
            break;
        uint64_t body = pos + 8, len = le32(ch + 4), left = size - body;
        if(!memcmp(ch, "fmt ", 4) && !have_fmt)
        {
            uint8_t f[40];
            size_t want = len < sizeof(f) ? (size_t)len : sizeof(f);
            if(file_pread(fd, f, want, body) != want || parse_fmt(f, want, w) != 0)
                return -1;
            have_fmt = 1;
        }
        else if(!memcmp(ch, "data", 4) && !have_data)
        {
            /* A size past the end (a recording cut short, or 0xFFFFFFFF
               from a writer that streams) means the file's end. */
            w->data_start = body;
            w->data_end = len > left ? size : body + len;
            have_data = 1;
        }
        else if(tags && (!memcmp(ch, "LIST", 4) || !memcmp(ch, "id3 ", 4) || !memcmp(ch, "ID3 ", 4)))
            read_titles(fd, ch, body, len < left ? len : left, tags);
        if(len > left)
            break;
        pos = body + len + (len & 1);
    }
    if(!have_fmt || !have_data)
        return -1;
    uint64_t frames = (w->data_end - w->data_start) / w->block_align;
    if(!frames)
        return -1;
    w->data_end = w->data_start + frames * w->block_align;
    return 0;
}

static int16_t clamp16(int32_t v)
{
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

void wav_to_s16(const struct wav_info* w, const uint8_t* in, size_t frames, int16_t* out)
{
    size_t n = frames * w->channels, step = w->bits / 8;
    for(size_t i = 0; i < n; i++, in += step)
    {
        int32_t v;
        if(w->is_float)
        {
            float f;
            memcpy(&f, in, 4);
            v = isfinite(f) ? (int32_t)lrintf(fmaxf(fminf(f, 1.0f), -1.0f) * 32768.0f) : 0;
        }
        else if(w->bits == 8)
            v = ((int32_t)in[0] - 128) * 256;
        else if(w->bits == 16)
            v = (int16_t)le16(in);
        else if(w->bits == 24)
            v = (int32_t)((uint32_t)in[0] << 8 | (uint32_t)in[1] << 16 | (uint32_t)in[2] << 24) / 65536;
        else
            v = (int32_t)le32(in) / 65536;
        out[i] = clamp16(v);
    }
}
