#include "font.h"

/* Text that measures and draws as nothing: the UI's logic without
   FreeType. */

void font_prefer(const char* lang)
{
    (void)lang;
}

int font_width(int style, int px, const char* utf8)
{
    (void)style, (void)px, (void)utf8;
    return 0;
}

int font_draw(struct canvas* c, int style, int px, int x, int y, const char* utf8, color_t col)
{
    (void)c, (void)style, (void)px, (void)x, (void)y, (void)utf8, (void)col;
    return 0;
}

int font_draw_fit(struct canvas* c, int style, int px, int x, int y, int max_w, const char* utf8, color_t col)
{
    (void)c, (void)style, (void)px, (void)x, (void)y, (void)max_w, (void)utf8, (void)col;
    return 0;
}
