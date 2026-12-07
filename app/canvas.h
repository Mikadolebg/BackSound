#ifndef BACKSOUND_CANVAS_H
#define BACKSOUND_CANVAS_H

#include <stdint.h>

/* Drawing into a 32-bit image in ordinary memory (0xAARRGGBB pixels, the
   layout of the PS4 A8R8G8B8 framebuffer). The image is then copied to
   video memory in one pass: video memory is slow to read, so nothing is
   ever blended there. Shapes are anti-aliased by coverage. */

typedef uint32_t color_t;

#define RGB(r, g, b)      ((color_t)(0xff000000u | (uint32_t)(r) << 16 | (uint32_t)(g) << 8 | (uint32_t)(b)))
#define RGBA(r, g, b, a)  ((color_t)((uint32_t)(a) << 24 | (uint32_t)(r) << 16 | (uint32_t)(g) << 8 | (uint32_t)(b)))

struct canvas
{
    uint32_t* px;
    int w, h;
    int stride; /* pixels per row */
};

void canvas_gradient(struct canvas* c, color_t top, color_t bottom);
void canvas_rect(struct canvas* c, int x, int y, int w, int h, color_t col);
void canvas_round_rect(struct canvas* c, float x, float y, float w, float h, float r, color_t col);
void canvas_round_frame(struct canvas* c, float x, float y, float w, float h, float r, float t, color_t col);
void canvas_circle(struct canvas* c, float cx, float cy, float r, color_t col);
void canvas_ring(struct canvas* c, float cx, float cy, float r, float t, color_t col);
/* Convex polygon, n points (x, y pairs), any winding. */
void canvas_polygon(struct canvas* c, const float* xy, int n, color_t col);
/* A line of thickness t with square ends. */
void canvas_line(struct canvas* c, float x0, float y0, float x1, float y1, float t, color_t col);
/* An 8-bit coverage mask (a glyph) tinted with col. */
void canvas_mask(struct canvas* c, int x, int y, const uint8_t* mask, int w, int h, int pitch, color_t col);

#endif
