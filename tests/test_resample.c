/* The 48 kHz conversion: gain, frequency, distortion, chunking, the usual
   rates under it, and the rates above 48 kHz halved first. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "resample.h"

#define TWO_PI 6.283185307179586

/* Least-squares fit of a sine of known frequency (amplitude and phase) to
   the signal; returns the signal-to-residual ratio in dB. */
static double sine_snr(const float* x, size_t n, size_t stride, double freq, double rate, double* amp)
{
    double ss = 0, sc = 0, cc = 0, xs = 0, xc = 0;
    for(size_t i = 0; i < n; i++)
    {
        double s = sin(TWO_PI * freq * i / rate), c = cos(TWO_PI * freq * i / rate), v = x[i * stride];
        ss += s * s, sc += s * c, cc += c * c, xs += v * s, xc += v * c;
    }
    double det = ss * cc - sc * sc;
    double a = (xs * cc - xc * sc) / det, b = (xc * ss - xs * sc) / det;
    double sig = 0, err = 0;
    for(size_t i = 0; i < n; i++)
    {
        double fit = a * sin(TWO_PI * freq * i / rate) + b * cos(TWO_PI * freq * i / rate);
        double v = x[i * stride];
        sig += fit * fit;
        err += (v - fit) * (v - fit);
    }
    *amp = sqrt(a * a + b * b);
    return 10.0 * log10(sig / (err > 1e-30 ? err : 1e-30));
}

/* Output frames before the filters are full: theirs, and 35 input frames
   per halving (71 taps). */
static size_t lead(uint32_t rate)
{
    return rate > 48000 ? 4 * 71 * 48000 / rate + 2 * RS_TAPS : 2 * RS_TAPS * 48000 / rate;
}

static size_t run(struct resampler* rs, const float* in, size_t n, float* out, size_t chunk)
{
    size_t produced = 0;
    for(size_t done = 0; done < n;)
    {
        size_t k = n - done < chunk ? n - done : chunk;
        produced += resampler_process(rs, in + 2 * done, k, out + 2 * produced);
        done += k;
    }
    return produced;
}

static void test_rate(uint32_t rate)
{
    const size_t n = rate * 2; /* 2 s */
    float* in = malloc(sizeof(float) * 2 * n);
    size_t cap = n * 48000 / rate + 64;
    float* out = malloc(sizeof(float) * 2 * cap);
    float* out2 = malloc(sizeof(float) * 2 * cap);
    struct resampler rs;
    CHECK_EQ_INT(resampler_init(&rs, rate, 48000), 0);

    /* A constant comes out as the same constant once the filter is full. */
    for(size_t i = 0; i < 2 * n; i++)
        in[i] = 0.25f;
    size_t m = run(&rs, in, n, out, 1152);
    CHECK(m + 2 >= n * 48000 / rate && m <= n * 48000 / rate + 2);
    double worst = 0;
    for(size_t i = lead(rate); i < m; i++)
        worst = fmax(worst, fabs(out[2 * i] - 0.25) + fabs(out[2 * i + 1] - 0.25));
    CHECK(worst < 1e-4);

    /* A 1 kHz sine keeps its amplitude and frequency, with less than
       -70 dB of everything else. */
    resampler_reset(&rs);
    for(size_t i = 0; i < n; i++)
    {
        float v = (float)(0.5 * sin(TWO_PI * 1000.0 * i / rate));
        in[2 * i] = v;
        in[2 * i + 1] = -v;
    }
    m = run(&rs, in, n, out, 1152);
    size_t skip = 2 * lead(rate);
    double amp_l, amp_r;
    double snr_l = sine_snr(out + 2 * skip, m - skip, 2, 1000.0, 48000.0, &amp_l);
    double snr_r = sine_snr(out + 2 * skip + 1, m - skip, 2, 1000.0, 48000.0, &amp_r);
    printf("  %5u Hz -> 48000 Hz: %zu frames out, SNR %.1f dB, amplitude %.5f\n", rate, m, snr_l, amp_l);
    CHECK(snr_l > 70.0 && snr_r > 70.0);
    CHECK(fabs(amp_l - 0.5) < 0.005 && fabs(amp_r - 0.5) < 0.005);

    /* Any chunking gives the same samples, bit for bit. */
    resampler_reset(&rs);
    size_t m2 = 0;
    srand(rate);
    for(size_t done = 0; done < n;)
    {
        size_t k = 1 + (size_t)(rand() % 3000);
        if(k > n - done)
            k = n - done;
        m2 += resampler_process(&rs, in + 2 * done, k, out2 + 2 * m2);
        done += k;
    }
    CHECK_EQ_INT(m2, m);
    CHECK(memcmp(out, out2, sizeof(float) * 2 * m) == 0);
    resampler_free(&rs);
    free(in);
    free(out);
    free(out2);
}

static void test_limits(void)
{
    struct resampler rs;
    /* Odd, or still above after two halvings. */
    CHECK_EQ_INT(resampler_init(&rs, 96001, 48000), -1);
    CHECK_EQ_INT(resampler_init(&rs, 384000, 48000), -1);
    CHECK_EQ_INT(resampler_init(&rs, 0, 48000), -1);
    /* Under a sixth of the output rate: more than six output frames per
       input frame. 7.35 kHz is an ADTS rate. */
    CHECK_EQ_INT(resampler_init(&rs, 7350, 48000), -1);
    CHECK_EQ_INT(resampler_init(&rs, 7999, 48000), -1);
    CHECK_EQ_INT(resampler_init(&rs, 1, 48000), -1);
    /* A rate that is no usual one would need tens of thousands of phases. */
    CHECK_EQ_INT(resampler_init(&rs, 44101, 48000), -1);
    CHECK_EQ_INT(resampler_init(&rs, 47999, 48000), -1);
    CHECK_EQ_INT(resampler_init(&rs, 88202, 48000), -1);
    /* 11.025 kHz needs the most phases of the usual rates: 640. */
    CHECK_EQ_INT(resampler_init(&rs, 11025, 48000), 0);
    CHECK_EQ_INT(rs.up, 640);
    resampler_free(&rs);
    /* Same rate: copied as is, without delay. */
    CHECK_EQ_INT(resampler_init(&rs, 48000, 48000), 0);
    float in[8] = {1, 2, 3, 4, 5, 6, 7, 8}, out[8];
    CHECK_EQ_INT(resampler_process(&rs, in, 4, out), 4);
    CHECK(memcmp(in, out, sizeof(in)) == 0);
    CHECK_EQ_INT(resampler_max_out(&rs, 1152), 1152);
    resampler_free(&rs);
    /* The output bound holds for one MP3 frame at every rate. */
    static const uint32_t rates[] = {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100};
    for(size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
    {
        CHECK_EQ_INT(resampler_init(&rs, rates[i], 48000), 0);
        static float buf[2 * 1152], dst[2 * 1152 * 6 + 8];
        memset(buf, 0, sizeof(buf));
        size_t bound = resampler_max_out(&rs, 1152);
        for(int k = 0; k < 50; k++)
            CHECK(resampler_process(&rs, buf, 1152, dst) <= bound);
        resampler_free(&rs);
    }
}

/* At 96 kHz a 30 kHz tone would fold back to 18 kHz: it is removed (less
   than -80 dB), while 18 kHz passes whole. */
static void test_alias(void)
{
    const size_t n = 96000;
    float* in = malloc(sizeof(float) * 2 * n);
    float* out = malloc(sizeof(float) * 2 * (n / 2 + 64));
    struct resampler rs;
    CHECK_EQ_INT(resampler_init(&rs, 96000, 48000), 0);
    static const double freqs[] = {30000.0, 18000.0};
    for(size_t f = 0; f < 2; f++)
    {
        resampler_reset(&rs);
        for(size_t i = 0; i < n; i++)
            in[2 * i] = in[2 * i + 1] = (float)(0.5 * sin(TWO_PI * freqs[f] * i / 96000.0));
        size_t m = run(&rs, in, n, out, 1152), skip = 2 * lead(96000);
        double peak = 0, amp;
        for(size_t i = skip; i < m; i++)
            peak = fmax(peak, fabs(out[2 * i]));
        sine_snr(out + 2 * skip, m - skip, 2, freqs[f], 48000.0, &amp);
        printf("  96000 Hz, %5.0f Hz tone: peak %.6f, amplitude at that frequency %.5f\n", freqs[f], peak, amp);
        if(f == 0)
            CHECK(peak < 0.5 * 1e-4);
        else
            CHECK(fabs(amp - 0.5) < 0.03);
    }
    resampler_free(&rs);
    free(in);
    free(out);
}

int main(void)
{
    static const uint32_t rates[] = {44100, 32000, 22050, 24000, 16000, 11025, 8000,
                                     88200, 96000, 176400, 192000, 64000};
    for(size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
        test_rate(rates[i]);
    test_limits();
    test_alias();
    return check_report("test_resample");
}
