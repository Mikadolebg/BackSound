/* The formats besides MP3 (common/audio.h): names, what each file is, its
   duration and titles, its units from the start and from a position, the
   samples turned into 16-bit ones, and damaged files, which must be
   refused or read within their bounds.

   usage: test_audio DATA_DIR */
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "audio.h"
#include "check.h"
#include "file.h"
#include "helpers.h"

#define TWO_PI 6.283185307179586

static const char* g_data;

static int open_data(const char* name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", g_data, name);
    return open(path, O_RDONLY);
}

/* Writes bytes to a temporary file and opens it for reading. */
static int open_bytes(const void* d, size_t n)
{
    char path[] = "/tmp/bs_audio_XXXXXX";
    int fd = mkstemp(path);
    if(fd < 0)
        return -1;
    unlink(path);
    if(write(fd, d, n) != (ssize_t)n)
    {
        close(fd);
        return -1;
    }
    return fd;
}

static void names(void)
{
    CHECK(audio_is_name("a.mp3"));
    CHECK(audio_is_name("Pluie.MP3"));
    CHECK(audio_is_name("x.Wav"));
    CHECK(!audio_is_name(".wav"));
    CHECK(!audio_is_name(".hidden.mp3"));
    CHECK(!audio_is_name("a.mp3.part"));
    CHECK(!audio_is_name("mp3"));
    CHECK(!audio_is_name("a.txt"));
    CHECK_EQ_INT(audio_name_base("a.b.wav"), 3);
    CHECK_EQ_INT(audio_name_base("none"), 4);
}

static void texts(void)
{
    char out[AUDIO_TEXT_MAX];
    tags_text(out, (const uint8_t*)"Caf\xe9  ", 7, TAGS_GUESS);
    CHECK(!strcmp(out, "Caf\xc3\xa9"));
    tags_text(out, (const uint8_t*)"Caf\xc3\xa9", 5, TAGS_GUESS);
    CHECK(!strcmp(out, "Caf\xc3\xa9"));
    tags_text(out, (const uint8_t*)"\xef\xbf\xbd", 3, TAGS_GUESS);
    CHECK(!strcmp(out, "\xef\xbf\xbd"));
    tags_text(out, (const uint8_t*)"a\0b", 3, TAGS_UTF8);
    CHECK(!strcmp(out, "a"));
}

struct expect
{
    const char* name;
    uint32_t rate;
    uint8_t channels;
    uint32_t duration_ms;
    const char* title;
};

/* Every unit read from the start, then from the middle. */
static uint64_t read_all(int fd, const struct audio_info* info, uint64_t ms, uint32_t* first_samples)
{
    static struct audio_reader r;
    struct audio_unit u;
    audio_reader_init(&r, fd, info, ms);
    uint64_t total = 0;
    int rc, units = 0;
    while((rc = audio_reader_next(&r, &u)) == 1)
    {
        if(!units++)
            *first_samples = u.samples;
        CHECK(u.samples > 0 && u.samples <= AUDIO_PCM_FRAMES);
        CHECK_EQ_INT(u.size, u.samples * info->u.wav.block_align);
        CHECK_EQ_INT(u.sample_rate, info->sample_rate);
        total += u.samples;
    }
    CHECK_EQ_INT(rc, 0);
    return total;
}

/* The two tones come back from the 16-bit samples of the first second. */
static void tones(int fd, const struct audio_info* info)
{
    static struct audio_reader r;
    static int16_t pcm[AUDIO_PCM_FRAMES * 2];
    struct audio_unit u;
    audio_reader_init(&r, fd, info, 0);
    double err = 0, peak = 0;
    uint64_t at = 0;
    while(audio_reader_next(&r, &u) == 1 && at < info->sample_rate / 2)
    {
        uint32_t used, bytes;
        CHECK_EQ_INT(audio_pcm_unit(info, &u, 0, pcm, &used, &bytes), 0);
        CHECK_EQ_INT(used, u.size);
        CHECK_EQ_INT(bytes, u.samples * info->channels * 2);
        for(uint32_t i = 0; i < u.samples; i++, at++)
        {
            /* ffmpeg's sine source: amplitude 1/8. */
            double want = sin(TWO_PI * 440.0 * (double)at / info->sample_rate) / 8.0;
            double got = pcm[i * info->channels] / 32768.0;
            err = fmax(err, fabs(got - want));
            peak = fmax(peak, fabs(got));
        }
    }
    printf("  %u Hz, %u bits: peak %.4f, largest error %.6f\n", info->sample_rate, info->u.wav.bits, peak, err);
    CHECK(peak > 0.12 && peak < 0.13);
    CHECK(err < (info->u.wav.bits == 8 ? 0.01 : 0.0002));
}

static void wav_files(void)
{
    static const struct expect files[] = {
        {"s16.wav", 44100, 2, 1500, "Pluie \xc3\xa0 Paris"},
        {"s24.wav", 48000, 1, 1000, ""},
        {"f32.wav", 96000, 2, 500, ""},
        {"u8.wav", 8000, 1, 1000, ""},
    };
    for(size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
    {
        const struct expect* e = &files[i];
        int fd = open_data(e->name);
        CHECK(fd >= 0);
        struct audio_info info;
        struct audio_tags tags;
        CHECK_EQ_INT(audio_probe_fd(fd, &info, &tags), 0);
        CHECK_EQ_INT(info.codec, AUDIO_PCM);
        CHECK_EQ_INT(info.sample_rate, e->rate);
        CHECK_EQ_INT(info.channels, e->channels);
        CHECK_EQ_INT(info.duration_ms, e->duration_ms);
        CHECK(!strcmp(tags.title, e->title));
        uint32_t first = 0;
        uint64_t frames = (uint64_t)e->rate * e->duration_ms / 1000;
        CHECK_EQ_INT(read_all(fd, &info, 0, &first), frames);
        CHECK_EQ_INT(first, AUDIO_PCM_FRAMES);
        /* From the middle: the frames left. */
        CHECK_EQ_INT(read_all(fd, &info, e->duration_ms / 2, &first), frames - frames / 2);
        /* Past the end: nothing. */
        CHECK_EQ_INT(read_all(fd, &info, e->duration_ms * 2, &first), 0);
        tones(fd, &info);
        close(fd);
    }
    int fd = open_data("s16.wav");
    struct audio_info info;
    struct audio_tags tags;
    CHECK_EQ_INT(audio_probe_fd(fd, &info, &tags), 0);
    CHECK(!strcmp(tags.artist, "BackSound"));
    CHECK(!strcmp(tags.album, "Tests"));
    CHECK_EQ_INT(info.bitrate_kbps, 1411);
    close(fd);
}

/* A WAVE file: header, then the given chunks. */
static size_t riff(uint8_t* out, const uint8_t* chunks, size_t n)
{
    memcpy(out, "RIFF", 4);
    uint32_t size = (uint32_t)(n + 4);
    memcpy(out + 4, &size, 4);
    memcpy(out + 8, "WAVE", 4);
    memcpy(out + 12, chunks, n);
    return 12 + n;
}

static size_t chunk(uint8_t* out, const char* id, const void* body, uint32_t declared, size_t real)
{
    memcpy(out, id, 4);
    memcpy(out + 4, &declared, 4);
    memcpy(out + 8, body, real);
    return 8 + real;
}

static int probe_bytes(const uint8_t* d, size_t n, struct audio_info* info, struct audio_tags* tags)
{
    int fd = open_bytes(d, n);
    int rc = fd >= 0 ? audio_probe_fd(fd, info, tags) : -2;
    if(fd >= 0)
        close(fd);
    return rc;
}

static size_t fmt16(uint8_t* out, uint16_t tag, uint16_t ch, uint32_t rate, uint16_t bits)
{
    uint8_t f[16];
    uint16_t align = (uint16_t)(ch * bits / 8);
    uint32_t byte_rate = rate * align;
    memcpy(f, &tag, 2);
    memcpy(f + 2, &ch, 2);
    memcpy(f + 4, &rate, 4);
    memcpy(f + 8, &byte_rate, 4);
    memcpy(f + 12, &align, 2);
    memcpy(f + 14, &bits, 2);
    return chunk(out, "fmt ", f, 16, 16);
}

static void damaged(void)
{
    static uint8_t body[4096], file[8192], pcm[400];
    struct audio_info info;
    struct audio_tags tags;
    size_t n;

    /* A data chunk that claims more than the file holds: read to the end. */
    n = fmt16(body, 1, 2, 44100, 16);
    n += chunk(body + n, "data", pcm, 0xffffffffu, sizeof(pcm));
    CHECK_EQ_INT(probe_bytes(file, riff(file, body, n), &info, &tags), 0);
    CHECK_EQ_INT(info.u.wav.data_end - info.u.wav.data_start, sizeof(pcm));

    /* An odd tail: whole frames only. */
    n = fmt16(body, 1, 2, 44100, 16);
    n += chunk(body + n, "data", pcm, 7, 7);
    CHECK_EQ_INT(probe_bytes(file, riff(file, body, n), &info, &tags), 0);
    CHECK_EQ_INT(info.u.wav.data_end - info.u.wav.data_start, 4);

    /* Refused: 3 channels, 12 bits, 64-bit floats, a rate of 0, no data,
       no fmt, a short fmt, not WAVE, an empty data chunk. */
    static const struct
    {
        uint16_t tag, ch, bits;
        uint32_t rate;
    } bad[] = {{1, 3, 16, 44100}, {1, 2, 12, 44100}, {3, 2, 64, 44100}, {1, 2, 16, 0}, {2, 2, 4, 44100}};
    for(size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    {
        n = fmt16(body, bad[i].tag, bad[i].ch, bad[i].rate, bad[i].bits);
        n += chunk(body + n, "data", pcm, sizeof(pcm), sizeof(pcm));
        CHECK_EQ_INT(probe_bytes(file, riff(file, body, n), &info, &tags), -1);
    }
    n = fmt16(body, 1, 2, 44100, 16);
    CHECK_EQ_INT(probe_bytes(file, riff(file, body, n), &info, &tags), -1);
    n = chunk(body, "data", pcm, sizeof(pcm), sizeof(pcm));
    CHECK_EQ_INT(probe_bytes(file, riff(file, body, n), &info, &tags), -1);
    n = chunk(body, "fmt ", pcm, 8, 8);
    n += chunk(body + n, "data", pcm, sizeof(pcm), sizeof(pcm));
    CHECK_EQ_INT(probe_bytes(file, riff(file, body, n), &info, &tags), -1);
    n = fmt16(body, 1, 2, 44100, 16);
    n += chunk(body + n, "data", pcm, 0, 0);
    CHECK_EQ_INT(probe_bytes(file, riff(file, body, n), &info, &tags), -1);
    memcpy(file, "RIFF\0\0\0\0WAVX", 12);
    CHECK_EQ_INT(probe_bytes(file, 12, &info, &tags), -1);
    CHECK_EQ_INT(probe_bytes(file, 3, &info, &tags), -1);

    /* A LIST chunk whose text claims more than the chunk: cut, not
       overrun; an odd-sized chunk is padded. */
    static const uint8_t list[] = "INFOINAM\xff\x00\x00\x00Long title!";
    n = fmt16(body, 1, 1, 8000, 8);
    n += chunk(body + n, "LIST", list, sizeof(list) - 1, sizeof(list) - 1);
    body[n++] = 0;
    n += chunk(body + n, "data", pcm, sizeof(pcm), sizeof(pcm));
    CHECK_EQ_INT(probe_bytes(file, riff(file, body, n), &info, &tags), 0);
    CHECK(!strcmp(tags.title, "Long title!"));
    CHECK_EQ_INT(info.u.wav.data_end - info.u.wav.data_start, sizeof(pcm));

    /* Many empty chunks before the data: given up after the limit. */
    n = fmt16(body, 1, 1, 8000, 8);
    for(int i = 0; i < 80; i++)
        n += chunk(body + n, "junk", pcm, 0, 0);
    n += chunk(body + n, "data", pcm, sizeof(pcm), sizeof(pcm));
    CHECK_EQ_INT(probe_bytes(file, riff(file, body, n), &info, &tags), -1);
}

/* Every frame of a FLAC stream: whole, numbered in order, within the
   coprocessor's limits; their samples and bytes add up to the stream. */
static uint64_t flac_frames(int fd, const struct audio_info* info, uint64_t ms, int* count, uint64_t* bytes)
{
    static struct audio_reader r;
    struct audio_unit u;
    audio_reader_init(&r, fd, info, ms);
    uint64_t samples = 0, first = 0;
    *count = 0;
    *bytes = 0;
    while(audio_reader_next(&r, &u) == 1)
    {
        uint32_t s;
        uint64_t num;
        CHECK(flac_frame_header(u.data, u.size, &info->u.flac, &s, &num));
        if(!*count)
            first = num;
        CHECK_EQ_INT(num, first + (uint64_t)*count);
        CHECK_EQ_INT(s, u.samples);
        CHECK(u.size <= FLAC_MAX_FRAME);
        samples += u.samples;
        *bytes += u.size;
        ++*count;
    }
    return samples;
}

static void flac_file(const char* name, uint32_t rate, uint32_t ms, const char* title)
{
    int fd = open_data(name);
    struct audio_info info;
    struct audio_tags tags;
    CHECK_EQ_INT(audio_probe_fd(fd, &info, &tags), 0);
    CHECK_EQ_INT(info.codec, AUDIO_FLAC);
    CHECK_EQ_INT(info.sample_rate, rate);
    CHECK_EQ_INT(info.channels, 2);
    CHECK_EQ_INT(info.duration_ms, ms);
    CHECK(!strcmp(tags.title, title));
    const struct flac_info* f = &info.u.flac;
    int count;
    uint64_t bytes;
    CHECK_EQ_INT(flac_frames(fd, &info, 0, &count, &bytes), f->total_samples);
    CHECK_EQ_INT(bytes, f->audio_end - f->audio_start);
    printf("  %s: %d frames, blocks %u, %u bits\n", name, count, f->max_block, f->bits);
    /* From the middle: about half, from a frame on. */
    uint64_t half = flac_frames(fd, &info, ms / 2, &count, &bytes);
    CHECK(half + 2 * f->max_block >= f->total_samples / 2 && half <= f->total_samples / 2 + 2 * f->max_block);
    close(fd);
}

static size_t load(const char* name, uint8_t* buf, size_t cap)
{
    int fd = open_data(name);
    size_t n = fd >= 0 ? file_pread(fd, buf, cap, 0) : 0;
    if(fd >= 0)
        close(fd);
    return n;
}

/* Frames of a FLAC file held in memory, or -1 when it is refused. */
static int frames_of(const uint8_t* d, size_t n, uint64_t* samples)
{
    struct audio_info info;
    int fd = open_bytes(d, n);
    if(fd < 0 || audio_probe_fd(fd, &info, NULL) != 0)
    {
        if(fd >= 0)
            close(fd);
        return -1;
    }
    static struct audio_reader r;
    struct audio_unit u;
    audio_reader_init(&r, fd, &info, 0);
    int count = 0;
    *samples = 0;
    while(audio_reader_next(&r, &u) == 1)
    {
        count++;
        *samples += u.samples;
    }
    close(fd);
    return count;
}

static void flac_damaged(void)
{
    static uint8_t orig[64 * 1024], d[80 * 1024];
    size_t n = load("s16.flac", orig, sizeof(orig));
    CHECK(n > 1000 && n < sizeof(orig));
    uint64_t samples, total;
    int frames = frames_of(orig, n, &total);
    CHECK(frames > 4);
    /* Where the frames start, by their headers. */
    struct audio_info info;
    int fd = open_bytes(orig, n);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    close(fd);
    size_t start = (size_t)info.u.flac.audio_start, third = 0;
    for(size_t i = start + 2, seen = 1; i + 16 < n && !third; i++)
    {
        uint32_t s;
        uint64_t num;
        if(flac_frame_header(orig + i, n - i, &info.u.flac, &s, &num) && num == seen && ++seen == 3)
            third = i;
    }
    CHECK(third > start);

    /* Bytes damaged inside a frame: still delimited by the next header. */
    memcpy(d, orig, n);
    for(size_t i = third + 40; i < third + 60; i++)
        d[i] ^= 0x5a;
    CHECK_EQ_INT(frames_of(d, n, &samples), frames);
    CHECK_EQ_INT(samples, total);

    /* A frame header damaged: that frame is lost into the one before. */
    memcpy(d, orig, n);
    d[third + 2] ^= 0x10;
    CHECK_EQ_INT(frames_of(d, n, &samples), frames - 1);

    /* Cut in the middle: the frames before, and the piece left. */
    CHECK(frames_of(orig, third + 100, &samples) >= 2);

    /* A leading ID3v2 tag (written by some tools): skipped; its title
       counts when the stream has none. */
    static const uint8_t id3[] = {'I', 'D', '3', 3, 0, 0, 0, 0, 0, 21, 'T', 'I', 'T', '2', 0, 0, 0, 5, 0, 0, 0,
                                  'T', 'a', 'g', 'g', 0, 0, 0, 0, 0, 0};
    memcpy(d, id3, sizeof(id3));
    memcpy(d + sizeof(id3), orig, n);
    CHECK_EQ_INT(frames_of(d, n + sizeof(id3), &samples), frames);
    struct audio_tags tags;
    fd = open_bytes(d, n + sizeof(id3));
    CHECK_EQ_INT(audio_probe_fd(fd, &info, &tags), 0);
    CHECK(!strcmp(tags.title, "Forest"));
    close(fd);

    /* Refused, as the coprocessor would: 8 kHz, 8 bits, blocks of 16384. */
    uint8_t* s = d + 8; /* STREAMINFO */
    memcpy(d, orig, n);
    s[10] = 0x01;
    s[11] = 0xf4;
    s[12] = (uint8_t)((s[12] & 0x0f) | 0x00);
    CHECK_EQ_INT(frames_of(d, n, &samples), -1);
    memcpy(d, orig, n);
    s[12] = (uint8_t)(s[12] & 0xfe);
    s[13] = (uint8_t)((s[13] & 0x0f) | 0x70);
    CHECK_EQ_INT(frames_of(d, n, &samples), -1);
    memcpy(d, orig, n);
    s[2] = 0x40;
    s[3] = 0x00;
    CHECK_EQ_INT(frames_of(d, n, &samples), -1);
    /* Not FLAC at all past the marker. */
    memcpy(d, "fLaC\x80\0\0\x02xx", 10);
    CHECK_EQ_INT(frames_of(d, 10, &samples), -1);
}

/* Every unit of an Ogg stream from ms on: their samples added up. Vorbis's
   units are windows of whole pages, taken whole here; the samples are
   told by the pages' positions, from 0 (or the first audio page's after a
   seek) to the last one's. */
static uint64_t ogg_units(int fd, const struct audio_info* info, uint64_t ms, int* count)
{
    static struct audio_reader r;
    struct audio_unit u;
    audio_reader_init(&r, fd, info, ms);
    uint64_t samples = 0;
    int64_t first = ms ? -1 : 0, last = 0;
    *count = 0;
    while(audio_reader_next(&r, &u) == 1)
    {
        ++*count;
        if(info->codec != AUDIO_VORBIS)
        {
            CHECK_EQ_INT(u.samples, opus_packet_samples(u.data, u.size));
            samples += u.samples;
            continue;
        }
        CHECK(u.size > 0 && u.size <= VORBIS_WINDOW);
        for(uint32_t at = 0; at < u.size;)
        {
            int64_t g;
            uint32_t len = ogg_page_at(u.data + at, u.size - at, &g);
            CHECK(len > 0);
            if(!len)
                break;
            if(g > 0 && first < 0)
                first = g;
            if(g > 0)
                last = g;
            at += len;
        }
    }
    return info->codec == AUDIO_VORBIS && first >= 0 && last > first ? (uint64_t)(last - first) : samples;
}

static uint32_t ogg_crc(const uint8_t* p, size_t n);

/* What a decoder reads from Ogg pages: their bodies end to end and where
   packets end in them, the breaks in the pages' numbering, and the pages
   whose position is watch. */
struct packets
{
    uint8_t body[192 * 1024];
    size_t len;
    uint32_t ends[2048];
    size_t count;
    uint32_t pages, last_seq, seq_breaks;
    int64_t watch;
    int watched;
    /* Per page: its position, whether it ends inside a packet, the
       packets ended up to it. */
    int64_t granule[512];
    uint8_t open_end[512];
    uint32_t ended[512];
};

/* Adds the pages of p (n bytes), each checked whole with its CRC, and
   VORBIS_WINDOW bytes at most when windowed. */
static void add_pages(struct packets* k, const uint8_t* p, size_t n, int windowed)
{
    static uint8_t page[OGG_MAX_PAGE];
    for(size_t at = 0; at < n;)
    {
        int64_t g;
        uint32_t len = ogg_page_at(p + at, (uint32_t)(n - at), &g);
        CHECK(len > 0);
        if(!len)
            return;
        if(windowed)
            CHECK(len <= VORBIS_WINDOW);
        memcpy(page, p + at, len);
        memset(page + 22, 0, 4);
        CHECK_EQ_INT(ogg_crc(page, len), le32(p + at + 22));
        uint32_t seq = le32(p + at + 18);
        if(k->pages && seq != k->last_seq + 1)
            k->seq_breaks++;
        k->last_seq = seq;
        k->pages++;
        k->watched += g == k->watch;
        const uint8_t* lacing = p + at + 27;
        size_t body = at + 27 + p[at + 26];
        for(unsigned i = 0; i < p[at + 26] && k->len + lacing[i] <= sizeof(k->body); i++)
        {
            memcpy(k->body + k->len, p + body, lacing[i]);
            k->len += lacing[i];
            body += lacing[i];
            if(lacing[i] < 255 && k->count < sizeof(k->ends) / sizeof(k->ends[0]))
                k->ends[k->count++] = (uint32_t)k->len;
        }
        if(k->pages <= 512)
        {
            k->granule[k->pages - 1] = g;
            k->open_end[k->pages - 1] = p[at + 26] && lacing[p[at + 26] - 1] == 255;
            k->ended[k->pages - 1] = (uint32_t)k->count;
        }
        at += len;
    }
}

/* What a window gives again: the pages after the first taken bytes come
   first, the same, in the next window (the decoder may have begun reading
   them, and it refuses another cut of a page it was given). */
struct offered
{
    uint8_t rest[VORBIS_WINDOW];
    uint32_t len;
};

static void offered_check(struct offered* o, const struct audio_unit* u, uint32_t taken)
{
    CHECK(u->size >= o->len && !memcmp(u->data, o->rest, o->len));
    o->len = u->size - taken;
    memcpy(o->rest, u->data + taken, o->len);
}

static void same_packets(const struct packets* a, const struct packets* b)
{
    CHECK_EQ_INT(a->len, b->len);
    CHECK_EQ_INT(a->count, b->count);
    CHECK(a->len == b->len && !memcmp(a->body, b->body, a->len));
    CHECK(a->count == b->count && !memcmp(a->ends, b->ends, a->count * sizeof(a->ends[0])));
}

/* Vorbis's windows as the decoder takes them: all of each, or only its
   first page (the rest given again), or nothing (that page skipped, or
   the stream ended when it holds the headers). What is taken, put end to
   end, is the stream's bytes. */
static void vorbis_windows(void)
{
    static uint8_t d[64 * 1024], got[64 * 1024];
    static struct audio_reader r;
    struct audio_info info;
    struct audio_unit u;
    size_t n = load("sine.ogg", d, sizeof(d));
    CHECK(n > 4096 && n < sizeof(d));
    int fd = open_bytes(d, n);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    size_t headers = (size_t)info.u.ogg.headers_end;
    /* libvorbis's blocks of 256 and 2048 samples, mode 0 short, mode 1 long. */
    CHECK_EQ_INT(info.u.ogg.block_log[0], 8);
    CHECK_EQ_INT(info.u.ogg.block_log[1], 11);
    CHECK_EQ_INT(info.u.ogg.mode_count, 2);
    CHECK_EQ_INT(info.u.ogg.long_modes, 2);

    /* Taken whole: the file from its first byte, both header pages in the
       first window. */
    size_t len = 0;
    int windows = 0;
    audio_reader_init(&r, fd, &info, 0);
    while(audio_reader_next(&r, &u) == 1 && len + u.size <= sizeof(got))
    {
        memcpy(got + len, u.data, u.size);
        len += u.size;
        windows++;
    }
    CHECK_EQ_INT(len, n);
    CHECK(!memcmp(got, d, n));
    CHECK_EQ_INT(windows, 1); /* 10 kB: one window */

    /* Only the first page of each taken: one window per page. */
    len = 0;
    int pages = 0;
    audio_reader_init(&r, fd, &info, 0);
    while(audio_reader_next(&r, &u) == 1 && len < sizeof(got))
    {
        int64_t g;
        uint32_t page = ogg_page_at(u.data, u.size, &g);
        CHECK(page > 0);
        memcpy(got + len, u.data, page);
        len += page;
        pages++;
        audio_reader_used(&r, page);
    }
    CHECK_EQ_INT(len, n);
    CHECK(!memcmp(got, d, n));
    CHECK_EQ_INT(pages, 16);

    /* The headers taken, then nothing of the first audio page: the next
       window starts at the page after it. */
    audio_reader_init(&r, fd, &info, 0);
    CHECK_EQ_INT(audio_reader_next(&r, &u), 1);
    audio_reader_used(&r, (uint32_t)headers);
    CHECK_EQ_INT(audio_reader_next(&r, &u), 1);
    int64_t g;
    uint32_t skipped = ogg_page_at(u.data, u.size, &g);
    CHECK(skipped > 0 && !memcmp(u.data, d + headers, u.size));
    audio_reader_used(&r, 0);
    CHECK_EQ_INT(audio_reader_next(&r, &u), 1);
    CHECK(!memcmp(u.data, d + headers + skipped, u.size));
    /* Nothing of the headers: nothing can be decoded. */
    audio_reader_init(&r, fd, &info, 0);
    CHECK_EQ_INT(audio_reader_next(&r, &u), 1);
    audio_reader_used(&r, 0);
    CHECK_EQ_INT(audio_reader_next(&r, &u), 0);

    /* From the middle: the header pages, then a page of the middle. */
    audio_reader_init(&r, fd, &info, 750);
    CHECK_EQ_INT(audio_reader_next(&r, &u), 1);
    CHECK(u.size > headers + 27 && !memcmp(u.data, d, headers) && !memcmp(u.data + headers, "OggS", 4));
    size_t at = 0;
    for(size_t i = headers; i + (u.size - headers) <= n && !at; i++)
        if(!memcmp(d + i, u.data + headers, u.size - headers))
            at = i;
    CHECK(at > headers + (n - headers) / 3 && at < headers + (n - headers) * 2 / 3);
    close(fd);

    /* A page longer than a window between the headers and the rest, its
       last segment ending a packet: cut into pages that fit, the packets
       the same, the pages numbered on, the position of the page on the
       piece that ends its packet. */
    static uint8_t big[128 * 1024];
    const unsigned segs = 200, tail = 100, big_body = (segs - 1) * 255u + tail;
    memcpy(big, d, headers);
    uint8_t* p = big + headers;
    memcpy(p, d + headers, 27); /* the first audio page's header, its fields kept */
    p[26] = (uint8_t)segs;
    memset(p + 27, 255, segs - 1);
    p[27 + segs - 1] = (uint8_t)tail;
    for(size_t i = 0; i < big_body; i++)
        p[27 + segs + i] = (uint8_t)(i * 7);
    memset(p + 22, 0, 4);
    uint32_t crc = ogg_crc(p, 27 + segs + big_body);
    memcpy(p + 22, &crc, 4);
    int64_t big_granule = (int64_t)le64(p + 6);
    size_t big_page = 27 + segs + big_body, rest = n - headers - skipped;
    memcpy(p + big_page, d + headers + skipped, rest);
    size_t total = headers + big_page + rest;
    static struct packets file, whole, one;
    memset(&file, 0, sizeof(file));
    file.watch = big_granule;
    add_pages(&file, big, total, 0);
    CHECK_EQ_INT(file.watched, 1);
    CHECK_EQ_INT(file.seq_breaks, 0);
    fd = open_bytes(big, total);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    /* Windows taken whole. */
    memset(&whole, 0, sizeof(whole));
    whole.watch = big_granule;
    windows = 0;
    audio_reader_init(&r, fd, &info, 0);
    while(audio_reader_next(&r, &u) == 1 && windows < 100)
    {
        CHECK(u.size <= VORBIS_WINDOW);
        add_pages(&whole, u.data, u.size, 1);
        windows++;
    }
    CHECK(windows >= 5);
    same_packets(&file, &whole);
    CHECK_EQ_INT(whole.seq_breaks, 0);
    CHECK(whole.pages > file.pages);
    CHECK_EQ_INT(whole.watched, 1); /* the big page's position, once */
    /* Only the first page of each window taken: the others given again
       as they were. */
    static struct offered offered;
    memset(&one, 0, sizeof(one));
    one.watch = big_granule;
    offered.len = 0;
    audio_reader_init(&r, fd, &info, 0);
    for(int i = 0; i < 200 && audio_reader_next(&r, &u) == 1; i++)
    {
        int64_t g;
        uint32_t page = ogg_page_at(u.data, u.size, &g);
        CHECK(page > 0);
        add_pages(&one, u.data, page, 1);
        offered_check(&offered, &u, page);
        audio_reader_used(&r, page);
    }
    same_packets(&file, &one);
    CHECK_EQ_INT(one.seq_breaks, 0);
    CHECK_EQ_INT(one.watched, 1);
    close(fd);

    /* A long page of 60 packets of 800 bytes, each long (mode 1) after a
       long one: 1024 samples. Cut between packets, each piece with the
       position of its last packet. */
    const unsigned packets = 60, packet = 800, per = 4; /* 255, 255, 255, 35 */
    const int64_t position = 100000;
    memcpy(big, d, headers);
    p = big + headers;
    memcpy(p, d + headers, 27);
    p[26] = (uint8_t)(packets * per);
    for(unsigned i = 0; i < packets; i++)
    {
        memset(p + 27 + i * per, 255, per - 1);
        p[27 + i * per + per - 1] = (uint8_t)(packet - 255 * (per - 1));
        uint8_t* body = p + 27 + packets * per + i * packet;
        memset(body, 0x5a, packet);
        body[0] = 0x0e; /* audio, mode 1, long windows before and after */
    }
    for(int i = 0; i < 8; i++)
        p[6 + i] = (uint8_t)((uint64_t)position >> (8 * i));
    size_t long_page = 27 + packets * per + packets * packet;
    memset(p + 22, 0, 4);
    crc = ogg_crc(p, long_page);
    memcpy(p + 22, &crc, 4);
    memcpy(p + long_page, d + headers + skipped, rest);
    total = headers + long_page + rest;
    memset(&file, 0, sizeof(file));
    add_pages(&file, big, total, 0);
    fd = open_bytes(big, total);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    for(int mode = 0; mode < 2; mode++)
    {
        struct packets* got_pages = mode ? &one : &whole;
        memset(got_pages, 0, sizeof(*got_pages));
        offered.len = 0;
        audio_reader_init(&r, fd, &info, 0);
        for(int i = 0; i < 200 && audio_reader_next(&r, &u) == 1; i++)
        {
            int64_t g;
            uint32_t page = mode ? ogg_page_at(u.data, u.size, &g) : u.size;
            add_pages(got_pages, u.data, page, 1);
            offered_check(&offered, &u, page);
            if(mode)
                audio_reader_used(&r, page);
        }
        same_packets(&file, got_pages);
        CHECK_EQ_INT(got_pages->seq_breaks, 0);
        int pieces = 0;
        for(uint32_t i = 0; i < got_pages->pages && i < 512; i++)
        {
            CHECK(!got_pages->open_end[i]);
            uint32_t ended = got_pages->ended[i];
            if(ended <= 3 || ended > 3 + packets)
                continue; /* the headers, or the pages after */
            pieces++;
            CHECK_EQ_INT(got_pages->granule[i], position - 1024 * (int64_t)(3 + packets - ended));
        }
        CHECK(pieces >= 4);
    }
    close(fd);

    /* After a seek to the long page (a page of audio before it): the
       headers taken alone, as the console's decoder does, then the long
       page's pieces, each given again the same while not taken. */
    static uint8_t seekable[96 * 1024];
    int64_t first_g;
    CHECK_EQ_INT(ogg_page_at(d + headers, (uint32_t)skipped, &first_g), skipped);
    CHECK(first_g > 0);
    memcpy(seekable, big, headers);
    memcpy(seekable + headers, d + headers, skipped);
    memcpy(seekable + headers + skipped, big + headers, long_page);
    fd = open_bytes(seekable, headers + skipped + long_page);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    audio_reader_init(&r, fd, &info, (uint64_t)(first_g + 1000) * 1000 / info.sample_rate);
    CHECK(r.start_ms > 0);
    offered.len = 0;
    CHECK_EQ_INT(audio_reader_next(&r, &u), 1);
    CHECK(u.size >= headers && !memcmp(u.data, big, headers));
    offered_check(&offered, &u, (uint32_t)headers);
    audio_reader_used(&r, (uint32_t)headers);
    int long_pieces = 0;
    for(int i = 0; i < 200 && audio_reader_next(&r, &u) == 1; i++)
    {
        int64_t g;
        uint32_t page = ogg_page_at(u.data, u.size, &g);
        CHECK(page > 27);
        long_pieces += page > 27 && u.data[27 + u.data[26]] == 0x0e;
        offered_check(&offered, &u, page);
        audio_reader_used(&r, page);
    }
    CHECK(long_pieces >= 4);
    close(fd);
}

static void ogg_file(const char* name, uint8_t codec, uint32_t rate, const char* title)
{
    int fd = open_data(name);
    struct audio_info info;
    struct audio_tags tags;
    CHECK_EQ_INT(audio_probe_fd(fd, &info, &tags), 0);
    CHECK_EQ_INT(info.codec, codec);
    CHECK_EQ_INT(info.sample_rate, rate);
    CHECK_EQ_INT(info.channels, 2);
    CHECK_EQ_INT(info.duration_ms, 1500);
    CHECK(!strcmp(tags.title, title));
    CHECK(!strcmp(tags.artist, "BackSound"));
    int count;
    uint64_t total = info.u.ogg.total_samples, all = ogg_units(fd, &info, 0, &count);
    printf("  %s: %d units, %llu samples of %llu, pre-skip %u\n", name, count, (unsigned long long)all,
           (unsigned long long)total, info.u.ogg.pre_skip);
    /* Vorbis: the pages' positions add up to the stream; Opus: the packets
       hold the pre-skip and a last packet's padding besides. */
    if(codec == AUDIO_VORBIS)
        CHECK_EQ_INT(all, total);
    else
        CHECK(all >= total && all <= total + info.u.ogg.pre_skip + OPUS_MAX_SAMPLES);
    uint64_t half = ogg_units(fd, &info, 750, &count);
    CHECK(half > total * 3 / 10 && half < total * 7 / 10);
    close(fd);
}

static void opus_toc(void)
{
    static const uint8_t celt20[] = {0xf8}, silk10x2[] = {0x01}, celt25x48[] = {0x83, 48}, celt25x49[] = {0x83, 49},
                         hybrid20[] = {0x68};
    CHECK_EQ_INT(opus_packet_samples(celt20, 1), 960);
    CHECK_EQ_INT(opus_packet_samples(silk10x2, 1), 960);
    CHECK_EQ_INT(opus_packet_samples(celt25x48, 2), 5760);
    CHECK_EQ_INT(opus_packet_samples(celt25x49, 2), 0);
    CHECK_EQ_INT(opus_packet_samples(celt25x48, 1), 0);
    CHECK_EQ_INT(opus_packet_samples(hybrid20, 1), 960);
    CHECK_EQ_INT(opus_packet_samples(celt20, 0), 0);
}

static void ogg_damaged(void)
{
    static uint8_t d[64 * 1024];
    size_t n = load("sine.opus", d, sizeof(d));
    CHECK(n > 4096 && n < sizeof(d));
    int fd = open_bytes(d, n);
    struct audio_info info;
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    int count;
    ogg_units(fd, &info, 0, &count);
    close(fd);
    int full = count;
    /* A byte damaged in an audio page: that page's packets are lost. */
    d[n / 2] ^= 0x40;
    fd = open_bytes(d, n);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    ogg_units(fd, &info, 0, &count);
    CHECK(count > 0 && count < full);
    close(fd);
    /* Cut in the middle: what came before. */
    fd = open_bytes(d, n / 3);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    ogg_units(fd, &info, 0, &count);
    CHECK(count > 0 && count < full);
    close(fd);
    /* The first page damaged: not taken. */
    d[n / 2] ^= 0x40;
    d[40] ^= 1;
    fd = open_bytes(d, n);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), -1);
    close(fd);
}

/* Every AAC unit from ms on: an ADTS frame whose header says its size. */
static int aac_units(int fd, const struct audio_info* info, uint64_t ms)
{
    static struct audio_reader r;
    struct audio_unit u;
    audio_reader_init(&r, fd, info, ms);
    int count = 0;
    while(audio_reader_next(&r, &u) == 1)
    {
        struct adts_header h;
        CHECK(adts_parse_header(u.data, u.size, &h));
        CHECK_EQ_INT(h.bytes, u.size);
        CHECK_EQ_INT(u.samples, 1024);
        count++;
    }
    return count;
}

static void aac_file(const char* name, uint8_t codec, uint32_t rate, const char* title, const char* album)
{
    int fd = open_data(name);
    struct audio_info info;
    struct audio_tags tags;
    CHECK_EQ_INT(audio_probe_fd(fd, &info, &tags), 0);
    CHECK_EQ_INT(info.codec, codec);
    CHECK_EQ_INT(info.sample_rate, rate);
    CHECK_EQ_INT(info.channels, 2);
    CHECK(info.duration_ms >= 1450 && info.duration_ms <= 1600);
    CHECK(!strcmp(tags.title, title));
    CHECK(!strcmp(tags.album, album));
    int all = aac_units(fd, &info, 0), half = aac_units(fd, &info, 750);
    printf("  %s: %d frames, %llu ms, from the middle %d\n", name, all, (unsigned long long)info.duration_ms, half);
    CHECK(all * 1024 >= (int)(rate * 3 / 2) && all * 1024 <= (int)(rate * 3 / 2) + 4 * 1024);
    if(codec == AUDIO_AAC_MP4)
        CHECK_EQ_INT(all, info.u.mp4.samples);
    CHECK(half > all * 4 / 10 && half < all * 6 / 10);
    close(fd);
}

static void aac_damaged(void)
{
    static uint8_t d[64 * 1024];
    size_t n = load("sine.aac", d, sizeof(d));
    CHECK(n > 4096 && n < sizeof(d));
    int fd = open_bytes(d, n);
    struct audio_info info;
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    int full = aac_units(fd, &info, 0);
    close(fd);
    /* A frame's header damaged: that frame lost, the next ones found. */
    for(size_t i = n / 2; i + 2 < n; i++)
        if(d[i] == 0xff && (d[i + 1] & 0xf6) == 0xf0)
        {
            d[i + 1] = 0x00;
            break;
        }
    fd = open_bytes(d, n);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    int count = aac_units(fd, &info, 0);
    CHECK(count < full && count >= full - 2);
    close(fd);

    /* MP4 cut before its moov (written last): not taken. */
    n = load("sine.m4a", d, sizeof(d));
    CHECK(n > 4096 && n < sizeof(d));
    fd = open_bytes(d, n / 2);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), -1);
    close(fd);
    /* A sample table claiming more entries than its box holds: refused. */
    for(size_t i = 0; i + 16 < n; i++)
        if(!memcmp(d + i, "stsz", 4))
        {
            d[i + 12] = 0x7f;
            break;
        }
    fd = open_bytes(d, n);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), -1);
    close(fd);
}

/* MP2: Layer II headers, and a file of them, also told apart from MP3. */
static void mp2(void)
{
    static const uint8_t l2[4] = {0xff, 0xfd, 0xa0, 0x04}, l2_25[4] = {0xff, 0xe5, 0xa0, 0x04};
    struct mp3_header h;
    CHECK(mp3_parse_header(l2, &h));
    CHECK_EQ_INT(h.layer, 2);
    CHECK_EQ_INT(h.bitrate, 192);
    CHECK_EQ_INT(h.bytes, 626);
    CHECK_EQ_INT(h.samples, 1152);
    CHECK(!mp3_parse_header(l2_25, &h));

    int fd = open_data("sine.mp2");
    struct audio_info info;
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    CHECK_EQ_INT(info.codec, AUDIO_MP2);
    CHECK_EQ_INT(info.sample_rate, 44100);
    CHECK_EQ_INT(info.channels, 2);
    CHECK_EQ_INT(info.bitrate_kbps, 192);
    CHECK(info.duration_ms >= 1500 && info.duration_ms <= 1530);
    static struct audio_reader r;
    struct audio_unit u;
    int count = 0;
    audio_reader_init(&r, fd, &info, 0);
    while(audio_reader_next(&r, &u) == 1)
    {
        CHECK(mp3_parse_header(u.data, &h) && h.layer == 2 && h.bytes == u.size);
        count++;
    }
    CHECK(count >= 58 && count <= 59);
    close(fd);
    /* An MP3 stays MP3. */
    fd = open_data("cbr44.mp3");
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    CHECK_EQ_INT(info.codec, AUDIO_MP3);
    close(fd);
}

/* Where a reader placed at 750 ms says it starts: at or before it, within
   a unit (a FLAC block, an Ogg page of 100 ms, an AAC frame, a sample),
   and what is left to read from there is the rest of the file. */
static void seek_places(void)
{
    static const struct
    {
        const char* name;
        uint64_t within_ms;
    } files[] = {{"s16.wav", 1}, {"s16.flac", 105}, {"sine.ogg", 120}, {"sine.opus", 120}, {"sine.m4a", 22}};
    static struct audio_reader r;
    for(size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
    {
        int fd = open_data(files[i].name);
        struct audio_info info;
        CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
        audio_reader_init(&r, fd, &info, 750);
        uint64_t start = r.start_ms;
        printf("  %s: placed at 750 ms, starts at %llu ms\n", files[i].name, (unsigned long long)start);
        CHECK(start <= 750 && start + files[i].within_ms >= 750);
        if(info.codec == AUDIO_FLAC || info.codec == AUDIO_PCM)
        {
            /* Their units say their samples: the rest of the file. */
            struct audio_unit u;
            uint64_t samples = 0;
            while(audio_reader_next(&r, &u) == 1)
                samples += u.samples;
            uint64_t left_ms = samples * 1000 / info.sample_rate;
            CHECK(left_ms + start + 1 >= info.duration_ms && left_ms + start <= info.duration_ms + 1);
        }
        /* At the start: 0. */
        audio_reader_init(&r, fd, &info, 0);
        CHECK_EQ_INT(r.start_ms, 0);
        close(fd);
    }
}

/* Rates the player does not convert are refused, whatever the format. */
static void rates(void)
{
    static uint8_t body[1024], file[2048], pcm[400];
    struct audio_info info;
    static const struct
    {
        uint32_t rate;
        int rc;
    } cases[] = {{44101, -1}, {47999, -1}, {11025, 0}, {64000, 0}, {192000, 0}};
    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        size_t n = fmt16(body, 1, 2, cases[i].rate, 16);
        n += chunk(body + n, "data", pcm, sizeof(pcm), sizeof(pcm));
        CHECK_EQ_INT(probe_bytes(file, riff(file, body, n), &info, NULL), cases[i].rc);
    }
    /* ADTS: 7.35 kHz (index 12) and frames past the coprocessor's input
       are refused. */
    uint8_t h[ADTS_HEADER];
    struct adts_header a;
    adts_make_header(h, 12, 2, 100);
    CHECK(!adts_parse_header(h, sizeof(h), &a));
    adts_make_header(h, 11, 2, 100);
    CHECK(adts_parse_header(h, sizeof(h), &a) && a.sample_rate == 8000);
    adts_make_header(h, 3, 2, ADTS_MAX_FRAME - ADTS_HEADER);
    CHECK(adts_parse_header(h, sizeof(h), &a) && a.bytes == ADTS_MAX_FRAME);
    adts_make_header(h, 3, 2, ADTS_MAX_FRAME - ADTS_HEADER + 1);
    CHECK(!adts_parse_header(h, sizeof(h), &a));
}

/* MPEG: a frame of another rate in the stream is skipped, so that the
   decoder and the converter keep the stream's. */
static void mpeg_rate(void)
{
    static uint8_t d[64 * 1024];
    size_t n = load("cbr44.mp3", d, sizeof(d));
    CHECK(n > 10000 && n < sizeof(d));
    int fd = open_bytes(d, n);
    struct audio_info info;
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    close(fd);
    /* The tenth frame told 48 kHz. */
    size_t at = (size_t)info.u.mpeg.audio_start;
    struct mp3_header h;
    for(int i = 0; i < 10 && mp3_parse_header(d + at, &h); i++)
        at += h.bytes;
    CHECK(mp3_parse_header(d + at, &h) && h.sample_rate == 44100);
    d[at + 2] = (uint8_t)((d[at + 2] & 0xf3) | 0x04);
    CHECK(mp3_parse_header(d + at, &h) && h.sample_rate == 48000);
    fd = open_bytes(d, n);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    static struct audio_reader r;
    struct audio_unit u;
    audio_reader_init(&r, fd, &info, 0);
    int count = 0, other = 0;
    while(audio_reader_next(&r, &u) == 1)
    {
        count++;
        other += u.sample_rate != 44100;
    }
    CHECK_EQ_INT(other, 0);
    CHECK(count > 100);
    close(fd);
}

/* ADTS: frames found again past a long run of bytes that are not one,
   0xff among them; the frame before it, which no header follows, is
   lost. */
static void aac_resync(void)
{
    static uint8_t orig[64 * 1024], d[128 * 1024];
    size_t n = load("sine.aac", orig, sizeof(orig));
    CHECK(n > 4096 && n < sizeof(orig));
    int fd = open_bytes(orig, n);
    struct audio_info info;
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    int full = aac_units(fd, &info, 0);
    close(fd);
    size_t at = (size_t)info.u.adts.audio_start;
    struct adts_header h;
    for(int i = 0; i < 10 && adts_parse_header(orig + at, n - at, &h); i++)
        at += h.bytes;
    const size_t junk = 40000;
    memcpy(d, orig, at);
    for(size_t i = 0; i < junk; i++)
        d[at + i] = i % 2 ? 0x00 : 0xff;
    memcpy(d + at + junk, orig + at, n - at);
    fd = open_bytes(d, n + junk);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    CHECK_EQ_INT(aac_units(fd, &info, 0), full - 1);
    close(fd);
}

/* MP4 files built box by box, for tables no encoder writes. */
struct mp4_build
{
    uint8_t* p;
    size_t n;
    size_t open[8];
    int depth;
};

static void mb_u32(struct mp4_build* b, uint32_t v)
{
    b->p[b->n] = (uint8_t)(v >> 24);
    b->p[b->n + 1] = (uint8_t)(v >> 16);
    b->p[b->n + 2] = (uint8_t)(v >> 8);
    b->p[b->n + 3] = (uint8_t)v;
    b->n += 4;
}

static void mb_put(struct mp4_build* b, const void* d, size_t n)
{
    memcpy(b->p + b->n, d, n);
    b->n += n;
}

static void mb_open(struct mp4_build* b, const char* type)
{
    b->open[b->depth++] = b->n;
    mb_u32(b, 0);
    mb_put(b, type, 4);
}

static void mb_close(struct mp4_build* b)
{
    size_t at = b->open[--b->depth], end = b->n;
    b->n = at;
    mb_u32(b, (uint32_t)(end - at));
    b->n = end;
}

/* One AAC-LC track, 48 kHz stereo: samples of constant bytes, or of sizes
   when constant is 0, in one chunk at the start of mdat (data zero bytes),
   runs entries in stsc, and mdhd of version 1 saying duration at 48000
   units a second. */
static size_t make_mp4(uint8_t* p, uint32_t constant, uint32_t samples, const uint32_t* sizes, size_t data,
                       uint32_t runs, uint64_t duration)
{
    static const uint8_t entry[28] = {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0,
                                      0, 0, 0, 2, 0, 16, 0, 0, 0, 0, 0xbb, 0x80, 0, 0};
    /* ES, decoder config (MPEG-4 audio), AudioSpecificConfig: LC, 48 kHz,
       2 channels. */
    static const uint8_t esds[] = {0x03, 0x16, 0, 1, 0, 0x04, 0x11, 0x40, 0x15, 0,    0,    0,
                                   0,    0,    0, 0, 0, 0,    0,    0,    0x05, 0x02, 0x11, 0x90};
    struct mp4_build b = {p, 0, {0}, 0};
    mb_open(&b, "ftyp");
    mb_put(&b, "M4A \0\0\0\0M4A ", 12);
    mb_close(&b);
    mb_open(&b, "mdat");
    memset(p + b.n, 0, data);
    b.n += data;
    mb_close(&b);
    mb_open(&b, "moov");
    mb_open(&b, "trak");
    mb_open(&b, "mdia");
    mb_open(&b, "hdlr");
    mb_u32(&b, 0);
    mb_u32(&b, 0);
    mb_put(&b, "soun", 4);
    for(int i = 0; i < 3; i++)
        mb_u32(&b, 0);
    mb_close(&b);
    mb_open(&b, "mdhd");
    mb_u32(&b, 1u << 24);
    for(int i = 0; i < 4; i++)
        mb_u32(&b, 0);
    mb_u32(&b, 48000);
    mb_u32(&b, (uint32_t)(duration >> 32));
    mb_u32(&b, (uint32_t)duration);
    mb_u32(&b, 0);
    mb_close(&b);
    mb_open(&b, "minf");
    mb_open(&b, "stbl");
    mb_open(&b, "stsd");
    mb_u32(&b, 0);
    mb_u32(&b, 1);
    mb_open(&b, "mp4a");
    mb_put(&b, entry, sizeof(entry));
    mb_open(&b, "esds");
    mb_u32(&b, 0);
    mb_put(&b, esds, sizeof(esds));
    mb_close(&b);
    mb_close(&b);
    mb_close(&b);
    mb_open(&b, "stsz");
    mb_u32(&b, 0);
    mb_u32(&b, constant);
    mb_u32(&b, samples);
    for(uint32_t i = 0; !constant && i < samples; i++)
        mb_u32(&b, sizes[i]);
    mb_close(&b);
    mb_open(&b, "stco");
    mb_u32(&b, 0);
    mb_u32(&b, 1);
    mb_u32(&b, 28); /* past ftyp and mdat's header */
    mb_close(&b);
    mb_open(&b, "stsc");
    mb_u32(&b, 0);
    mb_u32(&b, runs);
    for(uint32_t i = 0; i < runs; i++)
    {
        mb_u32(&b, 1);
        mb_u32(&b, samples);
        mb_u32(&b, 1);
    }
    for(int i = 0; i < 6; i++) /* stsc, stbl, minf, mdia, trak, moov */
        mb_close(&b);
    return b.n;
}

/* Units of an MP4 file in memory, or -1 when it is refused. */
static int mp4_units(const uint8_t* d, size_t n, uint64_t* duration_ms)
{
    struct audio_info info;
    int fd = open_bytes(d, n);
    if(fd < 0 || audio_probe_fd(fd, &info, NULL) != 0)
    {
        if(fd >= 0)
            close(fd);
        return -1;
    }
    CHECK_EQ_INT(info.codec, AUDIO_AAC_MP4);
    *duration_ms = info.duration_ms;
    int count = aac_units(fd, &info, 0);
    close(fd);
    return count;
}

static void mp4_limits(void)
{
    const uint32_t many_runs = (1u << 20) + 1, skipped = 5000;
    uint8_t* d = malloc(12ull * many_runs + 64 * 1024);
    uint32_t* sizes = calloc(skipped + 1, sizeof(uint32_t));
    uint64_t ms;
    CHECK(d && sizes);
    if(!d || !sizes)
        return;
    /* As built, three samples of 10 bytes. */
    for(int i = 0; i < 3; i++)
        sizes[i] = 10;
    CHECK_EQ_INT(mp4_units(d, make_mp4(d, 0, 3, sizes, 30, 1, 3 * 1024), &ms), 3);
    CHECK_EQ_INT(ms, 64);
    /* mdhd's duration past 2^40 units: told by the samples instead. */
    CHECK_EQ_INT(mp4_units(d, make_mp4(d, 0, 3, sizes, 30, 1, 1ull << 41), &ms), 3);
    CHECK_EQ_INT(ms, 64);
    /* One size for all: larger than a frame, or more than the file. */
    CHECK_EQ_INT(mp4_units(d, make_mp4(d, MP4_MAX_SAMPLE + 1, 1, NULL, 0x2000, 1, 1024), &ms), -1);
    CHECK_EQ_INT(mp4_units(d, make_mp4(d, 0x1000, 1000, NULL, 0x1000, 1, 1024), &ms), -1);
    CHECK_EQ_INT(mp4_units(d, make_mp4(d, 0x1000, 2, NULL, 0x2000, 1, 2048), &ms), 2);
    /* More stsc entries than a seek should walk. */
    CHECK_EQ_INT(mp4_units(d, make_mp4(d, 0, 3, sizes, 30, many_runs, 3 * 1024), &ms), -1);
    /* Thousands of empty samples in a row end the file; a hundred are
       passed over. */
    memset(sizes, 0, sizeof(uint32_t) * (skipped + 1));
    sizes[skipped] = 10;
    CHECK_EQ_INT(mp4_units(d, make_mp4(d, 0, skipped + 1, sizes, 10, 1, 1024), &ms), 0);
    sizes[100] = 10;
    CHECK_EQ_INT(mp4_units(d, make_mp4(d, 0, 101, sizes, 10, 1, 1024), &ms), 1);
    free(sizes);
    free(d);
}

/* The CRC of an Ogg page, for pages changed by the tests. */
static uint32_t ogg_crc(const uint8_t* p, size_t n)
{
    uint32_t c = 0;
    for(size_t i = 0; i < n; i++)
    {
        c ^= (uint32_t)p[i] << 24;
        for(int b = 0; b < 8; b++)
            c = c & 0x80000000u ? c << 1 ^ 0x04c11db7u : c << 1;
    }
    return c;
}

static void ogg_limits(void)
{
    static uint8_t orig[64 * 1024], d[512 * 1024];
    size_t n = load("sine.opus", orig, sizeof(orig));
    CHECK(n > 4096 && n < sizeof(orig));
    struct audio_info info;
    int count, full;
    int fd = open_bytes(orig, n);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    ogg_units(fd, &info, 0, &full);
    close(fd);

    /* The last page's position past 2^43 samples: the duration is not
       known. */
    memcpy(d, orig, n);
    size_t last = n - 27;
    while(last && memcmp(d + last, "OggS", 4))
        last--;
    for(int i = 0; i < 8; i++)
        d[last + 6 + i] = i == 6 ? 0x10 : 0;
    memset(d + last + 22, 0, 4);
    uint32_t crc = ogg_crc(d + last, n - last);
    memcpy(d + last + 22, &crc, 4);
    fd = open_bytes(d, n);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    CHECK_EQ_INT(info.duration_ms, 0);
    ogg_units(fd, &info, 0, &count);
    CHECK_EQ_INT(count, full);
    close(fd);

    /* False pages, each claiming 64 kB, over 400 kB in the middle: the
       search gives up after its budget instead of checking them all, and
       the stream ends there (checked all, the pages after would be
       found). */
    size_t mid = n / 2, junk = 400 * 1024;
    memcpy(d, orig, mid);
    for(size_t i = 0; i < junk; i += 300)
    {
        memset(d + mid + i, 0xff, 300);
        memcpy(d + mid + i, "OggS\0\0", 6);
    }
    memcpy(d + mid + junk, orig + mid, n - mid);
    fd = open_bytes(d, n + junk);
    CHECK_EQ_INT(audio_probe_fd(fd, &info, NULL), 0);
    ogg_units(fd, &info, 0, &count);
    CHECK(count > 0 && count < full * 3 / 4);
    close(fd);
}

int main(int argc, char** argv)
{
    g_data = argc > 1 ? argv[1] : "tests/data";
    rates();
    seek_places();
    mpeg_rate();
    aac_resync();
    mp4_limits();
    ogg_limits();
    mp2();
    aac_file("sine.aac", AUDIO_AAC, 44100, "Sea", "");
    aac_file("sine.m4a", AUDIO_AAC_MP4, 48000, "Snow", "Tests");
    aac_damaged();
    opus_toc();
    ogg_file("sine.ogg", AUDIO_VORBIS, 44100, "Rain");
    vorbis_windows();
    ogg_file("sine.opus", AUDIO_OPUS, 48000, "Wind");
    ogg_damaged();
    names();
    texts();
    wav_files();
    damaged();
    flac_file("s16.flac", 44100, 1500, "Forest");
    flac_file("s24.flac", 96000, 500, "");
    flac_damaged();
    return check_report("test_audio");
}
