#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "helpers.h"
#include "i18n.h"
#include "ui.h"
#include "ui_parts.h"

/* The buttons of app/ui.c: the settings (rows, top to bottom: language,
   repeat, jump back, jump forward, volume step, microphone volume step,
   remote control, the microphone while the page runs, zoom lock, rescan,
   stop the service; remote control, microphone and zoom lock are
   switches), the jumps' settings, held faster, the playback keys and the
   hints shown for each state, the volume while a direction is held and
   its step, the microphone (R3, the right stick sideways), the zoom
   lock, and the language (with the texts of i18n/). */

static struct track g_tracks[] = {
    {"/data/BackSound/a.mp3", "A", "", 1000, 0},
    {"/data/BackSound/b.mp3", "B", "", 1000, 0},
};
static struct library g_lib = {.items = g_tracks, .count = 2};
static struct library g_empty;

/* The settings rows, top to bottom, while the page is off; with it, the
   microphone's comes after ROW_WEB and pushes the next ones down by one. */
enum
{
    ROW_LANG,
    ROW_REPEAT,
    ROW_SEEK_BACK,
    ROW_SEEK_FORWARD,
    ROW_VOLUME_STEP,
    ROW_MIC_VOLUME_STEP,
    ROW_WEB,
    ROW_ZOOM_LOCK,
    ROW_RESCAN,
    ROW_STOP
};

/* Moves the focus down rows times from where it is. */
static void go_down(struct ui* u, int rows)
{
    for(int i = 0; i < rows; i++)
        ui_key(u, KEY_DOWN);
}

static void open_settings(struct ui* u, int enter_cross)
{
    ui_init(u, &g_empty, UI_TEXT_DEFAULT, enter_cross);
    u->screen = UI_LIBRARY;
    u->have_status = 1;
    u->st.repeat = BS_REPEAT_OFF;
    CHECK_EQ_INT(ui_key(u, KEY_OPTIONS).kind, UA_REDRAW);
    CHECK_EQ_INT(u->options_open, 1);
}

static void settings_buttons(int enter_cross)
{
    enum ui_key enter = enter_cross ? KEY_CROSS : KEY_CIRCLE;
    enum ui_key back = enter_cross ? KEY_CIRCLE : KEY_CROSS;
    struct ui u;

    /* ←/→ change the repeat mode at once; validating then closes the
       settings, the new mode kept. */
    open_settings(&u, enter_cross);
    go_down(&u, ROW_REPEAT);
    struct ui_action a = ui_key(&u, KEY_LEFT);
    CHECK_EQ_INT(a.kind, UA_COMMAND);
    CHECK_EQ_INT(a.command, BS_CMD_REPEAT);
    CHECK_EQ_INT(a.arg, BS_REPEAT_FOLDER);
    u.st.repeat = BS_REPEAT_FOLDER; /* the service's answer */
    a = ui_key(&u, KEY_RIGHT);
    CHECK_EQ_INT(a.arg, BS_REPEAT_OFF);
    a = ui_key(&u, enter);
    CHECK_EQ_INT(a.kind, UA_REDRAW);
    CHECK_EQ_INT(u.options_open, 0);

    /* The remote control row switches the web page on and off. */
    open_settings(&u, enter_cross);
    go_down(&u, ROW_WEB);
    a = ui_key(&u, KEY_RIGHT);
    CHECK_EQ_INT(a.kind, UA_COMMAND);
    CHECK_EQ_INT(a.command, BS_CMD_WEB);
    CHECK_EQ_INT(a.arg, 1);
    u.st.web_port = 8080; /* the service's answer */
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE); /* already on */
    a = ui_key(&u, KEY_LEFT);
    CHECK_EQ_INT(a.arg, 0);
    /* A switch: confirming turns it over and leaves the settings open. */
    a = ui_key(&u, enter);
    CHECK(a.kind == UA_COMMAND && a.command == BS_CMD_WEB && a.arg == 0);
    u.st.web_port = 0;
    a = ui_key(&u, enter);
    CHECK(a.kind == UA_COMMAND && a.command == BS_CMD_WEB && a.arg == 1);
    CHECK_EQ_INT(u.options_open, 1);

    /* Back closes, without a command. */
    open_settings(&u, enter_cross);
    a = ui_key(&u, back);
    CHECK_EQ_INT(a.kind, UA_REDRAW);
    CHECK_EQ_INT(u.options_open, 0);

    /* The action rows act when validated, and ignore ←/→. */
    open_settings(&u, enter_cross);
    go_down(&u, ROW_RESCAN);
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, enter).kind, UA_RESCAN);
    CHECK_EQ_INT(u.options_open, 0);
    open_settings(&u, enter_cross);
    go_down(&u, ROW_STOP);
    CHECK_EQ_INT(ui_key(&u, enter).kind, UA_STOP_SERVICE);
    CHECK_EQ_INT(u.options_open, 0);
    /* The last row stays focused. */
    open_settings(&u, enter_cross);
    go_down(&u, ROW_STOP + 3);
    CHECK_EQ_INT(u.options_focus, ROW_STOP);
}

static void library_with(struct ui* u, uint32_t state, const char* path)
{
    ui_init(u, &g_lib, UI_TEXT_DEFAULT, 1);
    u->screen = UI_LIBRARY;
    struct bs_status st;
    memset(&st, 0, sizeof(st));
    st.state = state;
    st.volume = 70;
    if(path)
        strcpy(st.path, path);
    ui_status(u, &st);
}

static int command_is(struct ui* u, enum ui_key key, uint32_t command)
{
    struct ui_action a = ui_key(u, key);
    return a.kind == UA_COMMAND && a.command == command;
}

/* □ pauses and resumes, the back button stops, L1/R1 and L2/R2 move:
   only while a file is loaded; △ does nothing. The confirm button plays
   the focused file, or on the file playing pauses and resumes it, as □. */
static void playback_keys(void)
{
    struct ui u;
    library_with(&u, BS_STATE_STOPPED, NULL);
    CHECK_EQ_INT(ui_key(&u, KEY_SQUARE).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_CIRCLE).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_R1).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_L2).kind, UA_NONE);
    CHECK(command_is(&u, KEY_CROSS, BS_CMD_PLAY));

    library_with(&u, BS_STATE_PLAYING, g_tracks[0].path);
    CHECK(command_is(&u, KEY_CROSS, BS_CMD_TOGGLE_PAUSE)); /* the file playing */
    CHECK(command_is(&u, KEY_SQUARE, BS_CMD_TOGGLE_PAUSE));
    CHECK(command_is(&u, KEY_CIRCLE, BS_CMD_STOP));
    CHECK_EQ_INT(ui_key(&u, KEY_TRIANGLE).kind, UA_NONE);
    CHECK(command_is(&u, KEY_L1, BS_CMD_SKIP));
    CHECK(command_is(&u, KEY_R2, BS_CMD_SEEK));
    ui_key(&u, KEY_DOWN);
    CHECK(command_is(&u, KEY_CROSS, BS_CMD_PLAY)); /* another file */
    CHECK(command_is(&u, KEY_SQUARE, BS_CMD_TOGGLE_PAUSE));
    CHECK(command_is(&u, KEY_CIRCLE, BS_CMD_STOP));

    library_with(&u, BS_STATE_PAUSED, g_tracks[0].path);
    CHECK(command_is(&u, KEY_CROSS, BS_CMD_TOGGLE_PAUSE));
    CHECK(command_is(&u, KEY_SQUARE, BS_CMD_TOGGLE_PAUSE));

    /* Circle to confirm (the system's setting): the two swap. */
    library_with(&u, BS_STATE_PLAYING, g_tracks[0].path);
    u.enter_cross = 0;
    CHECK(command_is(&u, KEY_CIRCLE, BS_CMD_TOGGLE_PAUSE));
    CHECK(command_is(&u, KEY_CROSS, BS_CMD_STOP));
}

/* The labels of the hints, joined with "|". */
static void hints(const struct ui* u, char* out, size_t len)
{
    const char* labels[16];
    size_t n = ui_hint_labels(u, labels, 16);
    out[0] = 0;
    for(size_t i = 0; i < n; i++)
    {
        if(i)
            strncat(out, "|", len - strlen(out) - 1);
        strncat(out, labels[i], len - strlen(out) - 1);
    }
}

static void shown_hints(void)
{
    char h[512];
    struct ui u;
    /* In the grid's order: the top row (pause, stop, seek, volume,
       settings), then the bottom one (play, track, microphone, text
       size). */
    library_with(&u, BS_STATE_STOPPED, NULL);
    hints(&u, h, sizeof(h));
    CHECK(!strcmp(h, "Volume|Settings|Play|Text size"));

    library_with(&u, BS_STATE_PLAYING, g_tracks[0].path);
    hints(&u, h, sizeof(h));
    CHECK(!strcmp(h, "Pause|Stop|\xe2\x88\x92" "10 s / +10 s|Volume|Settings|Previous / next file|Text size"));

    library_with(&u, BS_STATE_PAUSED, g_tracks[0].path);
    ui_key(&u, KEY_DOWN);
    hints(&u, h, sizeof(h));
    CHECK(!strcmp(h, "Resume|Stop|\xe2\x88\x92" "10 s / +10 s|Volume|Settings|Play|Previous / next file|Text size"));

    ui_init(&u, &g_empty, UI_TEXT_DEFAULT, 1);
    u.screen = UI_LIBRARY;
    hints(&u, h, sizeof(h));
    CHECK(!strcmp(h, "Volume|Settings|Rescan|Text size"));
}

static int volume_sent(struct ui* u, enum ui_key key)
{
    struct ui_action a = ui_key(u, key);
    return a.kind == UA_COMMAND && a.command == BS_CMD_VOLUME ? a.arg : -1;
}

/* A held direction repeats faster than the service answers: each step
   goes on from the last one asked, until the service has caught up. */
static void volume_held(void)
{
    struct ui u;
    library_with(&u, BS_STATE_PLAYING, g_tracks[0].path);
    CHECK_EQ_INT(volume_sent(&u, KEY_RIGHT), 75);
    CHECK_EQ_INT(volume_sent(&u, KEY_RIGHT), 80);
    CHECK_EQ_INT(volume_sent(&u, KEY_RIGHT), 85);
    struct bs_status st = u.st;
    st.volume = 80; /* an answer still behind */
    ui_status(&u, &st);
    CHECK_EQ_INT(ui_volume(&u), 85);
    CHECK_EQ_INT(volume_sent(&u, KEY_RIGHT), 90);
    st.volume = 90; /* caught up */
    ui_status(&u, &st);
    CHECK_EQ_INT(ui_volume(&u), 90);
    CHECK_EQ_INT(volume_sent(&u, KEY_RIGHT), 95);
    CHECK_EQ_INT(volume_sent(&u, KEY_RIGHT), 100);
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE); /* at the top */
    st.volume = 0;
    ui_status(&u, &st);
    CHECK_EQ_INT(ui_volume(&u), 100); /* still the last asked */
    st.volume = 100;
    ui_status(&u, &st);
    st.volume = 0;
    ui_status(&u, &st);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).kind, UA_NONE); /* at the bottom */
}

/* The microphone shows only while its setting is on and the page it comes
   through runs: its row in the settings, its hint, and R3 to mute it. */
static void microphone(void)
{
    struct ui u;
    open_settings(&u, 1);
    u.st.web_port = 8080; /* the page runs: the row shows, after the page's */
    go_down(&u, ROW_WEB + 1);
    struct ui_action a = ui_key(&u, KEY_RIGHT);
    CHECK_EQ_INT(a.kind, UA_COMMAND);
    CHECK_EQ_INT(a.command, BS_CMD_MIC);
    CHECK_EQ_INT(a.arg, 1);
    u.st.mic_enabled = 1;
    a = ui_key(&u, KEY_LEFT);
    CHECK_EQ_INT(a.arg, 0);
    go_down(&u, ROW_RESCAN + 1 - (ROW_WEB + 1));
    CHECK_EQ_INT(ui_key(&u, KEY_CROSS).kind, UA_RESCAN);

    char h[512];
    library_with(&u, BS_STATE_STOPPED, NULL);
    struct bs_status st = u.st;
    st.web_port = 8080;
    st.mic_enabled = 1;
    st.mic_volume = 80;
    ui_status(&u, &st);
    hints(&u, h, sizeof(h));
    CHECK(!strcmp(h, "Volume|Settings|Play|Mute the mic|Mic volume|Text size"));
    a = ui_key(&u, KEY_R3);
    CHECK(a.kind == UA_COMMAND && a.command == BS_CMD_MIC_MUTE && a.arg == 1);
    CHECK_EQ_INT(ui_key(&u, KEY_TRIANGLE).kind, UA_NONE);
    st.mic_muted = 1;
    ui_status(&u, &st);
    hints(&u, h, sizeof(h));
    CHECK(strstr(h, "|Unmute the mic|") != NULL);
    a = ui_key(&u, KEY_R3);
    CHECK(a.kind == UA_COMMAND && a.command == BS_CMD_MIC_MUTE && a.arg == 0);
    /* The right stick sideways: the microphone's volume, by the volume
       step, going on from the last asked while the service lags. */
    a = ui_key(&u, KEY_MIC_UP);
    CHECK(a.kind == UA_COMMAND && a.command == BS_CMD_MIC_VOLUME && a.arg == 85);
    CHECK_EQ_INT(ui_key(&u, KEY_MIC_UP).arg, 90);
    CHECK_EQ_INT(ui_mic_volume(&u), 90);
    CHECK_EQ_INT(ui_key(&u, KEY_MIC_DOWN).arg, 85);
    st.mic_volume = 85; /* caught up */
    ui_status(&u, &st);
    CHECK_EQ_INT(u.mic_volume_target, -1);
    CHECK_EQ_INT(ui_volume(&u), 70); /* the other volume untouched */
    u.mic_volume_step = 10; /* its own step */
    CHECK_EQ_INT(ui_key(&u, KEY_MIC_UP).arg, 95);
    CHECK_EQ_INT(volume_sent(&u, KEY_RIGHT), 75);
    st.mic_volume = 95;
    ui_status(&u, &st);
    /* The page off, or the setting off: nothing of the microphone. */
    st.web_port = 0;
    ui_status(&u, &st);
    hints(&u, h, sizeof(h));
    CHECK(!strstr(h, "mic"));
    CHECK(!strstr(h, "Mic"));
    CHECK_EQ_INT(ui_key(&u, KEY_R3).kind, UA_NONE);
    CHECK_EQ_INT(ui_key(&u, KEY_MIC_UP).kind, UA_NONE);
    st.web_port = 8080;
    st.mic_enabled = 0;
    ui_status(&u, &st);
    CHECK_EQ_INT(ui_key(&u, KEY_R3).kind, UA_NONE);
}

/* The settings at the largest text size with the microphone on hold
   more rows than fit: the panel scrolls to keep the focused one shown. */
static void settings_scroll(void)
{
    struct ui u;
    open_settings(&u, 1);
    u.text_px = 36;
    u.st.web_port = 8080;
    u.st.mic_enabled = 1;
    uint32_t* px = malloc((size_t)1920 * 1080 * 4);
    CHECK(px != NULL);
    if(!px)
        return;
    struct canvas c = {px, 1920, 1080, 1920};
    go_down(&u, ROW_STOP + 1);
    CHECK_EQ_INT(u.options_focus, ROW_STOP + 1); /* stop the service, the last */
    ui_draw(&u, &c);
    CHECK(u.options_top > 0);
    int top = u.options_top;
    ui_key(&u, KEY_UP);
    ui_draw(&u, &c);
    CHECK_EQ_INT(u.options_top, top); /* still shown: no move */
    for(int i = 0; i < 10; i++)
        ui_key(&u, KEY_UP);
    ui_draw(&u, &c);
    CHECK_EQ_INT(u.options_top, 0);
    /* At the smallest size the rows are smaller: at the bottom, fewer are
       left above the panel. */
    u.text_px = 30;
    go_down(&u, ROW_STOP + 1);
    ui_draw(&u, &c);
    CHECK(u.options_top < top);
    free(px);
}

/* The zoom lock: a switch in the settings; locked, the right stick no
   longer changes the text size and the hint says so. */
static void zoom_lock(void)
{
    struct ui u;
    open_settings(&u, 1);
    go_down(&u, ROW_ZOOM_LOCK);
    struct ui_action a = ui_key(&u, KEY_CROSS);
    CHECK_EQ_INT(a.kind, UA_ZOOM_LOCK);
    CHECK_EQ_INT(a.arg, 1);
    CHECK_EQ_INT(u.zoom_locked, 1);
    CHECK_EQ_INT(u.options_open, 1);
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE); /* already on */
    ui_key(&u, KEY_OPTIONS);
    CHECK_EQ_INT(ui_key(&u, KEY_ZOOM_IN).kind, UA_NONE);
    CHECK_EQ_INT(u.text_px, UI_TEXT_DEFAULT);
    char h[512];
    hints(&u, h, sizeof(h));
    CHECK(strstr(h, "|Zoom locked") != NULL);
    CHECK(!strstr(h, "Text size"));

    ui_key(&u, KEY_OPTIONS);
    go_down(&u, ROW_ZOOM_LOCK);
    a = ui_key(&u, KEY_LEFT);
    CHECK(a.kind == UA_ZOOM_LOCK && a.arg == 0 && u.zoom_locked == 0);
    ui_key(&u, KEY_OPTIONS);
    a = ui_key(&u, KEY_ZOOM_IN);
    CHECK(a.kind == UA_TEXT_SIZE && a.arg == 33);
}

/* The volume step: 5 at first, 1 to 100 one at a time from the settings,
   and what ←/→ then add or take, within 0 to 100. */
static void volume_step(void)
{
    struct ui u;
    open_settings(&u, 1);
    CHECK_EQ_INT(u.volume_step, UI_VOLUME_STEP_DEFAULT);
    go_down(&u, ROW_VOLUME_STEP);
    struct ui_action a = ui_key(&u, KEY_RIGHT);
    CHECK_EQ_INT(a.kind, UA_VOLUME_STEP);
    CHECK_EQ_INT(a.arg, 6);
    CHECK_EQ_INT(u.volume_step, 6);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).arg, 5);
    u.volume_step = UI_VOLUME_STEP_MIN;
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).kind, UA_NONE);
    CHECK_EQ_INT(u.volume_step, 1);
    u.volume_step = UI_VOLUME_STEP_MAX;
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).kind, UA_NONE);
    CHECK_EQ_INT(u.volume_step, 100);

    /* The microphone's step, just under it, whether the microphone and
       the page are on or not. */
    open_settings(&u, 1);
    go_down(&u, ROW_MIC_VOLUME_STEP);
    a = ui_key(&u, KEY_RIGHT);
    CHECK(a.kind == UA_VOLUME_STEP && a.arg == 6);
    CHECK_EQ_INT(u.mic_volume_step, 6);
    CHECK_EQ_INT(u.volume_step, UI_VOLUME_STEP_DEFAULT);

    library_with(&u, BS_STATE_PLAYING, g_tracks[0].path);
    u.volume_step = 7;
    CHECK_EQ_INT(volume_sent(&u, KEY_RIGHT), 77);
    CHECK_EQ_INT(volume_sent(&u, KEY_LEFT), 70);
    u.volume_step = 100;
    CHECK_EQ_INT(volume_sent(&u, KEY_RIGHT), 100);
    CHECK_EQ_INT(volume_sent(&u, KEY_LEFT), 0);
    u.volume_step = 1;
    CHECK_EQ_INT(volume_sent(&u, KEY_RIGHT), 1);
}

static int seek_step(struct ui* u, enum ui_key key, long long held_ms, int* value)
{
    u->held_ms = held_ms;
    struct ui_action a = ui_key(u, key);
    return a.kind == UA_SEEK_STEPS ? *value : a.kind == UA_NONE ? -1 : -2;
}

/* The jumps: two settings under repeat, a second at a time, by 5 s once
   held 1.5 s and by 10 s once held 4 s, landing on multiples of the step,
   from 1 s to 10 min; L2/R2 and the footer follow them. */
static void seek_steps(void)
{
    struct ui u;
    open_settings(&u, 1);
    CHECK_EQ_INT(u.seek_back_s, BS_SEEK_STEP_DEFAULT);
    go_down(&u, ROW_SEEK_BACK);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 0, &u.seek_back_s), 11);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 1400, &u.seek_back_s), 12);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 1500, &u.seek_back_s), 15);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 3000, &u.seek_back_s), 20);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 4000, &u.seek_back_s), 30);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 60000, &u.seek_back_s), 40); /* no faster */
    CHECK_EQ_INT(seek_step(&u, KEY_LEFT, 0, &u.seek_back_s), 39);
    CHECK_EQ_INT(seek_step(&u, KEY_LEFT, 2000, &u.seek_back_s), 35);
    CHECK_EQ_INT(seek_step(&u, KEY_LEFT, 5000, &u.seek_back_s), 30);
    u.seek_back_s = 3;
    CHECK_EQ_INT(seek_step(&u, KEY_LEFT, 5000, &u.seek_back_s), 1);
    CHECK_EQ_INT(seek_step(&u, KEY_LEFT, 0, &u.seek_back_s), -1); /* the least */
    u.seek_back_s = 595;
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 5000, &u.seek_back_s), 600);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 0, &u.seek_back_s), -1); /* the most */
    CHECK_EQ_INT(u.seek_forward_s, BS_SEEK_STEP_DEFAULT);
    go_down(&u, ROW_SEEK_FORWARD - ROW_SEEK_BACK);
    CHECK_EQ_INT(seek_step(&u, KEY_RIGHT, 0, &u.seek_forward_s), 11);
    CHECK_EQ_INT(u.seek_back_s, 600);

    /* How a length reads. */
    char d[64];
    ui_duration(d, sizeof(d), 45);
    CHECK(!strcmp(d, "45 s"));
    ui_duration(d, sizeof(d), 120);
    CHECK(!strcmp(d, "2 min"));
    ui_duration(d, sizeof(d), 90);
    CHECK(!strcmp(d, "1 min 30 s"));

    /* L2/R2 and their hint. */
    library_with(&u, BS_STATE_PLAYING, g_tracks[0].path);
    u.seek_back_s = 15;
    u.seek_forward_s = 90;
    struct ui_action a = ui_key(&u, KEY_L2);
    CHECK(a.kind == UA_COMMAND && a.command == BS_CMD_SEEK && a.arg == -15000);
    a = ui_key(&u, KEY_R2);
    CHECK(a.kind == UA_COMMAND && a.command == BS_CMD_SEEK && a.arg == 90000);
    char h[512];
    hints(&u, h, sizeof(h));
    CHECK(!strcmp(h, "Pause|Stop|\xe2\x88\x92" "15 s / +1 min 30 s|Volume|Settings|Previous / next file|Text size"));
}

/* The hints in columns: one row when they fit, else the fewest rows,
   evenly filled, each column as wide as its widest hint. */
static void hint_grid(void)
{
    int col_x[9];
    static const int kFew[] = {100, 50, 80};
    CHECK_EQ_INT(ui_hint_grid(kFew, 3, 300, 10, col_x), 3);
    CHECK(col_x[0] == 0 && col_x[1] == 110 && col_x[2] == 170);
    /* 420 wide in one row: two rows of 3 and 2; column 0 holds 100 and
       60, column 1 holds 50 and 90. */
    static const int kMany[] = {100, 50, 80, 60, 90};
    CHECK_EQ_INT(ui_hint_grid(kMany, 5, 300, 10, col_x), 3);
    CHECK(col_x[0] == 0 && col_x[1] == 110 && col_x[2] == 210);
    /* Nine that need two rows: 5 and 4, not 8 and 1. */
    static const int kNine[] = {50, 50, 50, 50, 50, 50, 50, 50, 50};
    CHECK_EQ_INT(ui_hint_grid(kNine, 9, 420, 10, col_x), 5);
    static const int kWide[] = {500, 20};
    CHECK_EQ_INT(ui_hint_grid(kWide, 2, 300, 10, col_x), 1);
    CHECK_EQ_INT(ui_hint_grid(kWide, 0, 300, 10, col_x), 0);
}

/* The language row: the system's, then each language in turn, both ways;
   the texts follow at once, in the language picked or the system's. */
static void language(void)
{
    int fr = find_language("fr"), de = find_language("de");
    int last = (int)i18n_lang_count - 1;
    CHECK(fr > 0 && de > 0);
    struct ui u;
    open_settings(&u, 1);
    ui_set_language(&u, -1, de);
    CHECK_EQ_INT(ui_language(&u), de);
    CHECK_EQ_INT(i18n_in_use(), de);
    CHECK_EQ_INT(u.options_focus, ROW_LANG); /* the first row, focused at the opening */
    struct ui_action a = ui_key(&u, KEY_RIGHT);
    CHECK_EQ_INT(a.kind, UA_LANGUAGE);
    CHECK_EQ_INT(a.arg, 0);
    CHECK_EQ_INT(u.lang_choice, 0);
    CHECK_EQ_INT(i18n_in_use(), 0);
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).arg, 1);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).arg, 0);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).arg, -1); /* the system's again */
    CHECK_EQ_INT(i18n_in_use(), de);
    CHECK_EQ_INT(ui_key(&u, KEY_LEFT).arg, last); /* round to the last */
    CHECK_EQ_INT(ui_key(&u, KEY_RIGHT).arg, -1);
    CHECK_EQ_INT(u.options_open, 1);

    /* The hints in the language shown; one it lacks is in English. */
    char h[512];
    ui_set_language(&u, fr, de);
    library_with(&u, BS_STATE_STOPPED, NULL);
    CHECK_EQ_INT(u.lang_system, fr); /* ui_init keeps the language in use */
    hints(&u, h, sizeof(h));
    char want[512];
    snprintf(want, sizeof(want), "%s|%s|%s|%s", i18n_text(fr, "hint.volume"), i18n_text(fr, "hint.settings"),
             i18n_text(fr, "hint.play"), i18n_text(fr, "hint.text_size"));
    CHECK(!strcmp(h, want));
    CHECK(strcmp(h, "Volume|Settings|Play|Text size") != 0);

    /* Out of range: the system's, then English. */
    ui_set_language(&u, 99, -4);
    CHECK_EQ_INT(u.lang_choice, -1);
    CHECK_EQ_INT(ui_language(&u), 0);
    CHECK_EQ_INT(i18n_in_use(), 0);
}

int main(void)
{
    settings_buttons(1);
    settings_buttons(0);
    playback_keys();
    shown_hints();
    volume_held();
    microphone();
    volume_step();
    seek_steps();
    settings_scroll();
    zoom_lock();
    hint_grid();
    language();
    return check_report("test_ui");
}
