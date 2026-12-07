#include "mic.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "output.h"
#include "trace.h"

/* One second: room for MIC_MAX_FRAMES plus the largest push (a WebSocket
   frame is at most WS_MAX_PAYLOAD, a few hundred ms). */
#define RING_FRAMES MIC_RATE
/* Audio is appended in chunks small enough to trim after each. */
#define CHUNK_FRAMES (RING_FRAMES - MIC_MAX_FRAMES)

struct mic
{
    pthread_mutex_t lock;
    mic_notify_fn notify;
    void* ctx;
    void (*wake)(void* ctx);
    void* wake_ctx;

    int enabled;
    int muted;
    uint32_t volume;
    unsigned stream; /* the stream on, 0 when none */
    unsigned last_id;

    int16_t* ring; /* RING_FRAMES stereo frames */
    size_t head;   /* the oldest frame */
    size_t count;
    int priming; /* waiting for MIC_PRIME_FRAMES */
    uint8_t carry[MIC_FRAME_BYTES]; /* the start of a frame split by a push */
    size_t carry_len;

    /* For the trace at the end of a stream: whether the queue's bounds
       suit the network. */
    uint64_t frames_in;
    uint64_t frames_dropped;
    unsigned underruns;
};

static void notify(struct mic* m)
{
    if(m->notify)
        m->notify(m->ctx);
}

int mic_create(struct mic** out, int enabled, uint32_t volume, mic_notify_fn notify_fn, void* ctx)
{
    struct mic* m = calloc(1, sizeof(*m));
    if(!m)
        return -1;
    m->ring = malloc(sizeof(int16_t) * 2 * RING_FRAMES);
    if(!m->ring || pthread_mutex_init(&m->lock, NULL) != 0)
    {
        free(m->ring);
        free(m);
        return -1;
    }
    m->enabled = enabled != 0;
    m->volume = volume > 100 ? 100 : volume;
    m->notify = notify_fn;
    m->ctx = ctx;
    *out = m;
    return 0;
}

void mic_destroy(struct mic* m)
{
    if(!m)
        return;
    pthread_mutex_destroy(&m->lock);
    free(m->ring);
    free(m);
}

void mic_set_wake(struct mic* m, void (*wake)(void* ctx), void* ctx)
{
    pthread_mutex_lock(&m->lock);
    m->wake = wake;
    m->wake_ctx = ctx;
    pthread_mutex_unlock(&m->lock);
}

/* Under lock: the stream is over; its figures traced. */
static void close_stream(struct mic* m)
{
    trace("mic: stream %u ended: %llu ms received, %llu ms dropped, %u underruns", m->stream,
          (unsigned long long)(m->frames_in * 1000 / MIC_RATE),
          (unsigned long long)(m->frames_dropped * 1000 / MIC_RATE), m->underruns);
    m->stream = 0;
    m->count = 0;
    m->carry_len = 0;
}

void mic_set_enabled(struct mic* m, int enabled)
{
    pthread_mutex_lock(&m->lock);
    int changed = m->enabled != (enabled != 0);
    m->enabled = enabled != 0;
    if(!m->enabled && m->stream)
        close_stream(m);
    pthread_mutex_unlock(&m->lock);
    if(changed)
        notify(m);
}

void mic_set_muted(struct mic* m, int muted)
{
    pthread_mutex_lock(&m->lock);
    int changed = m->muted != (muted != 0);
    m->muted = muted != 0;
    pthread_mutex_unlock(&m->lock);
    if(changed)
        notify(m);
}

void mic_set_volume(struct mic* m, uint32_t volume)
{
    if(volume > 100)
        volume = 100;
    pthread_mutex_lock(&m->lock);
    int changed = m->volume != volume;
    m->volume = volume;
    pthread_mutex_unlock(&m->lock);
    if(changed)
        notify(m);
}

void mic_get(struct mic* m, struct mic_state* s)
{
    pthread_mutex_lock(&m->lock);
    s->enabled = m->enabled;
    s->live = m->stream != 0;
    s->muted = m->muted;
    s->volume = m->volume;
    pthread_mutex_unlock(&m->lock);
}

unsigned mic_begin(struct mic* m)
{
    pthread_mutex_lock(&m->lock);
    if(!m->enabled)
    {
        pthread_mutex_unlock(&m->lock);
        return 0;
    }
    int was_live = m->stream != 0;
    if(was_live)
        close_stream(m);
    if(++m->last_id == 0)
        m->last_id = 1;
    m->stream = m->last_id;
    m->count = 0;
    m->carry_len = 0;
    m->priming = 1;
    m->frames_in = m->frames_dropped = 0;
    m->underruns = 0;
    unsigned id = m->stream;
    pthread_mutex_unlock(&m->lock);
    trace("mic: stream %u on", id);
    if(!was_live)
        notify(m);
    return id;
}

/* Under lock: appends whole frames, dropping the oldest audio beyond
   MIC_MAX_FRAMES. */
static void append(struct mic* m, const uint8_t* data, size_t frames)
{
    m->frames_in += frames;
    while(frames)
    {
        size_t n = frames < CHUNK_FRAMES ? frames : CHUNK_FRAMES;
        for(size_t i = 0; i < n; i++)
        {
            size_t at = (m->head + m->count + i) % RING_FRAMES;
            memcpy(&m->ring[2 * at], data + i * MIC_FRAME_BYTES, MIC_FRAME_BYTES);
        }
        m->count += n;
        data += n * MIC_FRAME_BYTES;
        frames -= n;
        if(m->count > MIC_MAX_FRAMES)
        {
            size_t drop = m->count - MIC_PRIME_FRAMES;
            m->head = (m->head + drop) % RING_FRAMES;
            m->count -= drop;
            m->frames_dropped += drop;
        }
    }
}

int mic_push(struct mic* m, unsigned id, const void* data, size_t bytes)
{
    const uint8_t* p = data;
    pthread_mutex_lock(&m->lock);
    if(id == 0 || id != m->stream)
    {
        pthread_mutex_unlock(&m->lock);
        return -1;
    }
    while(bytes && m->carry_len)
    {
        m->carry[m->carry_len++] = *p++;
        bytes--;
        if(m->carry_len == MIC_FRAME_BYTES)
        {
            append(m, m->carry, 1);
            m->carry_len = 0;
        }
    }
    size_t frames = bytes / MIC_FRAME_BYTES;
    append(m, p, frames);
    m->carry_len = bytes % MIC_FRAME_BYTES;
    memcpy(m->carry, p + frames * MIC_FRAME_BYTES, m->carry_len);
    void (*wake)(void*) = m->wake;
    void* wake_ctx = m->wake_ctx;
    pthread_mutex_unlock(&m->lock);
    if(wake)
        wake(wake_ctx);
    return 0;
}

void mic_end(struct mic* m, unsigned id)
{
    pthread_mutex_lock(&m->lock);
    int ended = id != 0 && id == m->stream;
    if(ended)
        close_stream(m);
    pthread_mutex_unlock(&m->lock);
    if(ended)
        notify(m);
}

void mic_stop(struct mic* m)
{
    pthread_mutex_lock(&m->lock);
    int ended = m->stream != 0;
    if(ended)
        close_stream(m);
    pthread_mutex_unlock(&m->lock);
    if(ended)
        notify(m);
}

int mic_streaming(struct mic* m)
{
    pthread_mutex_lock(&m->lock);
    int on = m->stream != 0;
    pthread_mutex_unlock(&m->lock);
    return on;
}

void mic_mix(struct mic* m, float* grain, size_t frames)
{
    pthread_mutex_lock(&m->lock);
    if(!m->stream || (m->priming && m->count < MIC_PRIME_FRAMES))
    {
        pthread_mutex_unlock(&m->lock);
        return;
    }
    m->priming = 0;
    size_t n = frames < m->count ? frames : m->count;
    if(n < frames)
    {
        /* The network fell behind: what is there plays, then silence
           until the queue holds MIC_PRIME_FRAMES again. */
        m->underruns++;
        m->priming = 1;
    }
    /* Muted, the audio is still taken, so the delay stays the same. */
    float g = m->muted ? 0.0f : output_gain(m->volume) / 32768.0f;
    for(size_t i = 0; i < n; i++)
    {
        size_t at = (m->head + i) % RING_FRAMES;
        grain[2 * i] += (float)m->ring[2 * at] * g;
        grain[2 * i + 1] += (float)m->ring[2 * at + 1] * g;
    }
    m->head = (m->head + n) % RING_FRAMES;
    m->count -= n;
    pthread_mutex_unlock(&m->lock);
    for(size_t i = 0; i < 2 * n; i++)
        grain[i] = grain[i] > 1.0f ? 1.0f : grain[i] < -1.0f ? -1.0f : grain[i];
}
