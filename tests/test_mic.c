/* The microphone's queue: silence while it fills, order kept, frames
   split across pushes, the delay bounded, an underrun, volume and mute,
   mixing kept within full scale, streams replaced, the setting off, and
   the notifications.

   usage: test_mic */
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "mic.h"

#define GRAIN 1024

static int g_notified;
static int g_woken;

static void on_notify(void* ctx)
{
    (void)ctx;
    g_notified++;
}

static void on_wake(void* ctx)
{
    (void)ctx;
    g_woken++;
}

/* Frames whose left sample is start + i and right sample -(start + i). */
static void ramp(int16_t* pcm, size_t frames, int start)
{
    for(size_t i = 0; i < frames; i++)
    {
        pcm[2 * i] = (int16_t)(start + (int)i);
        pcm[2 * i + 1] = (int16_t)-(start + (int)i);
    }
}

static void constant(int16_t* pcm, size_t frames, int16_t v)
{
    for(size_t i = 0; i < 2 * frames; i++)
        pcm[i] = v;
}

static int all_zero(const float* g, size_t frames)
{
    for(size_t i = 0; i < 2 * frames; i++)
        if(g[i] != 0.0f)
            return 0;
    return 1;
}

int main(void)
{
    static int16_t pcm[2 * 16000];
    static float grain[2 * GRAIN];
    struct mic* m;
    CHECK_EQ_INT(mic_create(&m, 1, 100, on_notify, NULL), 0);
    mic_set_wake(m, on_wake, NULL);
    CHECK_EQ_INT(mic_streaming(m), 0);

    /* A stream starts: live, and silence until the queue fills. */
    unsigned id = mic_begin(m);
    CHECK(id != 0);
    CHECK_EQ_INT(g_notified, 1);
    struct mic_state s;
    mic_get(m, &s);
    CHECK(s.enabled && s.live && !s.muted && s.volume == 100);
    CHECK_EQ_INT(mic_streaming(m), 1);
    ramp(pcm, 1000, 0);
    CHECK_EQ_INT(mic_push(m, id, pcm, 1000 * 4), 0);
    CHECK_EQ_INT(g_woken, 1);
    memset(grain, 0, sizeof(grain));
    mic_mix(m, grain, GRAIN);
    CHECK(all_zero(grain, GRAIN));

    /* Once primed, the audio comes out in order, at full volume. */
    ramp(pcm, 2000, 1000);
    CHECK_EQ_INT(mic_push(m, id, pcm, 2000 * 4), 0);
    memset(grain, 0, sizeof(grain));
    mic_mix(m, grain, GRAIN);
    CHECK(grain[0] == 0.0f && grain[2 * 5] == 5.0f / 32768.0f && grain[2 * 5 + 1] == -5.0f / 32768.0f);
    CHECK(grain[2 * 1023] == 1023.0f / 32768.0f);
    memset(grain, 0, sizeof(grain));
    mic_mix(m, grain, GRAIN);
    CHECK(grain[0] == 1024.0f / 32768.0f);
    /* 952 frames left: an underrun, the rest silent. */
    memset(grain, 0, sizeof(grain));
    mic_mix(m, grain, GRAIN);
    CHECK(grain[2 * 951] == 2999.0f / 32768.0f && grain[2 * 952] == 0.0f);
    /* Then silence until primed again. */
    ramp(pcm, 2000, 0);
    CHECK_EQ_INT(mic_push(m, id, pcm, 2000 * 4), 0);
    memset(grain, 0, sizeof(grain));
    mic_mix(m, grain, GRAIN);
    CHECK(all_zero(grain, GRAIN));

    /* A frame split across pushes: 3 bytes, then the rest with more. */
    ramp(pcm, 100, 7000);
    const uint8_t* bytes = (const uint8_t*)pcm;
    CHECK_EQ_INT(mic_push(m, id, bytes, 3), 0);
    CHECK_EQ_INT(mic_push(m, id, bytes + 3, 100 * 4 - 3), 0);
    memset(grain, 0, sizeof(grain));
    mic_mix(m, grain, GRAIN); /* 2100 queued: primed */
    CHECK(grain[0] == 0.0f);
    mic_mix(m, grain, GRAIN);
    memset(grain, 0, sizeof(grain));
    mic_mix(m, grain, GRAIN); /* the last 52 frames: 2000 + 100 - 2048 */
    CHECK(grain[0] == 7048.0f / 32768.0f && grain[2 * 51] == 7099.0f / 32768.0f &&
          grain[2 * 51 + 1] == -7099.0f / 32768.0f);

    /* Too much audio: the oldest is dropped down to MIC_PRIME_FRAMES. */
    ramp(pcm, 12000, 0);
    CHECK_EQ_INT(mic_push(m, id, pcm, 12000 * 4), 0);
    memset(grain, 0, sizeof(grain));
    mic_mix(m, grain, GRAIN);
    CHECK(grain[0] == (float)(12000 - MIC_PRIME_FRAMES) / 32768.0f);
    mic_mix(m, grain, GRAIN);
    memset(grain, 0, sizeof(grain));
    mic_mix(m, grain, GRAIN);
    CHECK(all_zero(grain, GRAIN));

    /* Volume, mute, and the mix kept within full scale. */
    constant(pcm, 3000, 16384);
    CHECK_EQ_INT(mic_push(m, id, pcm, 3000 * 4), 0);
    g_notified = 0;
    mic_set_volume(m, 50);
    mic_set_volume(m, 50);
    CHECK_EQ_INT(g_notified, 1);
    memset(grain, 0, sizeof(grain));
    mic_mix(m, grain, GRAIN);
    CHECK(grain[0] == 0.5f * 0.25f);
    mic_set_volume(m, 100);
    for(size_t i = 0; i < 2 * GRAIN; i++)
        grain[i] = 0.9f;
    mic_mix(m, grain, GRAIN);
    CHECK(grain[0] == 1.0f && grain[2 * GRAIN - 1] == 1.0f);
    mic_set_muted(m, 1);
    mic_get(m, &s);
    CHECK(s.muted);
    constant(pcm, 3000, 16384);
    CHECK_EQ_INT(mic_push(m, id, pcm, 3000 * 4), 0);
    memset(grain, 0, sizeof(grain));
    mic_mix(m, grain, GRAIN);
    CHECK(all_zero(grain, GRAIN));
    mic_set_muted(m, 0);

    /* A new stream replaces the old one, which can no longer push. */
    g_notified = 0;
    unsigned id2 = mic_begin(m);
    CHECK(id2 != 0 && id2 != id);
    CHECK_EQ_INT(g_notified, 0); /* still live */
    CHECK_EQ_INT(mic_push(m, id, pcm, 400), -1);
    mic_end(m, id);
    CHECK_EQ_INT(mic_streaming(m), 1);
    mic_end(m, id2);
    CHECK_EQ_INT(mic_streaming(m), 0);
    CHECK_EQ_INT(g_notified, 1);
    CHECK_EQ_INT(mic_push(m, id2, pcm, 400), -1);
    memset(grain, 0, sizeof(grain));
    mic_mix(m, grain, GRAIN);
    CHECK(all_zero(grain, GRAIN));

    /* The setting off ends the stream and refuses new ones. */
    unsigned id3 = mic_begin(m);
    CHECK(id3 != 0);
    mic_set_enabled(m, 0);
    CHECK_EQ_INT(mic_streaming(m), 0);
    CHECK_EQ_INT(mic_push(m, id3, pcm, 400), -1);
    CHECK_EQ_INT(mic_begin(m), 0);
    mic_get(m, &s);
    CHECK(!s.enabled && !s.live);
    mic_set_enabled(m, 1);
    CHECK(mic_begin(m) != 0);

    mic_destroy(m);
    return check_report("test_mic");
}
