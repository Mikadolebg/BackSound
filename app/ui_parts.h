#ifndef BACKSOUND_UI_PARTS_H
#define BACKSOUND_UI_PARTS_H

#include "ui.h"

/* What the pieces of the app's screens share: app/ui.c (the list, the
   card, the hints) and app/settings.c (the settings panel). */

/* Title-safe area: 90 % of the 1920 x 1080 screen, for televisions that
   crop the edges. Sizes below are written for 30-pixel text and scale with
   the size the viewer picks (Z). */
#define SAFE_X 96
#define SAFE_Y 54
#define SAFE_W 1728
#define SAFE_H 972

#define C_BG_TOP     RGB(0x10, 0x1c, 0x38)
#define C_BG_BOTTOM  RGB(0x06, 0x0b, 0x18)
#define C_CARD       RGBA(0x1a, 0x29, 0x4c, 0xf0)
#define C_PANEL      RGB(0x1a, 0x29, 0x4c) /* the card's colour, opaque: the settings */
#define C_TEXT       RGB(0xf2, 0xf5, 0xfb)
#define C_TEXT2      RGB(0xa9, 0xb6, 0xd3)
#define C_ACCENT     RGB(0x3d, 0x8b, 0xff)
#define C_FOCUS      RGB(0x4c, 0x9d, 0xff)
#define C_FOCUS_TINT RGBA(0x4c, 0x9d, 0xff, 0x30)
#define C_TRACK      RGB(0x2c, 0x3d, 0x68)
#define C_NEUTRAL    RGB(0x34, 0x47, 0x75)
#define C_GOOD       RGB(0x3c, 0xcb, 0x7f)
#define C_ERROR      RGB(0xff, 0x6b, 0x6b)
#define C_KEY        RGB(0xe8, 0xec, 0xf4)
#define C_KEY_TEXT   RGB(0x1a, 0x24, 0x40)
#define C_CROSS      RGB(0x4b, 0x7b, 0xec)
#define C_CIRCLE     RGB(0xe5, 0x48, 0x4d)
#define C_SQUARE     RGB(0xd8, 0x6c, 0xc4)
#define C_DIM        RGBA(0x00, 0x00, 0x00, 0xa0)

/* A length v of the 30-pixel layout at text size size: the footer draws
   its hints smaller when two rows would not hold them (app/footer.c). */
static inline int S(int size, int v)
{
    return (v * size + 15) / 30;
}

static inline int Z(const struct ui* u, int v)
{
    return S(u->text_px, v);
}

/* Baseline that centres capital letters of size px on y. */
static inline int centred_baseline(int y, int px)
{
    return y + px * 35 / 100;
}

/* What a key does (ui_key): an action of the app, with its argument. */
static inline struct ui_action ui_act(enum ui_action_kind kind, int32_t arg)
{
    struct ui_action a = {kind, 0, arg, NULL};
    return a;
}

/* A command for the service. */
static inline struct ui_action ui_command(uint32_t command, int32_t arg, const char* path)
{
    struct ui_action a = {UA_COMMAND, command, arg, path};
    return a;
}

/* A file is loaded, playing or paused: the keys that act on it apply. */
int ui_file_loaded(const struct ui* u);

/* The focused file is the one loaded. */
int ui_focus_is_current(const struct ui* u);

/* The microphone's setting is on and the page it comes through runs: its
   state and its key show. */
int ui_mic_shown(const struct ui* u);

/* The footer (app/footer.c): the hints of the screen shown; returns the
   top of the footer. */
int footer_draw(const struct ui* u, struct canvas* c);

/* The other screens' hints in a grid, read row by row: the fewest rows
   that fit in avail, then as few columns as those rows need, each column
   as wide as its widest hint plus gap. Returns the columns (0 without
   hints); col_x, with room for n, receives the left of each from the
   grid's. Hint i goes in row i / columns, column i % columns. */
int ui_hint_grid(const int* widths, int n, int avail, int gap, int* col_x);

/* A triangle centred on (cx, cy) pointing dir: 0 up, 1 right, 2 down,
   3 left. */
void ui_triangle(struct canvas* c, float cx, float cy, float r, int dir, color_t col);

/* The settings panel (app/settings.c): its keys while it is open, whether
   its focused row has a value ←/→ change (for the hints), its drawing
   between the top of the safe area and bottom (the hints below stay
   clear: its rows get tighter, then scroll, when they would reach
   them; options_top follows the focus). */
struct ui_action settings_key(struct ui* u, enum ui_key key, int confirm, int back);
int settings_value_row(const struct ui* u);
int settings_toggle_row(const struct ui* u); /* a switch: ✕ turns it over */
void settings_draw(struct ui* u, struct canvas* c, int bottom);

#endif
