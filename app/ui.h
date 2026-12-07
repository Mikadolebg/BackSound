#ifndef BACKSOUND_UI_H
#define BACKSOUND_UI_H

#include <stdint.h>

#include "canvas.h"
#include "library.h"
#include "protocol.h"

/* The app's screens: what they show (ui_draw) and what the buttons do
   (ui_key). Nothing here touches the console: the same code draws the
   host renders (tools/render). */

enum ui_key
{
    KEY_UP = 1,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_CROSS,
    KEY_CIRCLE,
    KEY_TRIANGLE,
    KEY_SQUARE,
    KEY_L1,
    KEY_R1,
    KEY_L2,
    KEY_R2,
    KEY_OPTIONS,
    KEY_ZOOM_IN,  /* right stick up */
    KEY_ZOOM_OUT, /* right stick down */
    KEY_R3,       /* right stick pressed */
    KEY_MIC_DOWN, /* right stick left */
    KEY_MIC_UP    /* right stick right */
};

enum ui_screen
{
    UI_STARTING, /* message: what is being started */
    UI_SCANNING,
    UI_LIBRARY,
    UI_FAILED    /* message and detail say what failed */
};

enum ui_action_kind
{
    UA_NONE,
    UA_REDRAW,       /* only the screen changed */
    UA_COMMAND,      /* send command, arg, path to the service */
    UA_RESCAN,
    UA_STOP_SERVICE,
    UA_RETRY,        /* from UI_FAILED */
    UA_TEXT_SIZE,    /* arg: the new text size, to save */
    UA_LANGUAGE,     /* the language picked changed (ui_set_language), to save and to tell the service */
    UA_VOLUME_STEP,  /* arg: the new volume step or the microphone's, to save */
    UA_ZOOM_LOCK,    /* arg: 1 when the text size is now locked, to save */
    UA_SEEK_STEPS    /* the jumps changed (seek_back_s, seek_forward_s), to save and to tell the service */
};

struct ui_action
{
    enum ui_action_kind kind;
    uint32_t command;
    int32_t arg;
    const char* path;
};

/* Text sizes offered with the right stick, in pixels. */
#define UI_TEXT_MIN     30
#define UI_TEXT_DEFAULT 30

/* How much ←/→ change the volume, and the right stick the microphone's,
   in percent: two settings. */
#define UI_VOLUME_STEP_MIN     1
#define UI_VOLUME_STEP_MAX     100
#define UI_VOLUME_STEP_DEFAULT 5

struct ui
{
    enum ui_screen screen;
    int text_px;
    int enter_cross; /* 1: cross confirms and circle goes back; 0: the reverse */
    const struct library* lib;
    size_t focus;
    size_t top;      /* first row shown; kept by ui_draw so that focus shows */
    int options_open;
    int options_focus;
    int options_top;   /* first settings row shown when they scroll; kept by ui_draw */
    int service_up;
    int have_status;
    struct bs_status st;
    int volume_target; /* last volume asked and not yet in st, or -1 */
    int volume_step;   /* UI_VOLUME_STEP_MIN to UI_VOLUME_STEP_MAX */
    int mic_volume_step; /* the same, for the microphone */
    int mic_volume_target; /* the same for the microphone's volume */
    int zoom_locked;   /* the right stick leaves text_px alone */
    int seek_back_s;   /* how far L2 and R2 jump, BS_SEEK_STEP_MIN to BS_SEEK_STEP_MAX */
    int seek_forward_s;
    long long held_ms; /* how long the key that repeats has been held, 0 for a press */
    char address[48];  /* the console's address on the network, or "" */
    char message[160];
    char detail[200];
    int lang_choice;   /* the language picked: an index of i18n_langs, or -1 for the system's */
    int lang_system;   /* the system's language, an index of i18n_langs */
};

/* The system's language is taken to be the one in use (common/i18n.h). */
void ui_init(struct ui* u, const struct library* lib, int text_px, int enter_cross);

/* The language picked (an index of i18n_langs, or -1 for the system's)
   and the system's: the app shows in the language that results. */
void ui_set_language(struct ui* u, int choice, int system);

/* The language shown: an index of i18n_langs. */
int ui_language(const struct ui* u);

/* 1 when px is one of the offered text sizes. */
int ui_text_size_valid(int px);

/* After a scan: the focus goes to the file playing, or stays in range. */
void ui_library_changed(struct ui* u);

struct ui_action ui_key(struct ui* u, enum ui_key key);

/* A status from the service. */
void ui_status(struct ui* u, const struct bs_status* st);

/* The volume shown: the last one asked while the service catches up. */
int ui_volume(const struct ui* u);

/* The same for the microphone's volume. */
int ui_mic_volume(const struct ui* u);

/* A length of time in seconds as the app writes it: "45 s", "2 min",
   "1 min 30 s", in the language shown. */
void ui_duration(char* out, size_t n, int seconds);

/* The labels of the footer hints shown now (at most max); their count. */
size_t ui_hint_labels(const struct ui* u, const char** out, size_t max);

void ui_draw(struct ui* u, struct canvas* c);

#endif
