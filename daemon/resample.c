#include "resample.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Kaiser window parameter for about 80 dB of stopband attenuation. With
   RS_TAPS taps the transition band is about 0.09 of the input rate, centred
   on half of it: at 44.1 kHz, flat up to about 20 kHz, and the images of
   that band (from 24.1 kHz up, which would fold back into the audible
   range at 48 kHz) are removed. */
#define RS_KAISER_BETA 7.857
#define RS_PI 3.14159265358979323846

/* The half-band low-pass of each 2:1 halving, for rates above the output
   rate (88.2 to 192 kHz): 71 taps and a Kaiser window for about 90 dB, its
   transition about 0.08 of the input rate, centred on a quarter of it. At
   96 kHz it is flat up to about 20 kHz and closed from 28 kHz, so what
   folds back into the audible range is removed. Of a half-band filter's
   taps only the centre and the odd offsets are not zero. */
#define HB_TAPS        71
#define HB_CENTRE      ((HB_TAPS - 1) / 2)
#define HB_SIDE        ((HB_CENTRE + 1) / 2) /* odd offsets 1, 3 ... HB_CENTRE */
#define HB_KAISER_BETA 8.96
#define HB_CHUNK       1024 /* input frames halved at a time */

_Static_assert(RS_TAPS % 2 == 0, "the dot product takes the taps two by two");
_Static_assert(HB_CENTRE % 2 == 1, "the outermost taps of a half-band filter sit at odd offsets");

static double bessel_i0(double x)
{
    double sum = 1.0, term = 1.0;
    for(int k = 1; k < 64 && term > 1e-12 * sum; k++)
    {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
    }
    return sum;
}

static uint32_t gcd(uint32_t a, uint32_t b)
{
    while(b)
    {
        uint32_t t = a % b;
        a = b;
        b = t;
    }
    return a;
}

/* Prototype low-pass at the upsampled rate (up * in_rate), cut off at half
   the input rate, split into up phases. Each phase is normalised to a sum
   of 1, so a constant input gives the same constant on every phase. */
static void design(struct resampler* rs)
{
    const unsigned up = rs->up;
    const size_t n = (size_t)RS_TAPS * up;
    const double centre = (double)(n - 1) / 2.0;
    const double i0beta = bessel_i0(RS_KAISER_BETA);
    for(unsigned ph = 0; ph < up; ph++)
    {
        double tap[RS_TAPS];
        double sum = 0.0;
        for(unsigned j = 0; j < RS_TAPS; j++)
        {
            double k = (double)ph + (double)j * up;
            double x = (k - centre) / up;
            double sinc = fabs(x) < 1e-12 ? 1.0 : sin(RS_PI * x) / (RS_PI * x);
            double r = 2.0 * k / (double)(n - 1) - 1.0;
            double w = bessel_i0(RS_KAISER_BETA * sqrt(fmax(0.0, 1.0 - r * r))) / i0beta;
            tap[j] = sinc * w;
            sum += tap[j];
        }
        /* Tap j weighs the input j frames before the newest one. Stored
           oldest first, so that the dot product walks forward, and each
           twice, once per channel, so that the coefficients line up with
           the interleaved samples (see filter). */
        float* c = rs->coef + (size_t)ph * 2 * RS_TAPS;
        for(unsigned j = 0; j < RS_TAPS; j++)
        {
            float v = (float)(tap[j] / sum);
            c[2 * (RS_TAPS - 1 - j)] = v;
            c[2 * (RS_TAPS - 1 - j) + 1] = v;
        }
    }
}

/* The half-band taps: the centre, then the odd offsets outwards, scaled to
   a sum of 1 over the whole filter. */
static void halfband_design(float* c)
{
    const double i0beta = bessel_i0(HB_KAISER_BETA);
    double tap[HB_SIDE + 1];
    tap[0] = 0.5;
    double sum = 0.5;
    for(unsigned m = 1; m <= HB_SIDE; m++)
    {
        double k = 2.0 * m - 1.0, r = k / HB_CENTRE;
        tap[m] = sin(RS_PI * k / 2.0) / (RS_PI * k) * bessel_i0(HB_KAISER_BETA * sqrt(fmax(0.0, 1.0 - r * r))) / i0beta;
        sum += 2.0 * tap[m];
    }
    for(unsigned m = 0; m <= HB_SIDE; m++)
        c[m] = (float)(tap[m] / sum);
}

static int halfband_init(struct resampler* rs)
{
    rs->hb_coef = malloc(sizeof(float) * (HB_SIDE + 1));
    if(!rs->hb_coef)
        return -1;
    halfband_design(rs->hb_coef);
    for(unsigned s = 0; s < rs->halvings; s++)
    {
        rs->hb[s].buf = malloc(sizeof(float) * 2 * (HB_TAPS - 1 + HB_CHUNK));
        rs->hb[s].out = malloc(sizeof(float) * 2 * HB_CHUNK);
        if(!rs->hb[s].buf || !rs->hb[s].out)
            return -1;
    }
    return 0;
}

int resampler_init(struct resampler* rs, uint32_t in_rate, uint32_t out_rate)
{
    memset(rs, 0, sizeof(*rs));
    if(!in_rate || !out_rate || (uint64_t)in_rate * RS_MAX_RATIO < out_rate)
        return -1;
    while(in_rate > out_rate && rs->halvings < 2 && in_rate % 2 == 0)
    {
        in_rate /= 2;
        rs->halvings++;
    }
    if(in_rate > out_rate || (rs->halvings && halfband_init(rs) != 0))
    {
        resampler_free(rs);
        return -1;
    }
    uint32_t g = gcd(out_rate, in_rate);
    rs->up = out_rate / g;
    rs->down = in_rate / g;
    if(rs->up > RS_MAX_UP)
    {
        resampler_free(rs);
        return -1;
    }
    if(rs->up != rs->down)
    {
        rs->coef = malloc(sizeof(float) * 2 * RS_TAPS * rs->up);
        rs->buf = malloc(sizeof(float) * 2 * (RS_TAPS - 1 + RS_CHUNK));
        if(!rs->coef || !rs->buf)
        {
            resampler_free(rs);
            return -1;
        }
        design(rs);
    }
    resampler_reset(rs);
    return 0;
}

void resampler_free(struct resampler* rs)
{
    free(rs->coef);
    free(rs->buf);
    free(rs->hb_coef);
    rs->coef = NULL;
    rs->buf = NULL;
    rs->hb_coef = NULL;
    for(unsigned s = 0; s < 2; s++)
    {
        free(rs->hb[s].buf);
        free(rs->hb[s].out);
        rs->hb[s].buf = NULL;
        rs->hb[s].out = NULL;
    }
}

void resampler_reset(struct resampler* rs)
{
    /* Silence stands for the input before the first frame. */
    for(unsigned s = 0; s < rs->halvings; s++)
    {
        memset(rs->hb[s].buf, 0, sizeof(float) * 2 * (HB_TAPS - 1));
        rs->hb[s].count = HB_TAPS - 1;
        rs->hb[s].pos = 0;
    }
    if(!rs->buf)
        return;
    memset(rs->buf, 0, sizeof(float) * 2 * (RS_TAPS - 1));
    rs->count = RS_TAPS - 1;
    rs->pos = RS_TAPS - 1;
    rs->phase = 0;
}

size_t resampler_max_out(const struct resampler* rs, size_t n)
{
    for(unsigned s = 0; s < rs->halvings; s++)
        n = (n + HB_TAPS) / 2 + 1;
    if(rs->up == rs->down)
        return n;
    return (n * rs->up + rs->down - 1) / rs->down + 1;
}

/* Halves the rate of n (at most HB_CHUNK) frames through stage s: one
   output frame for every two input frames, into the stage's buffer. */
static size_t halve(struct resampler* rs, unsigned s, const float* in, size_t n)
{
    float* b = rs->hb[s].buf;
    const float* c = rs->hb_coef;
    size_t keep = rs->hb[s].count - rs->hb[s].pos;
    memmove(b, b + 2 * rs->hb[s].pos, sizeof(float) * 2 * keep);
    memcpy(b + 2 * keep, in, sizeof(float) * 2 * n);
    rs->hb[s].count = keep + n;
    rs->hb[s].pos = 0;
    size_t produced = 0;
    float* out = rs->hb[s].out;
    for(; rs->hb[s].pos + HB_TAPS <= rs->hb[s].count; rs->hb[s].pos += 2)
    {
        const float* x = b + 2 * rs->hb[s].pos;
        float l = c[0] * x[2 * HB_CENTRE], r = c[0] * x[2 * HB_CENTRE + 1];
        for(unsigned m = 1; m <= HB_SIDE; m++)
        {
            size_t lo = HB_CENTRE - (2 * m - 1), hi = HB_CENTRE + (2 * m - 1);
            l += c[m] * (x[2 * lo] + x[2 * hi]);
            r += c[m] * (x[2 * lo + 1] + x[2 * hi + 1]);
        }
        out[2 * produced] = l;
        out[2 * produced + 1] = r;
        produced++;
    }
    return produced;
}

/* The polyphase filter, at its own input rate. */
static size_t filter(struct resampler* rs, const float* in, size_t n, float* out)
{
    if(rs->up == rs->down)
    {
        memcpy(out, in, sizeof(float) * 2 * n);
        return n;
    }
    size_t produced = 0;
    while(n > 0)
    {
        /* Keep only the RS_TAPS - 1 frames the next output still needs. */
        size_t start = rs->pos - (RS_TAPS - 1);
        if(start > 0)
        {
            memmove(rs->buf, rs->buf + 2 * start, sizeof(float) * 2 * (rs->count - start));
            rs->count -= start;
            rs->pos -= start;
        }
        size_t take = RS_TAPS - 1 + RS_CHUNK - rs->count;
        if(take > n)
            take = n;
        memcpy(rs->buf + 2 * rs->count, in, sizeof(float) * 2 * take);
        rs->count += take;
        in += 2 * take;
        n -= take;
        while(rs->pos < rs->count)
        {
            const float* c = rs->coef + (size_t)rs->phase * 2 * RS_TAPS;
            const float* x = rs->buf + 2 * (rs->pos - (RS_TAPS - 1));
            /* Four running sums, one per lane of a 4-float vector (left and
               right of even taps, left and right of odd taps): the compiler
               turns the loop into one SIMD multiply-add per two taps, and
               the order of the additions, hence the result, is fixed. */
            float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
            for(unsigned j = 0; j < 2 * RS_TAPS; j += 4)
            {
                a0 += c[j] * x[j];
                a1 += c[j + 1] * x[j + 1];
                a2 += c[j + 2] * x[j + 2];
                a3 += c[j + 3] * x[j + 3];
            }
            out[2 * produced] = a0 + a2;
            out[2 * produced + 1] = a1 + a3;
            produced++;
            rs->phase += rs->down;
            while(rs->phase >= rs->up)
            {
                rs->phase -= rs->up;
                rs->pos++;
            }
        }
    }
    return produced;
}

size_t resampler_process(struct resampler* rs, const float* in, size_t n, float* out)
{
    if(!rs->halvings)
        return filter(rs, in, n, out);
    size_t produced = 0;
    while(n > 0)
    {
        size_t k = n < HB_CHUNK ? n : HB_CHUNK;
        size_t m = halve(rs, 0, in, k);
        const float* x = rs->hb[0].out;
        if(rs->halvings == 2)
        {
            m = halve(rs, 1, x, m);
            x = rs->hb[1].out;
        }
        produced += filter(rs, x, m, out + 2 * produced);
        in += 2 * k;
        n -= k;
    }
    return produced;
}
