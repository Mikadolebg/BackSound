/* MPEG audio parsing: headers, tags, Xing/VBRI, probing and the frame
   reader, against the vectors of tests/data (made by
   tools/make_test_audio.py, measured by ffprobe in manifest.txt) and
   against hand-made and random inputs.

   usage: test_mp3 DATA_DIR */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "check.h"
#include "mp3.h"

/* ffprobe drops the encoder delay and padding (about one frame), which
   the frame count includes. */
#define DURATION_TOLERANCE_MS 80

static const char* g_dir;

static void test_headers(void)
{
    struct mp3_header h;
    /* MPEG-1 Layer III, 128 kbit/s, 44.1 kHz, no padding, stereo. */
    const uint8_t a[4] = {0xff, 0xfb, 0x90, 0x64};
    CHECK(mp3_parse_header(a, &h));
    CHECK_EQ_INT(h.version, 10);
    CHECK_EQ_INT(h.bitrate, 128);
    CHECK_EQ_INT(h.sample_rate, 44100);
    CHECK_EQ_INT(h.channels, 2);
    CHECK_EQ_INT(h.bytes, 417);
    CHECK_EQ_INT(h.samples, 1152);
    CHECK_EQ_INT(h.side_info, 32);
    CHECK_EQ_INT(h.crc, 0);
    /* Same with padding, mono, CRC present. */
    const uint8_t b[4] = {0xff, 0xfa, 0x92, 0xc4};
    CHECK(mp3_parse_header(b, &h));
    CHECK_EQ_INT(h.bytes, 418);
    CHECK_EQ_INT(h.channels, 1);
    CHECK_EQ_INT(h.side_info, 17);
    CHECK_EQ_INT(h.crc, 1);
    /* MPEG-2, 64 kbit/s, 22.05 kHz, mono: 72000 * 64 / 22050 = 208. */
    const uint8_t c[4] = {0xff, 0xf3, 0x80, 0xc4};
    CHECK(mp3_parse_header(c, &h));
    CHECK_EQ_INT(h.version, 20);
    CHECK_EQ_INT(h.sample_rate, 22050);
    CHECK_EQ_INT(h.bytes, 208);
    CHECK_EQ_INT(h.samples, 576);
    CHECK_EQ_INT(h.side_info, 9);
    /* MPEG-2.5 at 8 kHz, 160 kbit/s, padded: the largest frame. */
    const uint8_t d[4] = {0xff, 0xe3, 0xea, 0x04};
    CHECK(mp3_parse_header(d, &h));
    CHECK_EQ_INT(h.version, 25);
    CHECK_EQ_INT(h.sample_rate, 8000);
    CHECK_EQ_INT(h.bytes, MP3_MAX_FRAME);
    /* Refused: Layer I, free format, bad bitrate, reserved rate, reserved
       version, reserved emphasis, no sync. */
    const uint8_t bad[][4] = {{0xff, 0xff, 0x90, 0x64}, {0xff, 0xfb, 0x00, 0x64}, {0xff, 0xfb, 0xf0, 0x64},
                              {0xff, 0xfb, 0x9c, 0x64}, {0xff, 0xeb, 0x90, 0x64}, {0xff, 0xfb, 0x90, 0x66},
                              {0xfe, 0xfb, 0x90, 0x64}};
    for(size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        CHECK(!mp3_parse_header(bad[i], &h));
}

static size_t put_syncsafe(uint8_t* p, uint32_t v)
{
    p[0] = (v >> 21) & 0x7f;
    p[1] = (v >> 14) & 0x7f;
    p[2] = (v >> 7) & 0x7f;
    p[3] = v & 0x7f;
    return 4;
}

static size_t put_be32(uint8_t* p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
    return 4;
}

/* An ID3v2.major frame. */
static size_t put_frame(uint8_t* p, int major, const char* id, unsigned flags, const uint8_t* data, size_t n)
{
    size_t k = 0;
    memcpy(p, id, 4);
    k += 4;
    k += major == 4 ? put_syncsafe(p + k, (uint32_t)n) : put_be32(p + k, (uint32_t)n);
    p[k++] = (uint8_t)(flags >> 8);
    p[k++] = (uint8_t)flags;
    memcpy(p + k, data, n);
    return k + n;
}

static size_t put_tag(uint8_t* tag, int major, unsigned flags, const uint8_t* body, size_t n)
{
    memcpy(tag, "ID3", 3);
    tag[3] = (uint8_t)major;
    tag[4] = 0;
    tag[5] = (uint8_t)flags;
    put_syncsafe(tag + 6, (uint32_t)n);
    memcpy(tag + 10, body, n);
    return 10 + n;
}

static void test_id3v2(void)
{
    uint8_t body[512], tag[600];
    struct audio_tags t;

    /* v2.3: Latin-1 title, UTF-16 (BOM, little endian) artist with a
       character outside the BMP, an unknown frame, then padding. */
    size_t n = 0;
    const uint8_t title[] = {0, 'C', 'a', 'f', 0xe9};
    const uint8_t artist[] = {1, 0xff, 0xfe, 'A', 0, 0x3c, 0xd8, 0xb5, 0xdf, 0, 0}; /* U+1F3B5: D83C DFB5 */
    n += put_frame(body + n, 3, "TXXX", 0, (const uint8_t*)"\0x\0y", 4);
    n += put_frame(body + n, 3, "TIT2", 0, title, sizeof(title));
    n += put_frame(body + n, 3, "TPE1", 0, artist, sizeof(artist));
    memset(body + n, 0, 20);
    n += 20;
    size_t len = put_tag(tag, 3, 0, body, n);
    CHECK_EQ_INT(mp3_id3v2_size(tag, len), len);
    memset(&t, 0, sizeof(t));
    mp3_parse_id3v2(tag, len, &t);
    CHECK(!strcmp(t.title, "Caf\xc3\xa9"));
    CHECK(!strcmp(t.artist, "A\xf0\x9f\x8e\xb5"));
    CHECK(!t.album[0]);

    /* The same tag cut in the middle of the artist frame: the title only,
       no read past the bytes given. */
    memset(&t, 0, sizeof(t));
    mp3_parse_id3v2(tag, 10 + 14 + 15 + 6, &t);
    CHECK(!strcmp(t.title, "Caf\xc3\xa9"));
    CHECK(!t.artist[0]);

    /* v2.4: UTF-8 album with a data length indicator; UTF-16BE title. */
    n = 0;
    const uint8_t album[] = {0, 0, 0, 8, 3, 'N', 'o', 'e', 0xcc, 0x88, 'l', 0};
    const uint8_t title_be[] = {2, 0x30, 0x42, 0x30, 0x44};
    n += put_frame(body + n, 4, "TALB", 0x0001, album, sizeof(album));
    n += put_frame(body + n, 4, "TIT2", 0, title_be, sizeof(title_be));
    len = put_tag(tag, 4, 0, body, n);
    memset(&t, 0, sizeof(t));
    mp3_parse_id3v2(tag, len, &t);
    CHECK(!strcmp(t.album, "Noe\xcc\x88l"));
    CHECK(!strcmp(t.title, "\xe3\x81\x82\xe3\x81\x84"));

    /* v2.3 with the whole tag unsynchronised: the frame (size 4, before
       unsynchronisation) is followed by the 0x00 the writer inserts after
       each 0xFF. */
    const uint8_t raw[] = {0, 'y', 0xff, 'z'};
    n = put_frame(body, 3, "TIT2", 0, raw, sizeof(raw)); /* 10-byte header, then 0 y FF z */
    body[13] = 0x00;
    body[14] = 'z';
    n = 15;
    len = put_tag(tag, 3, 0x80, body, n);
    memset(&t, 0, sizeof(t));
    mp3_parse_id3v2(tag, len, &t);
    CHECK(!strcmp(t.title, "y\xc3\xbfz"));

    /* v2.2: three-letter frames. */
    n = 0;
    const char* v22 = "TT2\0\0\x04\0Old";
    memcpy(body, v22, 10);
    n = 10;
    len = put_tag(tag, 2, 0, body, n);
    memset(&t, 0, sizeof(t));
    mp3_parse_id3v2(tag, len, &t);
    CHECK(!strcmp(t.title, "Old"));

    /* Encrypted (v2.3 flag 0x40) and compressed frames are skipped. */
    n = 0;
    n += put_frame(body + n, 3, "TIT2", 0x0040, title, sizeof(title));
    len = put_tag(tag, 3, 0, body, n);
    memset(&t, 0, sizeof(t));
    mp3_parse_id3v2(tag, len, &t);
    CHECK(!t.title[0]);

    /* A frame size past the end stops the walk. */
    n = put_frame(body, 3, "TIT2", 0, title, sizeof(title));
    body[7] = 0x7f;
    len = put_tag(tag, 3, 0, body, n);
    memset(&t, 0, sizeof(t));
    mp3_parse_id3v2(tag, len, &t);
    CHECK(!t.title[0]);

    /* Not a tag. */
    CHECK_EQ_INT(mp3_id3v2_size((const uint8_t*)"ID3\xff\0\0\0\0\0\0", 10), 0);
    CHECK_EQ_INT(mp3_id3v2_size((const uint8_t*)"ID3\x03\0\0\x80\0\0\0", 10), 0);
    CHECK_EQ_INT(mp3_id3v2_size((const uint8_t*)"ID3", 3), 0);
}

static void test_id3v1(void)
{
    uint8_t v1[128];
    memset(v1, 0, sizeof(v1));
    memcpy(v1, "TAG", 3);
    memcpy(v1 + 3, "Title   ", 8);
    memcpy(v1 + 33, "Art\xe9", 4);
    struct audio_tags t;
    memset(&t, 0, sizeof(t));
    strcpy(t.title, "From ID3v2");
    mp3_parse_id3v1(v1, &t);
    CHECK(!strcmp(t.title, "From ID3v2"));
    CHECK(!strcmp(t.artist, "Art\xc3\xa9"));
    CHECK(!t.album[0]);
}

/* The vectors, checked against what ffprobe measured. */
static void test_vectors(void)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/manifest.txt", g_dir);
    FILE* f = fopen(path, "r");
    CHECK(f != NULL);
    if(!f)
        return;
    char line[1024];
    int files = 0;
    while(fgets(line, sizeof(line), f))
    {
        if(line[0] == '#')
            continue;
        line[strcspn(line, "\r\n")] = 0;
        char* field[6] = {0};
        char* p = line;
        for(int i = 0; i < 6; i++)
        {
            field[i] = p;
            p = p ? strchr(p, '\t') : NULL;
            if(p)
                *p++ = 0;
        }
        if(!field[3])
            continue;
        files++;
        snprintf(path, sizeof(path), "%s/%s", g_dir, field[0]);
        int fd = open(path, O_RDONLY);
        CHECK(fd >= 0);
        if(fd < 0)
            continue;
        struct mp3_info info;
        struct audio_tags tags;
        CHECK_EQ_INT(mp3_probe_fd(fd, &info, &tags), 0);
        CHECK_EQ_INT(info.first.sample_rate, atoi(field[1]));
        CHECK_EQ_INT(info.first.channels, atoi(field[2]));
        long long diff = (long long)info.duration_ms - atoll(field[3]);
        if(diff < -DURATION_TOLERANCE_MS || diff > DURATION_TOLERANCE_MS)
            fprintf(stderr, "%s: duration %llu ms, ffprobe %s ms\n", field[0], (unsigned long long)info.duration_ms,
                    field[3]);
        CHECK(diff >= -DURATION_TOLERANCE_MS && diff <= DURATION_TOLERANCE_MS);
        CHECK(!strcmp(tags.title, field[4] ? field[4] : ""));
        CHECK(!strcmp(tags.artist, field[5] ? field[5] : ""));
        if(!strcmp(field[0], "junk.mp3"))
            CHECK_EQ_INT(info.audio_start, 3000);
        if(!strcmp(field[0], "vbr44.mp3"))
        {
            CHECK(info.has_toc && info.header_frame);
            /* Its tags and Xing frame alone: no audio, refused. */
            size_t n = (size_t)(info.audio_start + info.first.bytes);
            char* head = malloc(n);
            char tmp[] = "/tmp/bs_head_XXXXXX";
            int hfd = mkstemp(tmp);
            CHECK(pread(fd, head, n, 0) == (ssize_t)n && write(hfd, head, n) == (ssize_t)n);
            struct mp3_info hinfo;
            CHECK_EQ_INT(mp3_probe_fd(hfd, &hinfo, NULL), -1);
            close(hfd);
            unlink(tmp);
            free(head);
        }
        /* Every frame of the file, through the reader. */
        struct mp3_reader* r = malloc(sizeof(*r));
        mp3_reader_init(r, fd, mp3_seek_offset(&info, 0), info.audio_end);
        struct mp3_header h;
        const uint8_t* frame;
        long frames = 0;
        int rc;
        while((rc = mp3_reader_next(r, &h, &frame)) == 1)
        {
            CHECK(h.sample_rate == info.first.sample_rate);
            frames++;
        }
        CHECK_EQ_INT(rc, 0);
        if(info.frames)
        {
            /* The header frame is counted or not, depending on the
               encoder. */
            long d = (long)info.frames - frames;
            CHECK(d == 0 || d == 1);
        }
        uint64_t ms = (uint64_t)frames * info.first.samples * 1000 / info.first.sample_rate;
        CHECK(ms + DURATION_TOLERANCE_MS >= info.duration_ms && ms <= info.duration_ms + DURATION_TOLERANCE_MS);
        /* Seek positions grow with the time and stay in the audio. */
        uint64_t prev = 0;
        for(uint64_t t = 0; t <= info.duration_ms; t += 250)
        {
            uint64_t off = mp3_seek_offset(&info, t);
            CHECK(off >= prev && off >= info.audio_start && off <= info.audio_end);
            prev = off;
        }
        /* From the middle, the reader finds frames again. */
        mp3_reader_init(r, fd, mp3_seek_offset(&info, info.duration_ms / 2), info.audio_end);
        CHECK_EQ_INT(mp3_reader_next(r, &h, &frame), 1);
        free(r);
        close(fd);
    }
    fclose(f);
    CHECK_EQ_INT(files, 5);
}

/* Random bytes through every parser: no crash, no read out of bounds
   (run under AddressSanitizer). */
static void test_random(void)
{
    srand(7);
    uint8_t buf[4096];
    for(int round = 0; round < 3000; round++)
    {
        size_t n = (size_t)(rand() % (int)sizeof(buf));
        for(size_t i = 0; i < n; i++)
            buf[i] = (uint8_t)rand();
        if(n >= 10 && round % 2)
        {
            memcpy(buf, "ID3", 3);
            buf[3] = (uint8_t)(2 + round % 3);
            buf[4] = 0;
            for(int i = 6; i < 10; i++)
                buf[i] &= 0x7f;
        }
        uint8_t* copy = malloc(n ? n : 1);
        memcpy(copy, buf, n);
        struct audio_tags t;
        memset(&t, 0, sizeof(t));
        mp3_parse_id3v2(copy, n, &t);
        if(n >= 128)
            mp3_parse_id3v1(copy, &t);
        struct mp3_header h;
        struct mp3_info info;
        memset(&info, 0, sizeof(info));
        if(n >= 4 && mp3_parse_header(copy, &h))
            mp3_parse_vbr_header(copy, n, &h, &info);
        free(copy);
    }
    /* A random file with valid headers sprinkled in. */
    char path[] = "/tmp/bs_random_XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    for(int i = 0; i < 200; i++)
    {
        for(size_t k = 0; k < sizeof(buf); k++)
            buf[k] = (uint8_t)rand();
        for(int k = 0; k < 8; k++)
        {
            size_t at = (size_t)(rand() % (int)(sizeof(buf) - 4));
            memcpy(buf + at, "\xff\xfb\x90\x64", 4);
        }
        CHECK(write(fd, buf, sizeof(buf)) == (ssize_t)sizeof(buf));
    }
    struct mp3_info info;
    struct audio_tags tags;
    if(mp3_probe_fd(fd, &info, &tags) == 0)
    {
        struct mp3_reader* r = malloc(sizeof(*r));
        mp3_reader_init(r, fd, info.audio_start, info.audio_end);
        struct mp3_header h;
        const uint8_t* frame;
        while(mp3_reader_next(r, &h, &frame) == 1)
            CHECK(h.bytes <= MP3_MAX_FRAME);
        free(r);
    }
    close(fd);
    unlink(path);
}

int main(int argc, char** argv)
{
    g_dir = argc > 1 ? argv[1] : "tests/data";
    test_headers();
    test_id3v2();
    test_id3v1();
    test_vectors();
    test_random();
    return check_report("test_mp3");
}
