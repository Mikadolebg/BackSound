#ifndef BACKSOUND_TEXT_H
#define BACKSOUND_TEXT_H

#include <stddef.h>
#include <stdint.h>

/* A line of text as it is drawn: Arabic letters in the forms that join
   them (Unicode's presentation forms, which the console's Arabic font
   carries), then every character in the order it shows from left to
   right. The order follows Unicode's bidirectional algorithm for one line
   without explicit embeddings: the line's direction is that of its first
   letter, numbers and Latin words keep reading left to right inside
   Arabic, and brackets face the right way; a left-to-right mark (U+200E)
   before a path keeps its first slash with it. Marks like that one are
   not drawn. Latin, Greek, Cyrillic, Chinese, Japanese and Korean text
   comes out as it went in. */

#define TEXT_MAX 512 /* code points of a line: the rest is left out */

/* Decodes utf8 into at most max code points, in reading order: their
   count. */
size_t text_decode(const char* utf8, uint32_t* out, size_t max);

/* Joins and reorders the n code points of cps (at most TEXT_MAX) in
   place, for drawing from left to right; returns their new count (a lam
   and an alef make one ligature). */
size_t text_visual(uint32_t* cps, size_t n);

/* 1 when the line reads from right to left: its first letter is Arabic or
   Hebrew. */
int text_rtl(const uint32_t* cps, size_t n);

#endif
