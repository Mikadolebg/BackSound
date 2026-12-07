#ifndef BACKSOUND_FONT_H
#define BACKSOUND_FONT_H

#include "canvas.h"

/* Text with FreeType. Each glyph is rendered once per size and kept in a
   cache. A code point missing from the style's face is taken from the
   faces of other scripts (Arabic, Japanese, Chinese, Korean). Text goes
   through app/text.h first: Arabic is joined and every line drawn in the
   order it reads. */

enum font_style
{
    FONT_REGULAR,
    FONT_MEDIUM
};

/* The faces beyond the two styles, by slot. */
enum font_face
{
    FONT_ARABIC = 2,
    FONT_ARABIC_MEDIUM, /* tried first for FONT_MEDIUM */
    FONT_JAPANESE,
    FONT_CHINESE,
    FONT_KOREAN,
    FONT_FACES
};

/* FreeType itself: 0, or a FreeType error code. */
int font_init(void);

/* Loads the face of slot (a font_style or a font_face) from path: 0, or a
   FreeType error code. Text is drawn once the regular face is there; a
   missing medium face is replaced by the regular one. */
int font_add(int slot, const char* path);

/* Chinese characters take the shapes of the language shown (its code,
   "zh-Hans"): the Chinese face first for Chinese, the Korean one for
   Korean, the Japanese one otherwise. */
void font_prefer(const char* lang);

int font_width(int style, int px, const char* utf8);

/* Draws utf8 with its baseline at y; returns the width drawn. */
int font_draw(struct canvas* c, int style, int px, int x, int y, const char* utf8, color_t col);

/* Same, cut with an ellipsis to fit in max_w pixels (where the line ends:
   on the left for Arabic). */
int font_draw_fit(struct canvas* c, int style, int px, int x, int y, int max_w, const char* utf8, color_t col);

#endif
