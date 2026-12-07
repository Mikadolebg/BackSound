/* Host renders of the app's screens: the real ui.c, canvas.c, font.c and
   text.c draw each scenario into a 1920 x 1080 image, saved as a PNG (half
   size unless --full) to check the screens before a console test: every
   scenario in English at each text size, then the main screens in every
   other language (named after its code: fr_playing@30).

   usage: render FONT_DIR OUT_DIR [--full]
   FONT_DIR holds the console's fonts (kFonts, from /preinst/common/font). */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "font.h"
#include "i18n.h"
#include "library.h"
#include "ui.h"

static const struct
{
    int slot;
    const char* file;
} kFonts[] = {
    {FONT_REGULAR, "SST-Roman.otf"},
    {FONT_MEDIUM, "SST-Medium.otf"},
    {FONT_ARABIC, "SSTArabic-Roman.otf"},
    {FONT_ARABIC_MEDIUM, "SSTArabic-Medium.otf"},
    {FONT_JAPANESE, "SSTJpPro-Regular.otf"},
    {FONT_CHINESE, "DFHEI5-SONY.ttf"},
    {FONT_KOREAN, "SCEPS4Yoongd-Medium.otf"},
};

#define W 1920
#define H 1080

static uint32_t crc_table[256];

static void crc_init(void)
{
    for(uint32_t n = 0; n < 256; n++)
    {
        uint32_t c = n;
        for(int k = 0; k < 8; k++)
            c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
}

static uint32_t crc(uint32_t c, const uint8_t* p, size_t n)
{
    for(size_t i = 0; i < n; i++)
        c = crc_table[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return c;
}

static void put32(uint8_t* p, uint32_t v)
{
    p[0] = v >> 24, p[1] = v >> 16, p[2] = v >> 8, p[3] = (uint8_t)v;
}

static void chunk(FILE* f, const char* type, const uint8_t* data, size_t n)
{
    uint8_t hdr[8];
    put32(hdr, (uint32_t)n);
    memcpy(hdr + 4, type, 4);
    fwrite(hdr, 1, 8, f);
    if(n)
        fwrite(data, 1, n, f);
    uint32_t c = crc(0xffffffffu, hdr + 4, 4);
    c = crc(c, data, n) ^ 0xffffffffu;
    uint8_t t[4];
    put32(t, c);
    fwrite(t, 1, 4, f);
}

/* RGB PNG with stored (uncompressed) deflate blocks: no zlib needed. */
static void write_png(const char* path, const uint32_t* px, int w, int h)
{
    size_t raw_n = (size_t)h * (1 + 3 * (size_t)w);
    uint8_t* raw = malloc(raw_n);
    for(int y = 0; y < h; y++)
    {
        uint8_t* r = raw + (size_t)y * (1 + 3 * (size_t)w);
        r[0] = 0;
        for(int x = 0; x < w; x++)
        {
            uint32_t v = px[(size_t)y * w + x];
            r[1 + 3 * x] = v >> 16, r[2 + 3 * x] = v >> 8, r[3 + 3 * x] = (uint8_t)v;
        }
    }
    size_t blocks = (raw_n + 65534) / 65535;
    uint8_t* z = malloc(2 + raw_n + blocks * 5 + 4);
    size_t zn = 0;
    z[zn++] = 0x78, z[zn++] = 0x01;
    uint32_t a = 1, b = 0;
    for(size_t off = 0; off < raw_n; off += 65535)
    {
        size_t len = raw_n - off < 65535 ? raw_n - off : 65535;
        z[zn++] = off + len == raw_n;
        z[zn++] = (uint8_t)len, z[zn++] = (uint8_t)(len >> 8);
        z[zn++] = (uint8_t)~len, z[zn++] = (uint8_t)(~len >> 8);
        memcpy(z + zn, raw + off, len);
        zn += len;
    }
    for(size_t i = 0; i < raw_n; i++)
    {
        a = (a + raw[i]) % 65521;
        b = (b + a) % 65521;
    }
    put32(z + zn, b << 16 | a);
    zn += 4;
    FILE* f = fopen(path, "wb");
    if(!f)
    {
        perror(path);
        exit(1);
    }
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    uint8_t ihdr[13];
    put32(ihdr, (uint32_t)w);
    put32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8, ihdr[9] = 2, ihdr[10] = ihdr[11] = ihdr[12] = 0;
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", z, zn);
    chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw);
    free(z);
}

static uint32_t g_px[W * H];
static uint32_t g_half[(W / 2) * (H / 2)];
static int g_full;

static void save(struct ui* u, const char* dir, const char* name)
{
    struct canvas c = {g_px, W, H, W};
    ui_draw(u, &c);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.png", dir, name);
    if(g_full)
    {
        write_png(path, g_px, W, H);
        return;
    }
    for(int y = 0; y < H / 2; y++)
        for(int x = 0; x < W / 2; x++)
        {
            uint32_t s[4] = {g_px[(2 * y) * W + 2 * x], g_px[(2 * y) * W + 2 * x + 1], g_px[(2 * y + 1) * W + 2 * x],
                             g_px[(2 * y + 1) * W + 2 * x + 1]};
            uint32_t r = 0, g = 0, b = 0;
            for(int k = 0; k < 4; k++)
                r += (s[k] >> 16) & 255, g += (s[k] >> 8) & 255, b += s[k] & 255;
            g_half[y * (W / 2) + x] = (r / 4) << 16 | (g / 4) << 8 | (b / 4);
        }
    write_png(path, g_half, W / 2, H / 2);
}

static struct track kTracks[] = {
    {"/data/BackSound/BackSound - test 30 min.mp3", "BackSound \xe2\x80\x94 test 30 min", "BackSound \xe2\x80\x94 Tests", 1800000, 0},
    {"/data/BackSound/Nature/01 Morning forest.mp3", "Morning forest", "Nature sounds \xe2\x80\x94 Forests", 245000, 0},
    {"/data/BackSound/Nature/02 Distant storm.mp3", "Distant storm", "Nature sounds \xe2\x80\x94 Forests", 318000, 0},
    {"/data/BackSound/Nature/03 Very long title.mp3",
     "A title made very long on purpose, to check that it is cut with an ellipsis at the end of the line",
     "An author with a rather long name too \xe2\x80\x94 A collection of a thousand and one nights", 3725000, 0},
    {"/data/BackSound/\xe7\x92\xb0\xe5\xa2\x83\xe9\x9f\xb3/\xe6\xa3\xae\xe3\x81\xae\xe9\x9b\xa8\xe9\x9f\xb3.mp3",
     "\xe6\xa3\xae\xe3\x81\xae\xe9\x9b\xa8\xe9\x9f\xb3", "\xe7\x92\xb0\xe5\xa2\x83\xe9\x9f\xb3", 261000, 0},
    {"/mnt/usb0/BackSound/Recordings/No tags.mp3", "No tags", "Recordings", 0, 1},
    {"/mnt/usb0/BackSound/Rain on the roof.mp3", "Rain on the roof", "BackSound", 199000, 1},
    /* Titles in the scripts of the other faces: Arabic, Chinese, Korean. */
    {"/data/BackSound/rain-ar.mp3", "\xd8\xa3\xd8\xb5\xd9\x88\xd8\xa7\xd8\xaa \xd8\xa7\xd9\x84\xd9\x85\xd8\xb7\xd8\xb1 (2)",
     "\xd8\xb7\xd8\xa8\xd9\x8a\xd8\xb9\xd8\xa9", 142000, 0},
    {"/data/BackSound/rain-zh.mp3", "\xe9\x9b\xa8\xe5\xa3\xb0", "\xe8\x87\xaa\xe7\x84\xb6", 98000, 0},
    {"/data/BackSound/rain-ko.mp3", "\xeb\xb9\x97\xec\x86\x8c\xeb\xa6\xac", "\xec\x9e\x90\xec\x97\xb0", 87000, 0},
};

static struct track g_many[40];
static char g_many_text[40][3][96];

static void fill_status(struct bs_status* st, uint32_t state, const char* path, int64_t pos, int64_t dur)
{
    memset(st, 0, sizeof(*st));
    st->state = state;
    st->repeat = BS_REPEAT_FOLDER;
    st->volume = 70;
    st->position_ms = pos;
    st->duration_ms = dur;
    snprintf(st->path, sizeof(st->path), "%s", path);
}

static void failed(struct ui* u, const struct library* lib, int px)
{
    ui_init(u, lib, px, 1);
    u->screen = UI_FAILED;
    snprintf(u->message, sizeof(u->message), "%s", T("app.no_start"));
    snprintf(u->detail, sizeof(u->detail), T("app.service_launch"), 0x8094000Cu);
}

/* A file playing, the page on and a computer's microphone heard. */
static void playing_with_mic(struct ui* u, const struct library* lib, int px)
{
    ui_init(u, lib, px, 1);
    u->screen = UI_LIBRARY;
    u->service_up = 1;
    u->have_status = 1;
    u->focus = 7;
    fill_status(&u->st, BS_STATE_PLAYING, kTracks[1].path, 61000, 245000);
    snprintf(u->address, sizeof(u->address), "192.168.1.20");
    u->st.web_port = 8080;
    u->st.mic_enabled = 1;
    u->st.mic_live = 1;
    u->st.mic_volume = 80;
    /* Jumps whose hint is among the longest: seconds and minutes. */
    u->seek_back_s = 15;
    u->seek_forward_s = 90;
}

/* The main screens in language lang, at 30 pixels. */
static void language_scenarios(const char* dir, int lang)
{
    struct library lib = {.items = kTracks, .count = sizeof(kTracks) / sizeof(kTracks[0])};
    struct library none = {.items = NULL};
    struct ui u;
    char name[64];
    const char* code = i18n_langs[lang].code;
    ui_init(&u, &lib, 30, 1);
    ui_set_language(&u, lang, 0);
#define SAVE(label) (snprintf(name, sizeof(name), "%s_%s@30", code, label), save(&u, dir, name))
    /* The most hints there are, at the largest size: two rows. */
    playing_with_mic(&u, &lib, 36);
    snprintf(name, sizeof(name), "%s_playing@36", code);
    save(&u, dir, name);
    playing_with_mic(&u, &lib, 30);
    SAVE("playing");
    u.options_open = 1;
    u.options_focus = 0; /* the language, at the top */
    SAVE("options");
    u.options_focus = 3; /* the jump forward: 1 min 30 s */
    SAVE("options_seek");
    /* With the page on: its address is the longest line. */
    ui_init(&u, &none, 30, 1);
    u.screen = UI_LIBRARY;
    u.service_up = 1;
    u.have_status = 1;
    u.st.web_port = 8080;
    snprintf(u.address, sizeof(u.address), "192.168.1.20");
    SAVE("empty");
    failed(&u, &lib, 30);
    SAVE("failed");
    playing_with_mic(&u, &lib, 30);
    u.st.state = BS_STATE_STOPPED;
    u.st.error_site = BS_ERR_DECODER;
    u.st.error = (int32_t)0x807f0011;
    u.st.mic_muted = 1;
    SAVE("error");
#undef SAVE
}

static void scenarios(const char* dir, int px)
{
    struct library lib = {.items = kTracks, .count = sizeof(kTracks) / sizeof(kTracks[0])};
    struct library none = {.items = NULL};
    struct library many = {.items = g_many, .count = 40};
    char name[64];
    struct ui u;
#define SAVE(label) (snprintf(name, sizeof(name), "%s@%d", label, px), save(&u, dir, name))

    ui_init(&u, &lib, px, 1);
    snprintf(u.message, sizeof(u.message), "%s", T("app.starting"));
    SAVE("starting");

    ui_init(&u, &lib, px, 1);
    u.screen = UI_SCANNING;
    u.service_up = 1;
    SAVE("scanning");

    ui_init(&u, &lib, px, 1);
    u.screen = UI_LIBRARY;
    u.service_up = 1;
    u.have_status = 1;
    u.focus = 2;
    fill_status(&u.st, BS_STATE_PLAYING, kTracks[0].path, 83000, 1800000);
    SAVE("playing");

    u.focus = 3;
    fill_status(&u.st, BS_STATE_PAUSED, kTracks[3].path, 1934000, 3725000);
    u.st.repeat = BS_REPEAT_OFF;
    u.st.volume = 35;
    SAVE("paused");

    u.focus = 4;
    fill_status(&u.st, BS_STATE_STOPPED, kTracks[5].path, 0, 0);
    u.st.error_site = BS_ERR_DECODER;
    u.st.error = (int32_t)0x807f0011;
    SAVE("stopped_error");

    ui_init(&u, &many, px, 1);
    u.screen = UI_LIBRARY;
    u.service_up = 1;
    u.have_status = 1;
    u.focus = 27;
    fill_status(&u.st, BS_STATE_PLAYING, g_many[26].path, 15000, 200000);
    SAVE("scrolled");

    ui_init(&u, &none, px, 1);
    u.screen = UI_LIBRARY;
    u.service_up = 1;
    SAVE("empty");

    ui_init(&u, &lib, px, 1);
    u.screen = UI_LIBRARY;
    u.service_up = 1;
    u.have_status = 1;
    fill_status(&u.st, BS_STATE_PLAYING, kTracks[1].path, 61000, 245000);
    u.options_open = 1;
    u.options_focus = 0; /* the language, at the top */
    SAVE("options");
    u.options_focus = 2;
    SAVE("options_seek_back");
    u.seek_forward_s = 600; /* the most: 10 min */
    u.options_focus = 3;
    SAVE("options_seek_forward");
    u.seek_forward_s = BS_SEEK_STEP_DEFAULT;
    u.options_focus = 4;
    SAVE("options_volume_step");
    u.options_focus = 5;
    SAVE("options_mic_volume_step");
    u.options_focus = 7;
    u.zoom_locked = 1;
    SAVE("options_zoom_lock");
    u.zoom_locked = 0;
    u.options_focus = 9;
    SAVE("options_stop");

    /* The page on and the microphone's setting with it: its row, its
       address, its state on the card and its key. */
    snprintf(u.address, sizeof(u.address), "192.168.1.20");
    u.st.web_port = 8080;
    u.st.mic_enabled = 1;
    u.st.mic_live = 1;
    u.st.mic_volume = 80;
    u.options_focus = 7;
    SAVE("options_mic");
    u.options_focus = 10; /* the last row: the panel scrolls */
    SAVE("options_mic_last");
    u.options_open = 0;
    u.focus = 1;
    SAVE("playing_mic");
    u.focus = 2; /* another file than the one playing: one more hint */
    SAVE("playing_mic_other");
    u.zoom_locked = 1;
    SAVE("playing_zoom_locked");
    u.zoom_locked = 0;

    ui_init(&u, &lib, px, 1);
    u.screen = UI_LIBRARY;
    u.service_up = 0;
    SAVE("service_stopped");

    failed(&u, &lib, px);
    SAVE("failed");

    ui_init(&u, &lib, px, 0);
    u.screen = UI_LIBRARY;
    u.service_up = 1;
    u.have_status = 1;
    fill_status(&u.st, BS_STATE_PLAYING, kTracks[0].path, 83000, 1800000);
    SAVE("circle_confirms");
#undef SAVE
}

int main(int argc, char** argv)
{
    if(argc < 3)
    {
        fprintf(stderr, "usage: render FONT_DIR OUT_DIR [--full]\n");
        return 2;
    }
    g_full = argc > 3 && !strcmp(argv[3], "--full");
    crc_init();
    if(font_init() != 0)
        return 1;
    for(size_t i = 0; i < sizeof(kFonts) / sizeof(kFonts[0]); i++)
    {
        char path[512];
        snprintf(path, sizeof(path), "%s/%s", argv[1], kFonts[i].file);
        if(font_add(kFonts[i].slot, path) != 0)
        {
            fprintf(stderr, "render: %s not loaded\n", path);
            return 1;
        }
    }
    for(int i = 0; i < 40; i++)
    {
        snprintf(g_many_text[i][0], 96, "/data/BackSound/Episodes/%02d.mp3", i + 1);
        snprintf(g_many_text[i][1], 96, "File number %d", i + 1);
        snprintf(g_many_text[i][2], 96, "Author %c \xe2\x80\x94 Series", 'A' + i % 26);
        g_many[i] = (struct track){g_many_text[i][0], g_many_text[i][1], g_many_text[i][2], (uint32_t)(180000 + i * 7000), 0};
    }
    static const int sizes[] = {30, 33, 36};
    i18n_use(0);
    for(int i = 0; i < 3; i++)
        scenarios(argv[2], sizes[i]);
    for(size_t l = 1; l < i18n_lang_count; l++)
        language_scenarios(argv[2], (int)l);
    return 0;
}
