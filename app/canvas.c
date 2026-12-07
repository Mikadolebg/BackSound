#include "canvas.h"

#include <math.h>
#include <stddef.h>

/* Over-operator with coverage cov (0 to 255) applied to the colour's
   alpha. The destination stays opaque. */
static inline void blend(uint32_t* d, color_t c, unsigned cov)
{
    unsigned a = ((c >> 24) * cov + 127) / 255;
    if(a == 0)
        return;
    if(a == 255)
    {
        *d = c | 0xff000000u;
        return;
    }
    unsigned ia = 255 - a;
    uint32_t t = *d;
    unsigned r = (((c >> 16) & 255) * a + ((t >> 16) & 255) * ia + 127) / 255;
    unsigned g = (((c >> 8) & 255) * a + ((t >> 8) & 255) * ia + 127) / 255;
    unsigned b = ((c & 255) * a + (t & 255) * ia + 127) / 255;
    *d = 0xff000000u | r << 16 | g << 8 | b;
}

static inline unsigned coverage(float d)
{
    /* d: signed distance from the pixel centre to the edge, negative
       inside. A one-pixel ramp across the edge. */
    float c = 0.5f - d;
    if(c <= 0.0f)
        return 0;
    if(c >= 1.0f)
        return 255;
    return (unsigned)(c * 255.0f + 0.5f);
}

static inline unsigned clampi(int v, int lo, int hi)
{
    return (unsigned)(v < lo ? lo : v > hi ? hi : v);
}

void canvas_gradient(struct canvas* c, color_t top, color_t bottom)
{
    for(int y = 0; y < c->h; y++)
    {
        unsigned t = (unsigned)(y * 256 / (c->h > 1 ? c->h - 1 : 1));
        if(t > 256)
            t = 256;
        unsigned u = 256 - t;
        unsigned r = (((top >> 16) & 255) * u + ((bottom >> 16) & 255) * t) >> 8;
        unsigned g = (((top >> 8) & 255) * u + ((bottom >> 8) & 255) * t) >> 8;
        unsigned b = ((top & 255) * u + (bottom & 255) * t) >> 8;
        uint32_t v = 0xff000000u | r << 16 | g << 8 | b;
        uint32_t* row = c->px + (size_t)y * c->stride;
        for(int x = 0; x < c->w; x++)
            row[x] = v;
    }
}

void canvas_rect(struct canvas* c, int x, int y, int w, int h, color_t col)
{
    int x0 = (int)clampi(x, 0, c->w), x1 = (int)clampi(x + w, 0, c->w);
    int y0 = (int)clampi(y, 0, c->h), y1 = (int)clampi(y + h, 0, c->h);
    for(int py = y0; py < y1; py++)
    {
        uint32_t* row = c->px + (size_t)py * c->stride;
        for(int px = x0; px < x1; px++)
            blend(&row[px], col, 255);
    }
}

/* Signed distance to a rounded rectangle centred on (cx, cy), half sizes
   hw and hh, corner radius r. */
static inline float sd_round_rect(float px, float py, float cx, float cy, float hw, float hh, float r)
{
    float qx = fabsf(px - cx) - (hw - r);
    float qy = fabsf(py - cy) - (hh - r);
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    float inside = qx > qy ? qx : qy;
    if(inside > 0.0f)
        inside = 0.0f;
    return sqrtf(ox * ox + oy * oy) + inside - r;
}

struct bounds
{
    int x0, y0, x1, y1;
};

static struct bounds clip(const struct canvas* c, float x, float y, float w, float h)
{
    struct bounds b = {(int)floorf(x) - 1, (int)floorf(y) - 1, (int)ceilf(x + w) + 1, (int)ceilf(y + h) + 1};
    b.x0 = (int)clampi(b.x0, 0, c->w);
    b.x1 = (int)clampi(b.x1, 0, c->w);
    b.y0 = (int)clampi(b.y0, 0, c->h);
    b.y1 = (int)clampi(b.y1, 0, c->h);
    return b;
}

static float limit_radius(float r, float w, float h)
{
    if(r > w / 2)
        r = w / 2;
    if(r > h / 2)
        r = h / 2;
    return r < 0.0f ? 0.0f : r;
}

void canvas_round_rect(struct canvas* c, float x, float y, float w, float h, float r, color_t col)
{
    if(w <= 0.0f || h <= 0.0f)
        return;
    r = limit_radius(r, w, h);
    float cx = x + w / 2, cy = y + h / 2;
    struct bounds b = clip(c, x, y, w, h);
    for(int py = b.y0; py < b.y1; py++)
    {
        uint32_t* row = c->px + (size_t)py * c->stride;
        for(int px = b.x0; px < b.x1; px++)
        {
            unsigned cov = coverage(sd_round_rect(px + 0.5f, py + 0.5f, cx, cy, w / 2, h / 2, r));
            if(cov)
                blend(&row[px], col, cov);
        }
    }
}

void canvas_round_frame(struct canvas* c, float x, float y, float w, float h, float r, float t, color_t col)
{
    if(w <= 0.0f || h <= 0.0f)
        return;
    r = limit_radius(r, w, h);
    float ri = r - t > 0.0f ? r - t : 0.0f;
    float cx = x + w / 2, cy = y + h / 2;
    struct bounds b = clip(c, x, y, w, h);
    for(int py = b.y0; py < b.y1; py++)
    {
        uint32_t* row = c->px + (size_t)py * c->stride;
        for(int px = b.x0; px < b.x1; px++)
        {
            float fx = px + 0.5f, fy = py + 0.5f;
            int outer = (int)coverage(sd_round_rect(fx, fy, cx, cy, w / 2, h / 2, r));
            if(!outer)
                continue;
            int inner = (int)coverage(sd_round_rect(fx, fy, cx, cy, w / 2 - t, h / 2 - t, ri));
            if(outer > inner)
                blend(&row[px], col, (unsigned)(outer - inner));
        }
    }
}

void canvas_circle(struct canvas* c, float cx, float cy, float r, color_t col)
{
    struct bounds b = clip(c, cx - r, cy - r, 2 * r, 2 * r);
    for(int py = b.y0; py < b.y1; py++)
    {
        uint32_t* row = c->px + (size_t)py * c->stride;
        float dy = py + 0.5f - cy;
        for(int px = b.x0; px < b.x1; px++)
        {
            float dx = px + 0.5f - cx;
            unsigned cov = coverage(sqrtf(dx * dx + dy * dy) - r);
            if(cov)
                blend(&row[px], col, cov);
        }
    }
}

void canvas_ring(struct canvas* c, float cx, float cy, float r, float t, color_t col)
{
    struct bounds b = clip(c, cx - r, cy - r, 2 * r, 2 * r);
    for(int py = b.y0; py < b.y1; py++)
    {
        uint32_t* row = c->px + (size_t)py * c->stride;
        float dy = py + 0.5f - cy;
        for(int px = b.x0; px < b.x1; px++)
        {
            float dx = px + 0.5f - cx;
            float dist = sqrtf(dx * dx + dy * dy);
            int cov = (int)coverage(dist - r) - (int)coverage(dist - (r - t));
            if(cov > 0)
                blend(&row[px], col, (unsigned)cov);
        }
    }
}

/* 4 x 4 samples per pixel against the polygon's edges. */
#define POLY_SAMPLES 4

void canvas_polygon(struct canvas* c, const float* xy, int n, color_t col)
{
    if(n < 3)
        return;
    float minx = xy[0], maxx = xy[0], miny = xy[1], maxy = xy[1];
    float area = 0.0f;
    for(int i = 0; i < n; i++)
    {
        float x = xy[2 * i], y = xy[2 * i + 1];
        minx = x < minx ? x : minx;
        maxx = x > maxx ? x : maxx;
        miny = y < miny ? y : miny;
        maxy = y > maxy ? y : maxy;
        int j = (i + 1) % n;
        area += x * xy[2 * j + 1] - xy[2 * j] * y;
    }
    float sign = area < 0.0f ? -1.0f : 1.0f;
    struct bounds b = clip(c, minx, miny, maxx - minx, maxy - miny);
    for(int py = b.y0; py < b.y1; py++)
    {
        uint32_t* row = c->px + (size_t)py * c->stride;
        for(int px = b.x0; px < b.x1; px++)
        {
            int inside = 0;
            for(int sy = 0; sy < POLY_SAMPLES; sy++)
            {
                for(int sx = 0; sx < POLY_SAMPLES; sx++)
                {
                    float fx = px + (sx + 0.5f) / POLY_SAMPLES;
                    float fy = py + (sy + 0.5f) / POLY_SAMPLES;
                    int in = 1;
                    for(int i = 0; i < n && in; i++)
                    {
                        int j = (i + 1) % n;
                        float ex = xy[2 * j] - xy[2 * i], ey = xy[2 * j + 1] - xy[2 * i + 1];
                        float e = (fx - xy[2 * i]) * ey - (fy - xy[2 * i + 1]) * ex;
                        if(e * sign > 0.0f)
                            in = 0;
                    }
                    inside += in;
                }
            }
            if(inside)
                blend(&row[px], col, (unsigned)(inside * 255 / (POLY_SAMPLES * POLY_SAMPLES)));
        }
    }
}

void canvas_line(struct canvas* c, float x0, float y0, float x1, float y1, float t, color_t col)
{
    float dx = x1 - x0, dy = y1 - y0;
    float len = sqrtf(dx * dx + dy * dy);
    if(len <= 0.0f)
        return;
    float nx = -dy / len * t / 2, ny = dx / len * t / 2;
    float ux = dx / len * t / 2, uy = dy / len * t / 2;
    float quad[8] = {x0 - ux + nx, y0 - uy + ny, x1 + ux + nx, y1 + uy + ny,
                     x1 + ux - nx, y1 + uy - ny, x0 - ux - nx, y0 - uy - ny};
    canvas_polygon(c, quad, 4, col);
}

void canvas_mask(struct canvas* c, int x, int y, const uint8_t* mask, int w, int h, int pitch, color_t col)
{
    for(int my = 0; my < h; my++)
    {
        int py = y + my;
        if(py < 0 || py >= c->h)
            continue;
        uint32_t* row = c->px + (size_t)py * c->stride;
        const uint8_t* m = mask + (size_t)my * pitch;
        for(int mx = 0; mx < w; mx++)
        {
            int px = x + mx;
            if(px >= 0 && px < c->w && m[mx])
                blend(&row[px], col, m[mx]);
        }
    }
}
