#include "font.h"

#include <stdlib.h>
#include <string.h>

#include <ft2build.h>
#include FT_FREETYPE_H

#include "text.h"

#ifdef BS_PS4
/* The OpenOrbis copy of freetype.h leaves these out (its proto-include.h
   declares them along with Sony's internal structures): the standard
   FreeType prototypes. */
FT_Error FT_Init_FreeType(FT_Library* alibrary);
FT_Error FT_New_Face(FT_Library library, const char* path, FT_Long face_index, FT_Face* aface);
FT_UInt FT_Get_Char_Index(FT_Face face, FT_ULong charcode);
FT_Error FT_Load_Glyph(FT_Face face, FT_UInt glyph_index, FT_Int32 load_flags);
#endif

#define CJK_FACES 3

/* Unhinted outlines. The console's FreeType keeps its hinting modules
   (pshinter, autofit) in libSceFreeTypeHinter, which the FreeType module
   loaded here does not bring; at these sizes, unhinted text reads as well
   on a television. */
#define LOAD_FLAGS (FT_LOAD_RENDER | FT_LOAD_NO_HINTING)

/* Open addressing; flushed when three quarters full. A screen of text uses
   a few hundred glyphs per size. */
#define CACHE_SIZE 4096

#define ELLIPSIS 0x2026

struct glyph
{
    uint32_t cp;
    uint16_t px;
    uint8_t style;
    uint8_t used;
    int16_t left, top; /* bitmap position from the pen, top above the baseline */
    uint16_t w, h;
    int16_t advance;
    uint8_t* bits;
};

static FT_Library g_lib;
static FT_Face g_face[FONT_FACES];
static int g_face_px[FONT_FACES];
static struct glyph g_cache[CACHE_SIZE];
static size_t g_cached;
static int g_cjk[CJK_FACES] = {FONT_JAPANESE, FONT_CHINESE, FONT_KOREAN};

int font_init(void)
{
    return FT_Init_FreeType(&g_lib);
}

int font_add(int slot, const char* path)
{
    if(slot < 0 || slot >= FONT_FACES || !g_lib)
        return -1;
    FT_Face f;
    int rc = FT_New_Face(g_lib, path, 0, &f);
    if(rc != 0)
        return rc;
    g_face[slot] = f;
    return 0;
}

/* The face a style draws with: the medium one may be missing. */
static int face_of(int style)
{
    return g_face[style] ? style : FONT_REGULAR;
}

static void flush_cache(void)
{
    for(size_t i = 0; i < CACHE_SIZE; i++)
    {
        free(g_cache[i].bits);
        g_cache[i].bits = NULL;
        g_cache[i].used = 0;
    }
    g_cached = 0;
}

void font_prefer(const char* lang)
{
    int order[CJK_FACES] = {FONT_JAPANESE, FONT_CHINESE, FONT_KOREAN};
    if(!strncmp(lang, "zh", 2))
        order[0] = FONT_CHINESE, order[1] = FONT_JAPANESE;
    else if(!strcmp(lang, "ko"))
        order[0] = FONT_KOREAN, order[2] = FONT_JAPANESE;
    if(memcmp(order, g_cjk, sizeof(order)) != 0)
    {
        memcpy(g_cjk, order, sizeof(order));
        flush_cache();
    }
}

/* The face holding cp for style, and its glyph index there; the style's
   own face and index 0 (its "missing" glyph) when none has it. */
static int face_for(int style, uint32_t cp, FT_UInt* index)
{
    int chain[3 + CJK_FACES], n = 0;
    chain[n++] = face_of(style);
    if(style == FONT_MEDIUM)
        chain[n++] = FONT_ARABIC_MEDIUM;
    chain[n++] = FONT_ARABIC;
    for(int i = 0; i < CJK_FACES; i++)
        chain[n++] = g_cjk[i];
    for(int i = 0; i < n; i++)
        if(g_face[chain[i]] && (*index = FT_Get_Char_Index(g_face[chain[i]], cp)) != 0)
            return chain[i];
    *index = 0;
    return chain[0];
}

static int set_size(int face, int px)
{
    if(g_face_px[face] == px)
        return 0;
    if(FT_Set_Pixel_Sizes(g_face[face], 0, (FT_UInt)px) != 0)
        return -1;
    g_face_px[face] = px;
    return 0;
}

static void render(struct glyph* g, int style, int px, uint32_t cp)
{
    FT_UInt index;
    int face = face_for(style, cp, &index);
    if(set_size(face, px) != 0 || FT_Load_Glyph(g_face[face], index, LOAD_FLAGS) != 0)
        return;
    FT_GlyphSlot s = g_face[face]->glyph;
    g->advance = (int16_t)((s->advance.x + 32) >> 6);
    g->left = (int16_t)s->bitmap_left;
    g->top = (int16_t)s->bitmap_top;
    if(s->bitmap.pixel_mode != FT_PIXEL_MODE_GRAY || !s->bitmap.width || !s->bitmap.rows || !s->bitmap.buffer)
        return;
    g->w = (uint16_t)s->bitmap.width;
    g->h = (uint16_t)s->bitmap.rows;
    g->bits = malloc((size_t)g->w * g->h);
    if(!g->bits)
    {
        g->w = g->h = 0;
        return;
    }
    for(unsigned y = 0; y < g->h; y++)
        memcpy(g->bits + (size_t)y * g->w, s->bitmap.buffer + (ptrdiff_t)y * s->bitmap.pitch, g->w);
}

static const struct glyph* glyph(int style, int px, uint32_t cp)
{
    if(g_cached >= CACHE_SIZE * 3 / 4)
        flush_cache();
    size_t h = ((size_t)cp * 2654435761u ^ (size_t)px * 40503u ^ (size_t)style * 977u) & (CACHE_SIZE - 1);
    for(;; h = (h + 1) & (CACHE_SIZE - 1))
    {
        struct glyph* g = &g_cache[h];
        if(!g->used)
        {
            memset(g, 0, sizeof(*g));
            g->used = 1;
            g->cp = cp;
            g->px = (uint16_t)px;
            g->style = (uint8_t)style;
            g_cached++;
            render(g, style, px, cp);
            return g;
        }
        if(g->cp == cp && g->px == px && g->style == style)
            return g;
    }
}

static int width_of(int style, int px, const uint32_t* cps, size_t n)
{
    int w = 0;
    for(size_t i = 0; i < n; i++)
        w += glyph(style, px, cps[i])->advance;
    return w;
}

/* The first n code points of logical, then the ellipsis when cut, as
   drawn: into line, their count. */
static size_t lay_out(const uint32_t* logical, size_t n, int cut, uint32_t* line)
{
    memcpy(line, logical, n * sizeof(*line));
    if(cut)
        line[n++] = ELLIPSIS;
    return text_visual(line, n);
}

int font_width(int style, int px, const char* utf8)
{
    if(!g_face[FONT_REGULAR])
        return 0;
    /* As much of the text as font_draw_fit draws. */
    uint32_t line[TEXT_MAX];
    size_t n = text_visual(line, text_decode(utf8, line, TEXT_MAX - 1));
    return width_of(style, px, line, n);
}

int font_draw(struct canvas* c, int style, int px, int x, int y, const char* utf8, color_t col)
{
    return font_draw_fit(c, style, px, x, y, 0, utf8, col);
}

static void draw_glyph(struct canvas* c, const struct glyph* g, int x, int y, color_t col)
{
    if(g->bits)
        canvas_mask(c, x + g->left, y - g->top, g->bits, g->w, g->h, g->w, col);
}

int font_draw_fit(struct canvas* c, int style, int px, int x, int y, int max_w, const char* utf8, color_t col)
{
    if(!g_face[FONT_REGULAR])
        return 0;
    uint32_t logical[TEXT_MAX], line[TEXT_MAX];
    size_t n = text_decode(utf8, logical, TEXT_MAX - 1);
    size_t len = lay_out(logical, n, 0, line);
    if(max_w > 0 && width_of(style, px, line, len) > max_w)
    {
        /* The longest beginning that fits with the ellipsis, cut in the
           order the text reads: kept fits, kept + 1 does not. */
        size_t kept = 0, over = n;
        while(over - kept > 1)
        {
            size_t mid = (kept + over) / 2;
            if(width_of(style, px, line, lay_out(logical, mid, 1, line)) <= max_w)
                kept = mid;
            else
                over = mid;
        }
        while(kept > 0 && logical[kept - 1] == ' ')
            kept--;
        len = lay_out(logical, kept, 1, line);
    }
    int pen = 0;
    for(size_t i = 0; i < len; i++)
    {
        const struct glyph* g = glyph(style, px, line[i]);
        draw_glyph(c, g, x + pen, y, col);
        pen += g->advance;
    }
    return pen;
}
