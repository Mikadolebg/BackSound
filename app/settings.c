#include <stdio.h>

#include "font.h"
#include "i18n.h"
#include "ui_parts.h"

/* The settings panel of app/ui.c (OPTIONS): its rows, what their keys do,
   and how it is drawn over the dimmed screen. */

/* The rows, in the order shown: the language first, the easiest to find. */
enum option
{
    OPT_LANG,
    OPT_REPEAT,
    OPT_SEEK_BACK,
    OPT_SEEK_FORWARD,
    OPT_VOLUME_STEP,
    OPT_MIC_VOLUME_STEP,
    OPT_WEB,
    OPT_MIC, /* only while the page runs: the microphone comes through it */
    OPT_ZOOM_LOCK,
    OPT_RESCAN,
    OPT_STOP,
    OPT_COUNT
};

/* What ←/→ and the confirm button do on a row. */
enum option_kind
{
    ROW_VALUE,  /* ←/→ go through values; confirming closes the panel */
    ROW_SWITCH, /* on or off: confirming turns it over, ← off, → on */
    ROW_ACTION  /* confirming acts */
};

/* By enum option: the label, the help line (NULL for those that say the
   page's address, written by option_help), the kind. */
static const struct
{
    const char* label;
    const char* help;
    enum option_kind kind;
} kOptions[OPT_COUNT] = {
    [OPT_LANG] = {"settings.language", "settings.language_help", ROW_VALUE},
    [OPT_REPEAT] = {"settings.repeat", "settings.repeat_help", ROW_VALUE},
    [OPT_SEEK_BACK] = {"settings.seek_back", "settings.seek_back_help", ROW_VALUE},
    [OPT_SEEK_FORWARD] = {"settings.seek_forward", "settings.seek_forward_help", ROW_VALUE},
    [OPT_VOLUME_STEP] = {"settings.volume_step", "settings.volume_step_help", ROW_VALUE},
    [OPT_MIC_VOLUME_STEP] = {"settings.mic_volume_step", "settings.mic_volume_step_help", ROW_VALUE},
    [OPT_WEB] = {"settings.web", NULL, ROW_SWITCH},
    [OPT_MIC] = {"settings.mic", NULL, ROW_SWITCH},
    [OPT_ZOOM_LOCK] = {"settings.zoom_lock", "settings.zoom_lock_help", ROW_SWITCH},
    [OPT_RESCAN] = {"settings.rescan", "settings.rescan_help", ROW_ACTION},
    [OPT_STOP] = {"settings.stop", "settings.stop_help", ROW_ACTION},
};

/* Shown for a value or a switch the service has not told yet. */
#define NO_VALUE "\xe2\x80\x94"

/* ←/→ on a jump: a second at a time. Held, the step grows: 5 s after
   SEEK_FASTER_MS, 10 s after SEEK_FASTEST_MS, the value landing on
   multiples of the step. */
#define SEEK_FASTER_MS  1500
#define SEEK_FASTEST_MS 4000

/* A switch's state; -1 before the service has told it. */
static int toggle_state(const struct ui* u, int row)
{
    if(row == OPT_ZOOM_LOCK)
        return u->zoom_locked;
    if(!u->have_status)
        return -1;
    return row == OPT_WEB ? u->st.web_port != 0 : (int)u->st.mic_enabled;
}

static struct ui_action set_toggle(struct ui* u, int row, int on)
{
    int now = toggle_state(u, row);
    if(now < 0 || now == on)
        return ui_act(UA_NONE, 0);
    if(row == OPT_WEB)
        return ui_command(BS_CMD_WEB, on, NULL);
    if(row == OPT_MIC)
        return ui_command(BS_CMD_MIC, on, NULL);
    u->zoom_locked = on;
    return ui_act(UA_ZOOM_LOCK, on);
}

/* The settings shown, in order, into rows. Their count. */
static int option_rows(const struct ui* u, int rows[OPT_COUNT])
{
    int n = 0;
    for(int row = 0; row < OPT_COUNT; row++)
        if(row != OPT_MIC || (u->have_status && u->st.web_port))
            rows[n++] = row;
    return n;
}

/* The row options_focus (a place among the rows shown) designates. */
static int focused_row(const struct ui* u)
{
    int rows[OPT_COUNT];
    int n = option_rows(u, rows);
    return rows[u->options_focus < n ? u->options_focus : n - 1];
}

/* ←/→ on the language: the system's, then each language in turn. */
static struct ui_action language_step(struct ui* u, int step)
{
    int count = (int)i18n_lang_count + 1;
    int next = (u->lang_choice + 1 + step + count) % count - 1;
    ui_set_language(u, next, u->lang_system);
    return ui_act(UA_LANGUAGE, next);
}

/* ←/→ on a volume step: one percent a press; held, it repeats. */
static struct ui_action volume_step_change(int* setting, int step)
{
    int next = *setting + step;
    if(next < UI_VOLUME_STEP_MIN || next > UI_VOLUME_STEP_MAX)
        return ui_act(UA_NONE, 0);
    *setting = next;
    return ui_act(UA_VOLUME_STEP, next);
}

static struct ui_action seek_step_change(int* setting, int dir, long long held_ms)
{
    int step = held_ms >= SEEK_FASTEST_MS ? 10 : held_ms >= SEEK_FASTER_MS ? 5 : 1;
    int next = dir > 0 ? (*setting / step + 1) * step : (*setting - 1) / step * step;
    if(next < BS_SEEK_STEP_MIN)
        next = BS_SEEK_STEP_MIN;
    if(next > BS_SEEK_STEP_MAX)
        next = BS_SEEK_STEP_MAX;
    if(next == *setting)
        return ui_act(UA_NONE, 0);
    *setting = next;
    return ui_act(UA_SEEK_STEPS, 0);
}

/* ←/→ (step -1 or 1) on a value row. */
static struct ui_action value_change(struct ui* u, int row, int step)
{
    switch(row)
    {
    case OPT_LANG:
        return language_step(u, step);
    case OPT_REPEAT:
        if(!u->have_status)
            return ui_act(UA_NONE, 0);
        return ui_command(BS_CMD_REPEAT, (int32_t)((u->st.repeat + 3 + step) % 3), NULL);
    case OPT_SEEK_BACK:
        return seek_step_change(&u->seek_back_s, step, u->held_ms);
    case OPT_SEEK_FORWARD:
        return seek_step_change(&u->seek_forward_s, step, u->held_ms);
    case OPT_VOLUME_STEP:
        return volume_step_change(&u->volume_step, step);
    default:
        return volume_step_change(&u->mic_volume_step, step);
    }
}

/* A value applies as soon as ←/→ change it, as in the system's settings:
   validating a value row closes the settings, like going back. */
struct ui_action settings_key(struct ui* u, enum ui_key key, int confirm, int back)
{
    int rows[OPT_COUNT];
    int n = option_rows(u, rows);
    int row = focused_row(u);
    enum option_kind kind = kOptions[row].kind;
    if(back || key == KEY_OPTIONS || (confirm && kind == ROW_VALUE))
    {
        u->options_open = 0;
        return ui_act(UA_REDRAW, 0);
    }
    if(key == KEY_UP && u->options_focus > 0)
    {
        u->options_focus--;
        return ui_act(UA_REDRAW, 0);
    }
    if(key == KEY_DOWN && u->options_focus < n - 1)
    {
        u->options_focus++;
        return ui_act(UA_REDRAW, 0);
    }
    int step = key == KEY_LEFT ? -1 : key == KEY_RIGHT ? 1 : 0;
    if(kind == ROW_SWITCH && (confirm || step))
        return set_toggle(u, row, confirm ? toggle_state(u, row) == 0 : step > 0);
    if(kind == ROW_VALUE && step)
        return value_change(u, row, step);
    if(kind == ROW_ACTION && confirm)
    {
        u->options_open = 0;
        return ui_act(row == OPT_RESCAN ? UA_RESCAN : UA_STOP_SERVICE, 0);
    }
    return ui_act(UA_NONE, 0);
}

int settings_value_row(const struct ui* u)
{
    return kOptions[focused_row(u)].kind == ROW_VALUE;
}

int settings_toggle_row(const struct ui* u)
{
    return kOptions[focused_row(u)].kind == ROW_SWITCH;
}

/* The help line under a setting. */
static const char* option_help(const struct ui* u, int row, char* buf, size_t n)
{
    if(kOptions[row].help)
        return T(kOptions[row].help);
    const char* address = u->address[0] ? u->address : T("settings.address_unknown");
    if(row == OPT_WEB)
    {
        /* The address to open, once the page runs. */
        if(!u->have_status || !u->st.web_port)
            return T("settings.web_help_off");
        snprintf(buf, n, T("settings.web_help_on"), address, (unsigned)u->st.web_port);
        return buf;
    }
    /* The microphone needs the secure page (https): the browser warns about
       the console's own certificate once. */
    if(!u->have_status || !u->st.mic_enabled)
        return T("settings.mic_help_off");
    snprintf(buf, n, T("settings.mic_help_on"), address, (unsigned)u->st.web_port);
    return buf;
}

/* The value ←/→ go through, or NULL for a row without one. */
static const char* option_value(const struct ui* u, int row, char* buf, size_t n)
{
    static const char* const kRepeat[] = {"settings.repeat_off", "settings.repeat_track", "settings.repeat_folder"};
    switch(row)
    {
    case OPT_LANG:
        if(u->lang_choice >= 0)
            return i18n_langs[u->lang_choice].name;
        snprintf(buf, n, T("settings.language_system"), i18n_langs[u->lang_system].name);
        return buf;
    case OPT_REPEAT:
        return u->have_status && u->st.repeat < 3 ? T(kRepeat[u->st.repeat]) : NO_VALUE;
    case OPT_SEEK_BACK:
    case OPT_SEEK_FORWARD:
        ui_duration(buf, n, row == OPT_SEEK_BACK ? u->seek_back_s : u->seek_forward_s);
        return buf;
    case OPT_VOLUME_STEP:
    case OPT_MIC_VOLUME_STEP:
        snprintf(buf, n, T("settings.percent"), row == OPT_VOLUME_STEP ? u->volume_step : u->mic_volume_step);
        return buf;
    default:
        return NULL;
    }
}

/* A switch with its right edge at right, centred on cy: the knob on the
   right and the track blue when on. A dash before the service has said
   which. Returns its left edge. */
static int draw_switch(const struct ui* u, struct canvas* c, int right, int cy, int state)
{
    if(state < 0)
    {
        int w = font_width(FONT_MEDIUM, u->text_px, NO_VALUE);
        font_draw(c, FONT_MEDIUM, u->text_px, right - w, centred_baseline(cy, u->text_px), NO_VALUE, C_TEXT);
        return right - w;
    }
    int w = Z(u, 64), h = Z(u, 34);
    int x = right - w;
    canvas_round_rect(c, x, cy - h / 2, w, h, h / 2.0f, state ? C_ACCENT : C_NEUTRAL);
    float knob = h / 2.0f - Z(u, 4);
    canvas_circle(c, state ? x + w - h / 2.0f : x + h / 2.0f, cy, knob, C_TEXT);
    return x;
}

/* A row of height ih (88 at 30-pixel text, less when the rows are
   tightened): its text keeps its place in it. */
static void draw_option(const struct ui* u, struct canvas* c, int row, int focused, int ix, int iy, int iw, int ih)
{
    int label_y = iy + ih * 40 / 88, help_y = iy + ih * 74 / 88;
    if(focused)
    {
        canvas_round_rect(c, ix, iy, iw, ih, Z(u, 14), C_FOCUS_TINT);
        canvas_round_frame(c, ix, iy, iw, ih, Z(u, 14), Z(u, 3), C_FOCUS);
    }
    char help[256], value_buf[96];
    const char* value = option_value(u, row, value_buf, sizeof(value_buf));
    int label_w = iw - Z(u, 40);
    if(value)
    {
        int vw = font_width(FONT_MEDIUM, u->text_px, value);
        int vx = ix + iw - Z(u, 56) - vw;
        font_draw(c, FONT_MEDIUM, u->text_px, vx, label_y, value, C_TEXT);
        float ty = iy + ih * 30 / 88;
        ui_triangle(c, vx - Z(u, 22), ty, Z(u, 8), 3, C_TEXT2);
        ui_triangle(c, ix + iw - Z(u, 34), ty, Z(u, 8), 1, C_TEXT2);
        label_w = vx - Z(u, 48) - (ix + Z(u, 20));
    }
    else if(kOptions[row].kind == ROW_SWITCH)
    {
        int left = draw_switch(u, c, ix + iw - Z(u, 24), label_y - u->text_px * 35 / 100, toggle_state(u, row));
        label_w = left - Z(u, 24) - (ix + Z(u, 20));
    }
    font_draw_fit(c, FONT_REGULAR, u->text_px, ix + Z(u, 20), label_y, label_w, T(kOptions[row].label),
                  row == OPT_STOP ? C_ERROR : C_TEXT);
    font_draw_fit(c, FONT_REGULAR, Z(u, 22), ix + Z(u, 20), help_y, iw - Z(u, 40),
                  option_help(u, row, help, sizeof(help)), C_TEXT2);
}

/* The rows that fit in room, and their height: 96 (at 30-pixel text),
   down to 80 when that holds them all; past that, as many as fit at 96,
   and the panel scrolls with the focus. */
static int rows_shown(const struct ui* u, int n, int room, int* item_h)
{
    *item_h = Z(u, 96);
    if(n * *item_h <= room)
        return n;
    if(room / n >= Z(u, 80))
    {
        *item_h = room / n;
        return n;
    }
    int shown = room / *item_h;
    return shown < 1 ? 1 : shown;
}

void settings_draw(struct ui* u, struct canvas* c, int bottom)
{
    canvas_rect(c, 0, 0, c->w, c->h, C_DIM);
    int w = Z(u, 1040);
    if(w > SAFE_W)
        w = SAFE_W;
    int rows[OPT_COUNT];
    int n = option_rows(u, rows);
    int room = bottom - SAFE_Y, frame = Z(u, 110) + Z(u, 20), item_h;
    int shown = rows_shown(u, n, room - frame, &item_h);
    int focus = u->options_focus < n ? u->options_focus : n - 1;
    if(focus < u->options_top)
        u->options_top = focus;
    if(focus >= u->options_top + shown)
        u->options_top = focus - shown + 1;
    if(u->options_top > n - shown)
        u->options_top = n - shown;
    int h = frame + shown * item_h;
    int x = SAFE_X + (SAFE_W - w) / 2;
    int y = SAFE_Y + (room - h) / 2;
    canvas_round_rect(c, x, y, w, h, Z(u, 20), C_PANEL);
    font_draw_fit(c, FONT_MEDIUM, Z(u, 40), x + Z(u, 40), y + Z(u, 64), w - Z(u, 80), T("settings.title"), C_TEXT);
    for(int i = 0; i < shown; i++)
    {
        int r = u->options_top + i;
        draw_option(u, c, rows[r], r == focus, x + Z(u, 20), y + Z(u, 104) + i * item_h, w - Z(u, 40),
                    item_h - Z(u, 8));
    }
    if(shown < n)
    {
        /* Where the rows shown sit among all of them. */
        int track_y = y + Z(u, 104), track_h = shown * item_h - Z(u, 8);
        int thumb_h = track_h * shown / n;
        int thumb_y = track_y + (track_h - thumb_h) * u->options_top / (n - shown);
        canvas_round_rect(c, x + w - Z(u, 14), track_y, Z(u, 6), track_h, Z(u, 3), C_TRACK);
        canvas_round_rect(c, x + w - Z(u, 14), thumb_y, Z(u, 6), thumb_h, Z(u, 3), C_TEXT2);
    }
}
