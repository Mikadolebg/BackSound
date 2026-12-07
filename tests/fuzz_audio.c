/* libFuzzer target for the readers of every format (common/audio.h): what
   a file is, its titles, every unit from the start and from the middle,
   the PCM samples turned into 16-bit ones, and the converter to 48 kHz
   built for each unit's rate and fed as the player feeds it. Files sent
   from the remote control page reach these readers, so any bytes must be
   read within their bounds, and any rate they claim must be refused or
   converted within the player's buffers.

   build/build.sh fuzz [SECONDS] runs it on tests/data. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "audio.h"
#include "resample.h"

#define MAX_UNITS 20000 /* per pass: a big input ends anyway */
#define CONVERTED 32    /* units converted per pass, besides rate changes */
#define OUT_RATE  48000
#define PIECE     1152  /* frames converted at a time, as the player does */
#define OUT_ROOM  (PIECE * RS_MAX_RATIO + 2)

static struct audio_reader g_reader;
static int16_t g_pcm[AUDIO_PCM_FRAMES * 2];
static float g_in[PIECE * 2], g_out[OUT_ROOM * 2];
static struct resampler g_rs;
static uint32_t g_rs_rate;

/* A unit's frames through the converter for its rate: silence, or the PCM
   samples when there are some. */
static void convert(const struct audio_unit* u, uint32_t pcm_bytes)
{
    if(u->sample_rate != g_rs_rate)
    {
        resampler_free(&g_rs);
        g_rs_rate = 0;
        if(resampler_init(&g_rs, u->sample_rate, OUT_RATE) != 0)
            return;
        g_rs_rate = u->sample_rate;
    }
    size_t frames = u->samples < PIECE ? u->samples : PIECE;
    memset(g_in, 0, sizeof(float) * 2 * frames);
    for(size_t i = 0; i < 2 * frames && i < pcm_bytes / 2; i++)
        g_in[i] = (float)g_pcm[i] / 32768.0f;
    size_t most = resampler_max_out(&g_rs, frames);
    if(most > OUT_ROOM)
        abort(); /* a rate the player would overrun its buffer with */
    if(resampler_process(&g_rs, g_in, frames, g_out) > most)
        abort();
}

static void read_units(int fd, const struct audio_info* info, uint64_t ms)
{
    struct audio_unit u;
    audio_reader_init(&g_reader, fd, info, ms);
    for(int i = 0; i < MAX_UNITS && audio_reader_next(&g_reader, &u) == 1; i++)
    {
        uint32_t used = 0, bytes = 0;
        if(info->codec == AUDIO_PCM)
            audio_pcm_unit(info, &u, 0, g_pcm, &used, &bytes);
        /* The first units, and each change of rate: converting them all
           would find nothing more, at a fraction of the speed. */
        if(i < CONVERTED || u.sample_rate != g_rs_rate)
            convert(&u, bytes);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    int fd = memfd_create("fuzz", 0);
    if(fd < 0)
        return 0;
    if(write(fd, data, size) == (ssize_t)size)
    {
        struct audio_info info;
        struct audio_tags tags;
        if(audio_probe_fd(fd, &info, &tags) == 0)
        {
            read_units(fd, &info, 0);
            read_units(fd, &info, info.duration_ms / 2);
        }
    }
    close(fd);
    return 0;
}
