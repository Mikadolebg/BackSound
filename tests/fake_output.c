#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "fake.h"
#include "output.h"

/* Frames kept for signal checks: 4 s at 48 kHz. */
#define KEEP_FRAMES (4 * OUTPUT_RATE)

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_refuse;
static unsigned g_delay_us;
static size_t g_frames;
static int g_open;
static int g_playing;
static int g_playing_calls;
static float g_keep[2 * KEEP_FRAMES];

struct output
{
    int unused;
};

void fake_output_set(int refuse, unsigned delay_us)
{
    pthread_mutex_lock(&g_lock);
    g_refuse = refuse;
    g_delay_us = delay_us;
    pthread_mutex_unlock(&g_lock);
}

void fake_output_reset(void)
{
    pthread_mutex_lock(&g_lock);
    g_frames = 0;
    g_playing = 0;
    g_playing_calls = 0;
    pthread_mutex_unlock(&g_lock);
}

size_t fake_output_frames(void)
{
    pthread_mutex_lock(&g_lock);
    size_t n = g_frames;
    pthread_mutex_unlock(&g_lock);
    return n;
}

int fake_output_open_ports(void)
{
    pthread_mutex_lock(&g_lock);
    int n = g_open;
    pthread_mutex_unlock(&g_lock);
    return n;
}

size_t fake_output_copy(float* out, size_t max)
{
    pthread_mutex_lock(&g_lock);
    size_t n = g_frames < KEEP_FRAMES ? g_frames : KEEP_FRAMES;
    if(n > max)
        n = max;
    memcpy(out, g_keep, sizeof(float) * 2 * n);
    pthread_mutex_unlock(&g_lock);
    return n;
}

int output_open(struct output** out)
{
    pthread_mutex_lock(&g_lock);
    int refuse = g_refuse;
    if(!refuse)
        g_open++;
    pthread_mutex_unlock(&g_lock);
    if(refuse)
        return refuse;
    *out = malloc(sizeof(**out));
    return *out ? 0 : -1;
}

void output_close(struct output* o)
{
    pthread_mutex_lock(&g_lock);
    g_open--;
    pthread_mutex_unlock(&g_lock);
    free(o);
}

int output_write(struct output* o, const float* frames)
{
    (void)o;
    pthread_mutex_lock(&g_lock);
    if(g_frames < KEEP_FRAMES)
    {
        size_t n = KEEP_FRAMES - g_frames < OUTPUT_GRAIN ? KEEP_FRAMES - g_frames : OUTPUT_GRAIN;
        memcpy(g_keep + 2 * g_frames, frames, sizeof(float) * 2 * n);
    }
    g_frames += OUTPUT_GRAIN;
    unsigned delay = g_delay_us;
    pthread_mutex_unlock(&g_lock);
    if(delay)
        usleep(delay);
    return 0;
}

int output_set_playing(int playing)
{
    pthread_mutex_lock(&g_lock);
    g_playing = playing;
    g_playing_calls++;
    pthread_mutex_unlock(&g_lock);
    return 0;
}

int fake_output_playing(void)
{
    pthread_mutex_lock(&g_lock);
    int s = g_playing;
    pthread_mutex_unlock(&g_lock);
    return s;
}

int fake_output_playing_calls(void)
{
    pthread_mutex_lock(&g_lock);
    int n = g_playing_calls;
    pthread_mutex_unlock(&g_lock);
    return n;
}

void output_trace_state(struct output* o)
{
    (void)o;
}
