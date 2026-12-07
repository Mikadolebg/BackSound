#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "decoder.h"
#include "fake.h"
#include "file.h"
#include "helpers.h"
#include "mp3.h"

#define TWO_PI 6.283185307179586

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_fail_open, g_fail_frames, g_upmix;
static long g_frames;

struct decoder
{
    double phase;
    const struct audio_info* stream;
    uint32_t pending; /* samples of the current unit not given yet */
    /* Vorbis, as the coprocessor reads it (daemon/decoder_ps4.c): the header
       pages taken at once; then each page's samples given 1024 at a time
       with nothing said taken, the page said taken with the last. */
    int headers_seen;
    int reset;           /* since a seek: the next page's start unknown */
    int64_t granule;     /* of the last page done, -1 when unknown */
    uint32_t page_bytes; /* of the page being given, 0 between pages */
};

#define VORBIS_PIECE 1024

static int vorbis_unit(struct decoder* d, const struct audio_unit* u, uint32_t offset, int16_t* pcm,
                       uint32_t* consumed, uint32_t* pcm_bytes)
{
    const uint8_t* p = u->data + offset;
    uint32_t n = offset < u->size ? u->size - offset : 0;
    int ch = d->stream->channels;
    *consumed = *pcm_bytes = 0;
    if(!d->page_bytes)
    {
        int64_t g;
        uint32_t len, taken = 0;
        /* The header pages (position 0, or -1 for a piece of one), all
           those given, in one call. */
        while(!d->headers_seen && (len = ogg_page_at(p + taken, n - taken, &g)) && g <= 0)
            taken += len;
        if(taken)
        {
            d->headers_seen = 1;
            d->granule = d->reset ? -1 : 0;
            *consumed = taken;
            return 0;
        }
        len = ogg_page_at(p, n, &g);
        /* A piece of a page, or a page longer than a call takes: refused,
           as on the console. */
        if(!len || len > VORBIS_WINDOW)
            return -4;
        /* An audio page that ends inside a packet, or has no position:
           refused, as the console's decoder refuses it. */
        if(p[26] && (p[27 + p[26] - 1] == 255 || g < 0) && d->headers_seen)
            return -5;
        if(!d->headers_seen)
            return -3; /* audio before the headers */
        d->pending = 0;
        if(g >= 0)
        {
            if(d->granule >= 0 && g > d->granule)
                d->pending = (uint32_t)(g - d->granule);
            d->granule = g;
        }
        d->page_bytes = len;
    }
    uint32_t samples = d->pending < VORBIS_PIECE ? d->pending : VORBIS_PIECE;
    d->pending -= samples;
    double step = TWO_PI * 1000.0 / d->stream->sample_rate;
    for(unsigned i = 0; i < samples; i++)
    {
        int16_t v = (int16_t)(sin(d->phase) * 16384.0);
        d->phase += step;
        for(int c = 0; c < ch; c++)
            pcm[i * ch + c] = v;
    }
    if(!d->pending)
    {
        *consumed = d->page_bytes;
        d->page_bytes = 0;
    }
    *pcm_bytes = samples * (uint32_t)ch * 2;
    pthread_mutex_lock(&g_lock);
    g_frames++;
    pthread_mutex_unlock(&g_lock);
    return 0;
}

void fake_decoder_set(int fail_open, int fail_frames, int upmix_mono)
{
    pthread_mutex_lock(&g_lock);
    g_fail_open = fail_open;
    g_fail_frames = fail_frames;
    g_upmix = upmix_mono;
    g_frames = 0;
    pthread_mutex_unlock(&g_lock);
}

long fake_decoder_frames(void)
{
    pthread_mutex_lock(&g_lock);
    long n = g_frames;
    pthread_mutex_unlock(&g_lock);
    return n;
}

int decoder_global_init(void)
{
    return 0;
}

int decoder_open(struct decoder** out, const struct audio_info* info)
{
    pthread_mutex_lock(&g_lock);
    int fail = g_fail_open;
    pthread_mutex_unlock(&g_lock);
    if(fail)
        return fail;
    *out = calloc(1, sizeof(**out));
    if(!*out)
        return -1;
    (*out)->stream = info;
    return 0;
}

void decoder_close(struct decoder* d)
{
    free(d);
}

void decoder_reset(struct decoder* d)
{
    d->phase = 0.0;
    d->pending = 0;
    /* Vorbis: the console's decoder is made again, and reads the headers
       again. */
    d->headers_seen = 0;
    d->reset = 1;
    d->granule = -1;
    d->page_bytes = 0;
}

int decoder_unit(struct decoder* d, const struct audio_unit* u, uint32_t offset, int16_t* pcm, uint32_t* consumed,
                 uint32_t* pcm_bytes)
{
    pthread_mutex_lock(&g_lock);
    int fail = g_fail_frames, upmix = g_upmix;
    pthread_mutex_unlock(&g_lock);
    if(fail)
        return fail;
    /* PCM is turned as on the console: no decoder there either. */
    if(d->stream->codec == AUDIO_PCM)
        return audio_pcm_unit(d->stream, u, offset, pcm, consumed, pcm_bytes);
    if(d->stream->codec == AUDIO_VORBIS)
        return vorbis_unit(d, u, offset, pcm, consumed, pcm_bytes);
    const uint8_t* frame = u->data + offset;
    uint32_t size = u->size - offset;
    /* An MP3 frame must be one. The other formats' units give the samples
       they say, as the console's decoders do. */
    struct mp3_header h = {.channels = u->channels, .sample_rate = u->sample_rate};
    if(d->stream->codec == AUDIO_MP3 && (!mp3_parse_header(frame, &h) || h.bytes != size))
        return -2;
    int ch = h.channels == 2 || upmix ? 2 : 1;
    if(!d->pending)
        d->pending = d->stream->codec == AUDIO_MP3 ? h.samples : u->samples;
    uint32_t most = DECODER_MAX_FRAMES;
    uint32_t samples = d->pending < most ? d->pending : most;
    d->pending -= samples;
    double step = TWO_PI * 1000.0 / h.sample_rate;
    for(unsigned i = 0; i < samples; i++)
    {
        int16_t v = (int16_t)(sin(d->phase) * 16384.0);
        d->phase += step;
        for(int c = 0; c < ch; c++)
            pcm[i * ch + c] = v;
    }
    *consumed = d->pending ? 0 : size;
    *pcm_bytes = samples * (uint32_t)ch * 2;
    pthread_mutex_lock(&g_lock);
    g_frames++;
    pthread_mutex_unlock(&g_lock);
    return 0;
}
