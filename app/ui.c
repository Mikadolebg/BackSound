#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "font.h"
#include "i18n.h"
#include "ui_parts.h"

static const int kTextSizes[] = {30, 33, 36};
#define TEXT_SIZE_COUNT (int)(sizeof(kTextSizes) / sizeof(kTextSizes[0]))

#define DEFAULT_VOLUME 70
#define DEFAULT_MIC_VOLUME 100

/* ------------------------------------------------------------------ */
/* State and buttons                                                   */

void ui_init(struct ui* u, const struct library* lib, int text_px, int enter_cross)
{
    memset(u, 0, sizeof(*u));
    u->lib = lib;
    u->text_px = ui_text_size_valid(text_px) ? text_px : UI_TEXT_DEFAULT;
    u->enter_cross = enter_cross;
    u->screen = UI_STARTING;
    u->volume_target = -1;
    u->mic_volume_target = -1;
    u->volume_step = UI_VOLUME_STEP_DEFAULT;
    u->mic_volume_step = UI_VOLUME_STEP_DEFAULT;
    u->seek_back_s = BS_SEEK_STEP_DEFAULT;
    u->seek_forward_s = BS_SEEK_STEP_DEFAULT;
    u->lang_choice = -1;
    u->lang_system = i18n_in_use();
}

void ui_duration(char* out, size_t n, int seconds)
{
    if(seconds < 60)
        snprintf(out, n, T("unit.seconds"), seconds);
    else if(seconds % 60 == 0)
        snprintf(out, n, T("unit.minutes"), seconds / 60);
    else
        snprintf(out, n, T("unit.minutes_seconds"), seconds / 60, seconds % 60);
}

int ui_language(const struct ui* u)
{
    return u->lang_choice >= 0 ? u->lang_choice : u->lang_system;
}

void ui_set_language(struct ui* u, int choice, int system)
{
    int count = (int)i18n_lang_count;
    u->lang_choice = choice >= 0 && choice < count ? choice : -1;
    u->lang_system = system >= 0 && system < count ? system : 0;
    int lang = ui_language(u);
    i18n_use(lang);
    font_prefer(i18n_langs[lang].code);
}

int ui_text_size_valid(int px)
{
    for(int i = 0; i < TEXT_SIZE_COUNT; i++)
        if(kTextSizes[i] == px)
            return 1;
    return 0;
}

static int current_track(const struct ui* u)
{
    if(!u->have_status || u->st.state == BS_STATE_STOPPED || !u->st.path[0])
        return -1;
    return (int)library_find(u->lib, u->st.path);
}

int ui_file_loaded(const struct ui* u)
{
    return u->have_status && u->st.state != BS_STATE_STOPPED && u->st.path[0];
}

int ui_mic_shown(const struct ui* u)
{
    return u->have_status && u->st.mic_enabled && u->st.web_port;
}

int ui_focus_is_current(const struct ui* u)
{
    return u->lib->count && current_track(u) == (int)u->focus;
}

void ui_status(struct ui* u, const struct bs_status* st)
{
    u->st = *st;
    u->have_status = 1;
    if(u->volume_target == (int)st->volume)
        u->volume_target = -1;
    if(u->mic_volume_target == (int)st->mic_volume)
        u->mic_volume_target = -1;
}

int ui_volume(const struct ui* u)
{
    if(u->volume_target >= 0)
        return u->volume_target;
    return u->have_status ? (int)u->st.volume : DEFAULT_VOLUME;
}

void ui_library_changed(struct ui* u)
{
    int cur = current_track(u);
    if(cur >= 0)
        u->focus = (size_t)cur;
    else if(u->focus >= u->lib->count)
        u->focus = u->lib->count ? u->lib->count - 1 : 0;
    u->top = 0;
}

int ui_mic_volume(const struct ui* u)
{
    if(u->mic_volume_target >= 0)
        return u->mic_volume_target;
    return u->have_status ? (int)u->st.mic_volume : DEFAULT_MIC_VOLUME;
}

/* ←/→ for the volume, the right stick sideways for the microphone's,
   each by its own step: each step goes on from the last volume asked
   (*target), so that a held direction keeps moving while the service's
   answers lag behind. */
static struct ui_action volume_step(int from, int step, int* target, uint32_t cmd, int dir)
{
    int to = from + dir * step;
    to = to < 0 ? 0 : to > 100 ? 100 : to;
    if(to == from)
        return ui_act(UA_NONE, 0);
    *target = to;
    return ui_command(cmd, to, NULL);
}

static struct ui_action zoom(struct ui* u, int dir)
{
    if(u->zoom_locked)
        return ui_act(UA_NONE, 0);
    int i = 0;
    while(i < TEXT_SIZE_COUNT - 1 && kTextSizes[i] != u->text_px)
        i++;
    if(i + dir < 0 || i + dir >= TEXT_SIZE_COUNT)
        return ui_act(UA_NONE, 0);
    u->text_px = kTextSizes[i + dir];
    return ui_act(UA_TEXT_SIZE, u->text_px);
}

struct ui_action ui_key(struct ui* u, enum ui_key key)
{
    int confirm = key == (u->enter_cross ? KEY_CROSS : KEY_CIRCLE);
    int back = key == (u->enter_cross ? KEY_CIRCLE : KEY_CROSS);
    if(key == KEY_ZOOM_IN || key == KEY_ZOOM_OUT)
        return zoom(u, key == KEY_ZOOM_IN ? 1 : -1);
    if(u->screen == UI_FAILED)
        return confirm ? ui_act(UA_RETRY, 0) : ui_act(UA_NONE, 0);
    if(u->screen != UI_LIBRARY)
        return ui_act(UA_NONE, 0);
    if(u->options_open)
        return settings_key(u, key, confirm, back);
    if(key == KEY_OPTIONS)
    {
        u->options_open = 1;
        u->options_focus = 0;
        u->options_top = 0;
        return ui_act(UA_REDRAW, 0);
    }
    /* The keys that act on the loaded file do nothing without one: their
       hints are not shown either (app/footer.c). The back button stops. */
    int loaded = ui_file_loaded(u);
    if(back)
        return loaded ? ui_command(BS_CMD_STOP, 0, NULL) : ui_act(UA_NONE, 0);
    switch(key)
    {
    case KEY_UP:
        if(u->focus > 0)
        {
            u->focus--;
            return ui_act(UA_REDRAW, 0);
        }
        return ui_act(UA_NONE, 0);
    case KEY_DOWN:
        if(u->focus + 1 < u->lib->count)
        {
            u->focus++;
            return ui_act(UA_REDRAW, 0);
        }
        return ui_act(UA_NONE, 0);
    case KEY_LEFT:
    case KEY_RIGHT:
        return volume_step(ui_volume(u), u->volume_step, &u->volume_target, BS_CMD_VOLUME, key == KEY_LEFT ? -1 : 1);
    case KEY_MIC_DOWN:
    case KEY_MIC_UP:
        if(!ui_mic_shown(u))
            return ui_act(UA_NONE, 0);
        return volume_step(ui_mic_volume(u), u->mic_volume_step, &u->mic_volume_target, BS_CMD_MIC_VOLUME,
                           key == KEY_MIC_DOWN ? -1 : 1);
    case KEY_SQUARE:
        return loaded ? ui_command(BS_CMD_TOGGLE_PAUSE, 0, NULL) : ui_act(UA_NONE, 0);
    case KEY_L1:
    case KEY_R1:
        return loaded ? ui_command(BS_CMD_SKIP, key == KEY_L1 ? -1 : 1, NULL) : ui_act(UA_NONE, 0);
    case KEY_L2:
    case KEY_R2:
        return loaded ? ui_command(BS_CMD_SEEK, 1000 * (key == KEY_L2 ? -u->seek_back_s : u->seek_forward_s), NULL)
                      : ui_act(UA_NONE, 0);
    case KEY_R3:
        return ui_mic_shown(u) ? ui_command(BS_CMD_MIC_MUTE, u->st.mic_muted ? 0 : 1, NULL) : ui_act(UA_NONE, 0);
    default:
        break;
    }
    if(!confirm)
        return ui_act(UA_NONE, 0);
    if(!u->lib->count)
        return ui_act(UA_RESCAN, 0);
    const struct track* t = &u->lib->items[u->focus];
    /* The focused file is the loaded one: ✕ pauses and resumes it, as □. */
    if(ui_focus_is_current(u))
        return ui_command(BS_CMD_TOGGLE_PAUSE, 0, NULL);
    return ui_command(BS_CMD_PLAY, 0, t->path);
}

/* ------------------------------------------------------------------ */
/* Pieces                                                              */

static void fmt_time(char* out, size_t n, int64_t ms)
{
    int64_t s = ms < 0 ? 0 : ms / 1000;
    if(s >= 3600)
        snprintf(out, n, "%d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
    else
        snprintf(out, n, "%d:%02d", (int)(s / 60), (int)(s % 60));
}

static void play_icon(struct canvas* c, float cx, float cy, float r, color_t col)
{
    float p[6] = {cx - r * 0.45f, cy - r * 0.6f, cx + r * 0.62f, cy, cx - r * 0.45f, cy + r * 0.6f};
    canvas_polygon(c, p, 3, col);
}

static void pause_icon(struct canvas* c, float cx, float cy, float r, color_t col)
{
    canvas_round_rect(c, cx - r * 0.5f, cy - r * 0.55f, r * 0.32f, r * 1.1f, r * 0.06f, col);
    canvas_round_rect(c, cx + r * 0.18f, cy - r * 0.55f, r * 0.32f, r * 1.1f, r * 0.06f, col);
}

static void stop_icon(struct canvas* c, float cx, float cy, float r, color_t col)
{
    canvas_round_rect(c, cx - r * 0.45f, cy - r * 0.45f, r * 0.9f, r * 0.9f, r * 0.1f, col);
}

/* An arc of radius r from angle a0 to a1 (radians, clockwise on screen),
   as short lines of thickness t. */
static void arc(struct canvas* c, float cx, float cy, float r, float a0, float a1, float t, color_t col)
{
    enum { STEPS = 10 };
    float px = cx + r * cosf(a0), py = cy + r * sinf(a0);
    for(int i = 1; i <= STEPS; i++)
    {
        float a = a0 + (a1 - a0) * i / STEPS;
        float x = cx + r * cosf(a), y = cy + r * sinf(a);
        canvas_line(c, px, py, x, y, t, col);
        px = x;
        py = y;
    }
}

/* A loudspeaker of height s centred on (cx, cy). */
static void speaker_icon(struct canvas* c, float cx, float cy, float s, color_t col)
{
    canvas_round_rect(c, cx - s * 0.46f, cy - s * 0.16f, s * 0.24f, s * 0.32f, s * 0.04f, col);
    float cone[8] = {cx - s * 0.24f, cy - s * 0.16f, cx + s * 0.08f, cy - s * 0.44f,
                     cx + s * 0.08f, cy + s * 0.44f, cx - s * 0.24f, cy + s * 0.16f};
    canvas_polygon(c, cone, 4, col);
    arc(c, cx + s * 0.08f, cy, s * 0.34f, -0.9f, 0.9f, s * 0.08f, col);
}

/* A microphone of height s centred on (cx, cy), crossed out in red when
   muted. */
static void mic_icon(struct canvas* c, float cx, float cy, float s, color_t col, int muted)
{
    float w = s * 0.3f, t = s * 0.07f;
    canvas_round_rect(c, cx - w / 2, cy - s * 0.48f, w, s * 0.56f, w / 2, col);
    arc(c, cx, cy - s * 0.04f, s * 0.26f, 0.0f, 3.14159f, t, col);
    canvas_line(c, cx, cy + s * 0.22f, cx, cy + s * 0.4f, t, col);
    canvas_line(c, cx - s * 0.16f, cy + s * 0.43f, cx + s * 0.16f, cy + s * 0.43f, t, col);
    if(muted)
        canvas_line(c, cx - s * 0.36f, cy - s * 0.44f, cx + s * 0.36f, cy + s * 0.44f, s * 0.09f, C_ERROR);
}

/* A level of the card: text from x, then its bar ending at right. */
static void draw_level(const struct ui* u, struct canvas* c, int x, int right, int bar_w, int y, const char* text,
                       int percent)
{
    font_draw(c, FONT_REGULAR, Z(u, 24), x, y, text, C_TEXT);
    canvas_round_rect(c, right - bar_w, y - Z(u, 12), bar_w, Z(u, 8), Z(u, 4), C_TRACK);
    canvas_round_rect(c, right - bar_w, y - Z(u, 12), bar_w * percent / 100, Z(u, 8), Z(u, 4), C_ACCENT);
}

/* Three bars, the "now playing" mark of a list row. */
static void bars_icon(struct canvas* c, float x, float base, float h, color_t col)
{
    static const float k[3] = {0.55f, 1.0f, 0.75f};
    float w = h * 0.22f;
    for(int i = 0; i < 3; i++)
        canvas_round_rect(c, x + i * w * 1.6f, base - h * k[i], w, h * k[i], w * 0.3f, col);
}

static void draw_header(const struct ui* u, struct canvas* c)
{
    int base = SAFE_Y + Z(u, 42);
    int px = Z(u, 24);
    font_draw(c, FONT_MEDIUM, Z(u, 46), SAFE_X, base, "BackSound", C_TEXT);
    /* The tagline leaves room for the count of files on its right. */
    char count[48] = "";
    if(u->screen == UI_LIBRARY)
        snprintf(count, sizeof(count), T("app.file_count"), u->lib->count);
    int count_w = font_width(FONT_REGULAR, px, count);
    font_draw_fit(c, FONT_REGULAR, px, SAFE_X, base + Z(u, 36), SAFE_W - count_w - Z(u, 40), T("app.tagline"),
                  C_TEXT2);
    if(u->screen != UI_LIBRARY && u->screen != UI_SCANNING)
        return;
    const char* state = u->service_up ? T("app.service_running") : T("app.service_stopped");
    int w = font_width(FONT_REGULAR, px, state);
    int x = SAFE_X + SAFE_W - w;
    canvas_circle(c, x - Z(u, 18), base - Z(u, 8), Z(u, 7), u->service_up ? C_GOOD : C_ERROR);
    font_draw(c, FONT_REGULAR, px, x, base, state, C_TEXT);
    font_draw(c, FONT_REGULAR, px, SAFE_X + SAFE_W - count_w, base + Z(u, 36), count, C_TEXT2);
}

static int header_bottom(const struct ui* u)
{
    return SAFE_Y + Z(u, 96);
}

/* The message describing the status error; 0 if none. */
static int status_message(const struct bs_status* st, char* out, size_t n)
{
    switch(st->error_site)
    {
    case BS_ERR_OPEN:
        snprintf(out, n, T("error.open"), (int)st->error);
        return 1;
    case BS_ERR_FORMAT:
        snprintf(out, n, "%s", T("error.format"));
        return 1;
    case BS_ERR_READ:
        snprintf(out, n, T("error.read"), (int)st->error);
        return 1;
    case BS_ERR_DECODER:
        snprintf(out, n, T("error.decoder"), (unsigned)st->error);
        return 1;
    case BS_ERR_AUDIO_OUT:
        snprintf(out, n, T("error.audio_out"), (unsigned)st->error);
        return 1;
    default:
        return 0;
    }
}

/* Right-aligned at `right`, cut with an ellipsis past max_w. */
static void draw_right(struct canvas* c, int style, int px, int right, int y, int max_w, const char* text, color_t col)
{
    int w = font_width(style, px, text);
    if(w > max_w)
        w = max_w;
    font_draw_fit(c, style, px, right - w, y, max_w, text, col);
}

static const char* file_name(const char* path)
{
    const char* s = strrchr(path, '/');
    return s ? s + 1 : path;
}

/* The card's right column: the volume, and the microphone's under it
   while it is on, each with its icon, its level and its bar, in columns;
   the repeat mode below. The microphone's icon is blue while it is heard,
   crossed out while muted. */
static void draw_levels(const struct ui* u, struct canvas* c, int top, int right, int col_w)
{
    const struct bs_status* st = &u->st;
    int rpx = Z(u, 24);
    int bar_w = Z(u, 120);
    int mic = ui_mic_shown(u);
    char volume[64], mic_volume[64];
    snprintf(volume, sizeof(volume), T("card.volume"), ui_volume(u));
    snprintf(mic_volume, sizeof(mic_volume), T("card.mic_volume"), (unsigned)ui_mic_volume(u));
    int text_w = font_width(FONT_REGULAR, rpx, volume);
    if(mic && font_width(FONT_REGULAR, rpx, mic_volume) > text_w)
        text_w = font_width(FONT_REGULAR, rpx, mic_volume);
    int text_x = right - bar_w - Z(u, 16) - text_w;
    float icon_x = text_x - Z(u, 22), icon_s = Z(u, 26);
    int y = top + Z(u, 44);
    speaker_icon(c, icon_x, y - rpx * 0.35f, icon_s, C_TEXT2);
    draw_level(u, c, text_x, right, bar_w, y, volume, ui_volume(u));
    if(mic)
    {
        y += Z(u, 34);
        mic_icon(c, icon_x, y - rpx * 0.35f, icon_s, st->mic_live && !st->mic_muted ? C_ACCENT : C_TEXT2,
                 (int)st->mic_muted);
        draw_level(u, c, text_x, right, bar_w, y, mic_volume, ui_mic_volume(u));
    }
    static const char* const kRepeat[] = {"card.repeat_off", "card.repeat_track", "card.repeat_folder"};
    const char* repeat = T(kRepeat[u->have_status && st->repeat < 3 ? st->repeat : 0]);
    draw_right(c, FONT_REGULAR, rpx, right, y + Z(u, 34), col_w, repeat, C_TEXT2);
}

/* The progress bar over [left, right], the times under it and the
   status's error between them. */
static void draw_progress(const struct ui* u, struct canvas* c, int top, int left, int right, int has_track)
{
    const struct bs_status* st = &u->st;
    int rpx = Z(u, 24);
    int bw = right - left, by = top + Z(u, 132);
    canvas_round_rect(c, left, by, bw, Z(u, 8), Z(u, 4), C_TRACK);
    int64_t pos = has_track ? st->position_ms : 0, dur = has_track ? st->duration_ms : 0;
    if(dur > 0)
    {
        int fill = (int)((int64_t)bw * (pos > dur ? dur : pos) / dur);
        canvas_round_rect(c, left, by, fill, Z(u, 8), Z(u, 4), C_ACCENT);
        canvas_circle(c, left + fill, by + Z(u, 4), Z(u, 9), C_TEXT);
    }
    int ty = top + Z(u, 176);
    char t1[32], t2[32];
    fmt_time(t1, sizeof(t1), pos);
    font_draw(c, FONT_REGULAR, rpx, left, ty, t1, C_TEXT2);
    if(dur > 0)
    {
        fmt_time(t2, sizeof(t2), dur);
        font_draw(c, FONT_REGULAR, rpx, right - font_width(FONT_REGULAR, rpx, t2), ty, t2, C_TEXT2);
    }
    char line[256];
    if(u->have_status && status_message(st, line, sizeof(line)))
    {
        int mw = font_width(FONT_REGULAR, rpx, line);
        int room = bw - Z(u, 300);
        int mx = left + (bw - (mw < room ? mw : room)) / 2;
        font_draw_fit(c, FONT_REGULAR, rpx, mx, ty, room, line, C_ERROR);
    }
}

static void draw_now_playing(const struct ui* u, struct canvas* c, int top, int h)
{
    canvas_round_rect(c, SAFE_X, top, SAFE_W, h, Z(u, 18), C_CARD);
    const struct bs_status* st = &u->st;
    /* A file that stopped on an error stays named, next to its error. */
    int failed = u->have_status && st->state == BS_STATE_STOPPED && st->path[0] && st->error_site != BS_ERR_NONE;
    int has_track = u->have_status && st->path[0] && (st->state != BS_STATE_STOPPED || failed);
    float icx = SAFE_X + Z(u, 64), icy = top + Z(u, 70), ir = Z(u, 36);
    int playing = has_track && st->state == BS_STATE_PLAYING;
    canvas_circle(c, icx, icy, ir, playing ? C_ACCENT : C_NEUTRAL);
    if(!has_track || failed)
        stop_icon(c, icx, icy, ir * 0.7f, C_TEXT);
    else if(playing)
        play_icon(c, icx + ir * 0.06f, icy, ir * 0.8f, C_TEXT);
    else
        pause_icon(c, icx, icy, ir * 0.8f, C_TEXT);

    int right = SAFE_X + SAFE_W - Z(u, 32);
    int col_w = Z(u, 430);
    draw_levels(u, c, top, right, col_w);

    /* Title and subtitle. */
    int tx = SAFE_X + Z(u, 128);
    int tw = right - col_w - Z(u, 24) - tx;
    if(has_track)
    {
        long idx = library_find(u->lib, st->path);
        const char* title = idx >= 0 ? u->lib->items[idx].title : file_name(st->path);
        const char* sub = idx >= 0 ? u->lib->items[idx].subtitle : "";
        font_draw_fit(c, FONT_MEDIUM, Z(u, 32), tx, top + Z(u, 58), tw, title, C_TEXT);
        font_draw_fit(c, FONT_REGULAR, Z(u, 24), tx, top + Z(u, 94), tw,
                      failed ? T("card.stopped") : st->state == BS_STATE_PAUSED ? T("card.paused") : sub, C_TEXT2);
    }
    else
    {
        font_draw_fit(c, FONT_MEDIUM, Z(u, 32), tx, top + Z(u, 58), tw, T("card.nothing"), C_TEXT);
        font_draw_fit(c, FONT_REGULAR, Z(u, 24), tx, top + Z(u, 94), tw, T("card.pick"), C_TEXT2);
    }
    draw_progress(u, c, top, tx, right, has_track);
}

static void draw_track_row(const struct ui* u, struct canvas* c, size_t i, int y, int h, int w)
{
    const struct track* t = &u->lib->items[i];
    int focused = i == u->focus;
    int current = current_track(u) == (int)i;
    if(focused)
    {
        canvas_round_rect(c, SAFE_X, y, w, h, Z(u, 14), C_FOCUS_TINT);
        canvas_round_frame(c, SAFE_X, y, w, h, Z(u, 14), Z(u, 3), C_FOCUS);
    }
    int base1 = y + Z(u, 34), base2 = y + Z(u, 64);
    if(current)
    {
        if(u->st.state == BS_STATE_PLAYING)
            bars_icon(c, SAFE_X + Z(u, 20), base1, Z(u, 24), C_ACCENT);
        else
            pause_icon(c, SAFE_X + Z(u, 32), base1 - Z(u, 10), Z(u, 16), C_ACCENT);
    }
    int px2 = Z(u, 24);
    int right = SAFE_X + w - Z(u, 20);
    char dur[32] = "";
    if(t->duration_ms)
        fmt_time(dur, sizeof(dur), t->duration_ms);
    int dw = font_width(FONT_REGULAR, px2, dur);
    font_draw(c, FONT_REGULAR, px2, right - dw, base1, dur, C_TEXT2);
    int badge = 0;
    if(t->on_usb)
    {
        int bw = font_width(FONT_MEDIUM, Z(u, 18), "USB") + Z(u, 16);
        int bx = right - dw - Z(u, 16) - bw;
        canvas_round_rect(c, bx, base1 - Z(u, 22), bw, Z(u, 28), Z(u, 6), C_NEUTRAL);
        font_draw(c, FONT_MEDIUM, Z(u, 18), bx + Z(u, 8), base1 - Z(u, 2), "USB", C_TEXT);
        badge = bw + Z(u, 16);
    }
    int tx = SAFE_X + Z(u, 64);
    int tw = right - dw - badge - Z(u, 24) - tx;
    font_draw_fit(c, FONT_REGULAR, u->text_px, tx, base1, tw, t->title, current ? C_ACCENT : C_TEXT);
    font_draw_fit(c, FONT_REGULAR, px2, tx, base2, right - tx, t->subtitle, C_TEXT2);
}

static void draw_list(struct ui* u, struct canvas* c, int top, int bottom)
{
    int row_h = Z(u, 80);
    int rows = (bottom - top) / row_h;
    if(rows < 1)
        rows = 1;
    size_t n = u->lib->count;
    if(u->focus < u->top)
        u->top = u->focus;
    if(u->focus >= u->top + (size_t)rows)
        u->top = u->focus - (size_t)rows + 1;
    if(u->top + (size_t)rows > n)
        u->top = n > (size_t)rows ? n - (size_t)rows : 0;
    int scroll = n > (size_t)rows;
    int w = SAFE_W - (scroll ? Z(u, 28) : 0);
    for(int r = 0; r < rows && u->top + (size_t)r < n; r++)
        draw_track_row(u, c, u->top + (size_t)r, top + r * row_h, row_h - Z(u, 6), w);
    if(scroll)
    {
        int sx = SAFE_X + SAFE_W - Z(u, 8);
        int sh = rows * row_h - Z(u, 6);
        canvas_round_rect(c, sx, top, Z(u, 8), sh, Z(u, 4), C_TRACK);
        int th = sh * rows / (int)n;
        if(th < Z(u, 40))
            th = Z(u, 40);
        int ty = top + (int)((int64_t)(sh - th) * (int64_t)u->top / (int64_t)(n - (size_t)rows));
        canvas_round_rect(c, sx, ty, Z(u, 8), th, Z(u, 4), C_TEXT2);
    }
}

static void draw_centred(struct canvas* c, int style, int px, int y, const char* text, color_t col)
{
    int w = font_width(style, px, text);
    font_draw_fit(c, style, px, SAFE_X + (SAFE_W - (w < SAFE_W ? w : SAFE_W)) / 2, y, SAFE_W, text, col);
}

static void draw_empty(const struct ui* u, struct canvas* c, int top, int bottom)
{
    int cy = (top + bottom) / 2;
    float r = Z(u, 44);
    canvas_circle(c, SAFE_X + SAFE_W / 2, cy - Z(u, 90), r, C_NEUTRAL);
    /* A folder: its tab, then its body. */
    float fx = SAFE_X + SAFE_W / 2 - r * 0.5f, fy = cy - Z(u, 90) - r * 0.3f;
    canvas_round_rect(c, fx, fy, r * 0.42f, r * 0.24f, r * 0.06f, C_TEXT);
    canvas_round_rect(c, fx, fy + r * 0.14f, r, r * 0.64f, r * 0.08f, C_TEXT);
    draw_centred(c, FONT_MEDIUM, Z(u, 36), cy + Z(u, 6), T("empty.title"), C_TEXT);
    draw_centred(c, FONT_REGULAR, Z(u, 26), cy + Z(u, 52), T("empty.line1"), C_TEXT2);
    draw_centred(c, FONT_REGULAR, Z(u, 26), cy + Z(u, 88), T("empty.line2"), C_TEXT2);
    /* The remote control page takes files too. */
    char line[256];
    if(u->have_status && u->st.web_port)
        snprintf(line, sizeof(line), T("empty.line3_on"), u->address[0] ? u->address : T("settings.address_unknown"),
                 (unsigned)u->st.web_port);
    else
        snprintf(line, sizeof(line), "%s", T("empty.line3_off"));
    draw_centred(c, FONT_REGULAR, Z(u, 26), cy + Z(u, 124), line, C_TEXT2);
}

/* The app's icon (tools/make_icon.py): the play disc and its two waves. */
static void draw_logo(const struct ui* u, struct canvas* c, float cx, float cy)
{
    float r = Z(u, 64);
    canvas_ring(c, cx, cy, r * 1.55f, r * 0.048f, RGBA(0x3d, 0x8b, 0xff, 0x28));
    canvas_ring(c, cx, cy, r * 1.3f, r * 0.048f, RGBA(0x3d, 0x8b, 0xff, 0x46));
    canvas_circle(c, cx, cy, r, C_ACCENT);
    play_icon(c, cx + r * 0.08f, cy, r * 0.78f, C_TEXT);
}

static void draw_starting(const struct ui* u, struct canvas* c)
{
    int cy = SAFE_Y + SAFE_H / 2;
    draw_logo(u, c, SAFE_X + SAFE_W / 2, cy - Z(u, 120));
    draw_centred(c, FONT_MEDIUM, Z(u, 52), cy + Z(u, 30), "BackSound", C_TEXT);
    draw_centred(c, FONT_REGULAR, Z(u, 28), cy + Z(u, 80), u->message, C_TEXT2);
}

static void draw_failed(const struct ui* u, struct canvas* c, int footer_top)
{
    int cy = (SAFE_Y + footer_top) / 2;
    float r = Z(u, 48);
    float cx = SAFE_X + SAFE_W / 2;
    canvas_circle(c, cx, cy - Z(u, 100), r, C_ERROR);
    canvas_round_rect(c, cx - r * 0.09f, cy - Z(u, 100) - r * 0.55f, r * 0.18f, r * 0.7f, r * 0.09f, C_TEXT);
    canvas_circle(c, cx, cy - Z(u, 100) + r * 0.45f, r * 0.11f, C_TEXT);
    draw_centred(c, FONT_MEDIUM, Z(u, 38), cy + Z(u, 10), u->message, C_TEXT);
    draw_centred(c, FONT_REGULAR, Z(u, 26), cy + Z(u, 58), u->detail, C_TEXT2);
}

void ui_draw(struct ui* u, struct canvas* c)
{
    canvas_gradient(c, C_BG_TOP, C_BG_BOTTOM);
    if(u->screen == UI_STARTING)
    {
        draw_starting(u, c);
        return;
    }
    draw_header(u, c);
    int footer_top = footer_draw(u, c);
    if(u->screen == UI_FAILED)
    {
        draw_failed(u, c, footer_top);
        return;
    }
    /* The card keeps a clear gap above the hints. */
    int card_h = Z(u, 200);
    int card_top = footer_top - Z(u, 40) - card_h;
    int list_top = header_bottom(u) + Z(u, 12);
    int list_bottom = card_top - Z(u, 18);
    if(u->screen == UI_SCANNING)
        draw_centred(c, FONT_REGULAR, Z(u, 30), (list_top + list_bottom) / 2, T("app.scanning"), C_TEXT2);
    else if(!u->lib->count)
        draw_empty(u, c, list_top, list_bottom);
    else
        draw_list(u, c, list_top, list_bottom);
    draw_now_playing(u, c, card_top, card_h);
    if(u->options_open)
    {
        settings_draw(u, c, footer_top - Z(u, 16));
        /* The footer stays readable above the dimmed screen. */
        footer_draw(u, c);
    }
}
