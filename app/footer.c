#include <stdio.h>
#include <string.h>

#include "font.h"
#include "i18n.h"
#include "ui_parts.h"

/* The footer of the app's screens (app/ui.c): the controller's buttons,
   drawn, each with what it does now. On the list of files they keep fixed
   places in a grid; on the other screens they follow each other. */

#define FOOTER_ROWS   2  /* rows of hints at most */
#define HINT_SIZE_MIN 24 /* the smallest size the hints shrink to, as a text size */

static int footer_row_h(const struct ui* u)
{
    return Z(u, 50);
}

/* ------------------------------------------------------------------ */
/* Controller button glyphs                                            */

enum glyph
{
    G_CROSS,
    G_CIRCLE,
    G_SQUARE,
    G_L1,
    G_R1,
    G_L2,
    G_R2,
    G_OPTIONS,
    G_LEFT,
    G_RIGHT,
    G_LSTICK_SIDE, /* left stick, sideways */
    G_RSTICK_SIDE, /* right stick, sideways */
    G_RSTICK_UP,   /* right stick, up and down */
    G_R3
};

static const char* pill_text(enum glyph g)
{
    switch(g)
    {
    case G_R3: return "R3";
    case G_L1: return "L1";
    case G_R1: return "R1";
    case G_L2: return "L2";
    case G_R2: return "R2";
    case G_OPTIONS: return "OPTIONS";
    case G_LSTICK_SIDE: return "L";
    case G_RSTICK_SIDE: return "R";
    case G_RSTICK_UP: return "R";
    default: return NULL;
    }
}

static int glyph_size(int size)
{
    return S(size, 34);
}

static int glyph_width(int size, enum glyph g)
{
    int s = glyph_size(size);
    const char* t = pill_text(g);
    if(!t)
        return s;
    int w = font_width(FONT_MEDIUM, s * 46 / 100, t) + s * 6 / 10;
    if(g == G_RSTICK_UP)
        w += s * 4 / 10; /* room for the up and down marks */
    else if(g == G_LSTICK_SIDE || g == G_RSTICK_SIDE)
        w += s * 7 / 10; /* the left and right ones */
    return w < s ? s : w;
}

void ui_triangle(struct canvas* c, float cx, float cy, float r, int dir, color_t col)
{
    float p[6];
    switch(dir)
    {
    case 0: p[0] = cx; p[1] = cy - r; p[2] = cx + r; p[3] = cy + r * 0.7f; p[4] = cx - r; p[5] = cy + r * 0.7f; break;
    case 2: p[0] = cx; p[1] = cy + r; p[2] = cx - r; p[3] = cy - r * 0.7f; p[4] = cx + r; p[5] = cy - r * 0.7f; break;
    case 1: p[0] = cx + r; p[1] = cy; p[2] = cx - r * 0.7f; p[3] = cy + r; p[4] = cx - r * 0.7f; p[5] = cy - r; break;
    default: p[0] = cx - r; p[1] = cy; p[2] = cx + r * 0.7f; p[3] = cy - r; p[4] = cx + r * 0.7f; p[5] = cy + r; break;
    }
    canvas_polygon(c, p, 3, col);
}

/* Draws glyph g with its left edge at x, centred on cy; returns its width. */
static int draw_glyph(int size, struct canvas* c, enum glyph g, int x, int cy)
{
    float s = (float)glyph_size(size);
    int w = glyph_width(size, g);
    float cx = x + s / 2;
    const char* t = pill_text(g);
    if(t)
    {
        canvas_round_rect(c, x, cy - s / 2, w, s, s / 2, C_KEY);
        int px = (int)(s * 0.46f);
        int tx = x + (int)(s * 0.3f);
        font_draw(c, FONT_MEDIUM, px, tx, centred_baseline(cy, px), t, C_KEY_TEXT);
        if(g == G_RSTICK_UP)
        {
            float mx = x + w - s * 0.42f;
            ui_triangle(c, mx, cy - s * 0.17f, s * 0.12f, 0, C_KEY_TEXT);
            ui_triangle(c, mx, cy + s * 0.17f, s * 0.12f, 2, C_KEY_TEXT);
        }
        else if(g == G_LSTICK_SIDE || g == G_RSTICK_SIDE)
        {
            ui_triangle(c, x + w - s * 0.66f, cy, s * 0.13f, 3, C_KEY_TEXT);
            ui_triangle(c, x + w - s * 0.34f, cy, s * 0.13f, 1, C_KEY_TEXT);
        }
        return w;
    }
    canvas_circle(c, cx, cy, s / 2, C_KEY);
    switch(g)
    {
    case G_CROSS:
        canvas_line(c, cx - s * 0.2f, cy - s * 0.2f, cx + s * 0.2f, cy + s * 0.2f, s * 0.1f, C_CROSS);
        canvas_line(c, cx - s * 0.2f, cy + s * 0.2f, cx + s * 0.2f, cy - s * 0.2f, s * 0.1f, C_CROSS);
        break;
    case G_CIRCLE:
        canvas_ring(c, cx, cy, s * 0.25f, s * 0.09f, C_CIRCLE);
        break;
    case G_SQUARE:
        canvas_round_frame(c, cx - s * 0.22f, cy - s * 0.22f, s * 0.44f, s * 0.44f, s * 0.04f, s * 0.085f, C_SQUARE);
        break;
    case G_LEFT:
        ui_triangle(c, cx - s * 0.03f, cy, s * 0.2f, 3, C_KEY_TEXT);
        break;
    case G_RIGHT:
        ui_triangle(c, cx + s * 0.03f, cy, s * 0.2f, 1, C_KEY_TEXT);
        break;
    default:
        break;
    }
    return w;
}

/* A footer hint: one to three glyphs, then a label. */
struct hint
{
    enum glyph g[3];
    int n;
    const char* label;
};

static int hint_text_px(int size)
{
    return S(size, 26);
}

static int hint_width(int size, const struct hint* h)
{
    int w = 0;
    for(int i = 0; i < h->n; i++)
        w += glyph_width(size, h->g[i]) + (i ? S(size, 6) : 0);
    return w + S(size, 12) + font_width(FONT_REGULAR, hint_text_px(size), h->label);
}

static int draw_hint(int size, struct canvas* c, const struct hint* h, int x, int cy)
{
    int x0 = x;
    for(int i = 0; i < h->n; i++)
    {
        if(i)
            x += S(size, 6);
        x += draw_glyph(size, c, h->g[i], x, cy);
    }
    x += S(size, 12);
    int px = hint_text_px(size);
    x += font_draw(c, FONT_REGULAR, px, x, centred_baseline(cy, px), h->label, C_TEXT);
    return x - x0;
}

static struct hint hint1(enum glyph g, const char* label)
{
    struct hint h = {{g, g, g}, 1, label};
    return h;
}

static struct hint hint2(enum glyph a, enum glyph b, const char* label)
{
    struct hint h = {{a, b, b}, 2, label};
    return h;
}

static struct hint hint3(enum glyph a, enum glyph b, enum glyph c, const char* label)
{
    struct hint h = {{a, b, c}, 3, label};
    return h;
}

static enum glyph enter_glyph(const struct ui* u)
{
    return u->enter_cross ? G_CROSS : G_CIRCLE;
}

static enum glyph back_glyph(const struct ui* u)
{
    return u->enter_cross ? G_CIRCLE : G_CROSS;
}

/* The hints of the other screens, one after the other: confirm to retry,
   or the keys of the settings. */
static int flow_hints(const struct ui* u, struct hint* out)
{
    int n = 0;
    if(u->screen == UI_FAILED)
        out[n++] = hint1(enter_glyph(u), T("hint.retry"));
    else if(u->screen == UI_LIBRARY && u->options_open)
    {
        /* A switch turns over with the confirm button; a value goes
           through with ←/→, confirming then closes. */
        if(settings_toggle_row(u))
            out[n++] = hint1(enter_glyph(u), T("hint.change"));
        else
            out[n++] = hint1(enter_glyph(u), T("hint.ok"));
        if(settings_value_row(u))
            out[n++] = hint2(G_LEFT, G_RIGHT, T("hint.change"));
        out[n++] = hint1(back_glyph(u), T("hint.close"));
    }
    return n;
}

/* The hints of the list of files, each in its own place of a grid of two
   rows: on the left what acts on the files, then the volume over the
   microphone's, then the settings over the text size. A place whose keys
   do nothing now stays empty, so nothing moves when the state or the
   focus changes. */
enum cell
{
    CELL_PAUSE,      /* □, and the confirm button on the file playing */
    CELL_STOP,       /* the back button */
    CELL_SEEK,
    CELL_VOLUME,     /* ←/→ and the left stick */
    CELL_SETTINGS,
    CELL_PLAY,       /* the confirm button on another file; rescan without files */
    CELL_MUTE,       /* R3 mutes the microphone */
    CELL_TRACK,
    CELL_MIC_VOLUME, /* the right stick sideways */
    CELL_TEXT_SIZE,  /* the right stick up and down, unless locked */
    CELL_COUNT
};
#define GRID_COLS (CELL_COUNT / FOOTER_ROWS)

static int library_shown(const struct ui* u)
{
    return u->screen == UI_LIBRARY && !u->options_open;
}

/* "−10 s / +30 s": the jumps set, in the language shown. One buffer: the
   label holds until the settings change. */
static const char* seek_label(const struct ui* u)
{
    static char label[96];
    char back[32], forward[32];
    ui_duration(back, sizeof(back), u->seek_back_s);
    ui_duration(forward, sizeof(forward), u->seek_forward_s);
    snprintf(label, sizeof(label), T("hint.seek"), back, forward);
    return label;
}

/* The hints of the places now; n is 0 in an empty place. */
static void library_cells(const struct ui* u, struct hint* cells)
{
    memset(cells, 0, sizeof(*cells) * CELL_COUNT);
    if(ui_file_loaded(u))
    {
        const char* pause = u->st.state == BS_STATE_PAUSED ? T("hint.resume") : T("hint.pause");
        cells[CELL_PAUSE] = ui_focus_is_current(u) ? hint2(G_SQUARE, enter_glyph(u), pause) : hint1(G_SQUARE, pause);
        cells[CELL_STOP] = hint1(back_glyph(u), T("hint.stop"));
        cells[CELL_SEEK] = hint2(G_L2, G_R2, seek_label(u));
        cells[CELL_TRACK] = hint2(G_L1, G_R1, T("hint.track"));
    }
    if(!u->lib->count)
        cells[CELL_PLAY] = hint1(enter_glyph(u), T("hint.rescan"));
    else if(!ui_focus_is_current(u))
        cells[CELL_PLAY] = hint1(enter_glyph(u), T("hint.play"));
    cells[CELL_VOLUME] = hint3(G_LEFT, G_RIGHT, G_LSTICK_SIDE, T("hint.volume"));
    if(ui_mic_shown(u))
    {
        cells[CELL_MUTE] = hint1(G_R3, u->st.mic_muted ? T("hint.unmute_mic") : T("hint.mute_mic"));
        cells[CELL_MIC_VOLUME] = hint1(G_RSTICK_SIDE, T("hint.mic_volume"));
    }
    cells[CELL_SETTINGS] = hint1(G_OPTIONS, T("hint.settings"));
    cells[CELL_TEXT_SIZE] = hint1(G_RSTICK_UP, u->zoom_locked ? T("hint.zoom_locked") : T("hint.text_size"));
}

/* The widest a place gets in any state: its column keeps that width. */
static int cell_width(const struct ui* u, int size, int cell)
{
    struct hint v[2];
    int n = 0;
    switch(cell)
    {
    case CELL_PAUSE:
        v[n++] = hint2(G_SQUARE, enter_glyph(u), T("hint.pause"));
        v[n++] = hint2(G_SQUARE, enter_glyph(u), T("hint.resume"));
        break;
    case CELL_STOP:
        v[n++] = hint1(back_glyph(u), T("hint.stop"));
        break;
    case CELL_SEEK:
        v[n++] = hint2(G_L2, G_R2, seek_label(u));
        break;
    case CELL_VOLUME:
        v[n++] = hint3(G_LEFT, G_RIGHT, G_LSTICK_SIDE, T("hint.volume"));
        break;
    case CELL_SETTINGS:
        v[n++] = hint1(G_OPTIONS, T("hint.settings"));
        break;
    case CELL_PLAY:
        v[n++] = hint1(enter_glyph(u), T("hint.play"));
        v[n++] = hint1(enter_glyph(u), T("hint.rescan"));
        break;
    case CELL_TRACK:
        v[n++] = hint2(G_L1, G_R1, T("hint.track"));
        break;
    case CELL_MUTE:
        v[n++] = hint1(G_R3, T("hint.mute_mic"));
        v[n++] = hint1(G_R3, T("hint.unmute_mic"));
        break;
    case CELL_MIC_VOLUME:
        v[n++] = hint1(G_RSTICK_SIDE, T("hint.mic_volume"));
        break;
    case CELL_TEXT_SIZE:
        v[n++] = hint1(G_RSTICK_UP, T("hint.text_size"));
        v[n++] = hint1(G_RSTICK_UP, T("hint.zoom_locked"));
        break;
    default:
        break;
    }
    int widest = 0;
    for(int i = 0; i < n; i++)
    {
        int w = hint_width(size, &v[i]);
        widest = w > widest ? w : widest;
    }
    return widest;
}

size_t ui_hint_labels(const struct ui* u, const char** out, size_t max)
{
    struct hint h[CELL_COUNT];
    int n = 0;
    if(library_shown(u))
    {
        struct hint cells[CELL_COUNT];
        library_cells(u, cells);
        for(int i = 0; i < CELL_COUNT; i++)
            if(cells[i].n)
                h[n++] = cells[i];
    }
    else
        n = flow_hints(u, h);
    size_t count = (size_t)n < max ? (size_t)n : max;
    for(size_t i = 0; i < count; i++)
        out[i] = h[i].label;
    return count;
}

int ui_hint_grid(const int* widths, int n, int avail, int gap, int* col_x)
{
    for(int rows = 1; rows <= n; rows++)
    {
        int cols = (n + rows - 1) / rows;
        int x = 0;
        for(int c = 0; c < cols; c++)
        {
            int widest = 0;
            for(int i = c; i < n; i += cols)
                widest = widths[i] > widest ? widths[i] : widest;
            col_x[c] = x;
            x += widest + gap;
        }
        if(x - gap <= avail || cols == 1)
            return cols;
    }
    return 0;
}

/* The other screens' hints in columns (ui_hint_grid), in two rows at
   most: at the largest text size, longer languages draw them smaller
   rather than add a row. Returns the top of the footer. */
static int draw_flow(const struct ui* u, struct canvas* c)
{
    struct hint h[CELL_COUNT];
    int widths[CELL_COUNT], col_x[CELL_COUNT];
    int n = flow_hints(u, h);
    int size = u->text_px, cols, rows;
    for(;;)
    {
        for(int i = 0; i < n; i++)
            widths[i] = hint_width(size, &h[i]);
        cols = ui_hint_grid(widths, n, SAFE_W, S(size, 40), col_x);
        rows = cols ? (n + cols - 1) / cols : 0;
        if(rows <= FOOTER_ROWS || size <= HINT_SIZE_MIN)
            break;
        size--;
    }
    int top = SAFE_Y + SAFE_H - rows * footer_row_h(u);
    for(int i = 0; i < n; i++)
    {
        int cy = top + i / cols * footer_row_h(u) + footer_row_h(u) / 2;
        draw_hint(size, c, &h[i], SAFE_X + col_x[i % cols], cy);
    }
    return top;
}

/* The list's grid, always two rows high: its columns spread over the safe
   width, the first at its left edge and the last at its right. Hints
   drawn smaller when the columns would not fit with gaps of 40. Returns
   the top of the footer. */
static int draw_grid(const struct ui* u, struct canvas* c)
{
    struct hint cells[CELL_COUNT];
    library_cells(u, cells);
    int size = u->text_px, col_w[GRID_COLS], total;
    for(;;)
    {
        total = 0;
        for(int col = 0; col < GRID_COLS; col++)
        {
            int up = cell_width(u, size, col), down = cell_width(u, size, col + GRID_COLS);
            col_w[col] = up > down ? up : down;
            total += col_w[col];
        }
        if(total + (GRID_COLS - 1) * S(size, 40) <= SAFE_W || size <= HINT_SIZE_MIN)
            break;
        size--;
    }
    int gap = (SAFE_W - total) / (GRID_COLS - 1);
    if(gap < S(size, 12))
        gap = S(size, 12);
    int row_h = footer_row_h(u);
    int top = SAFE_Y + SAFE_H - FOOTER_ROWS * row_h;
    int x = SAFE_X;
    for(int col = 0; col < GRID_COLS; col++)
    {
        for(int row = 0; row < FOOTER_ROWS; row++)
        {
            const struct hint* h = &cells[row * GRID_COLS + col];
            if(h->n)
                draw_hint(size, c, h, x, top + row * row_h + row_h / 2);
        }
        x += col_w[col] + gap;
    }
    return top;
}

int footer_draw(const struct ui* u, struct canvas* c)
{
    return library_shown(u) ? draw_grid(u, c) : draw_flow(u, c);
}
