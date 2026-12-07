#include <stdint.h>
#include <string.h>

#include "fake.h"
#include "output.h"

/* The background port of libSceCustomMusicCore, as daemon/output_core.c
   uses it, with the rules read in the library (firmware 10.50): one port,
   opened for a grain of frames, 16-bit stereo; an output without a port is
   refused. */

#define CORE_PORT_FULL   ((int)0x81380003)
#define CORE_BAD_ARG     ((int)0x81380001)
#define CORE_PORT_CLOSED ((int)0x81380102)

static int g_open, g_started;
static uint32_t g_banned, g_port_volume;
static const int16_t* g_last;
static int16_t g_copy[2 * OUTPUT_GRAIN];

int sceCustomMusicCoreBgmOpen(uint32_t grain, uint32_t restricted)
{
    if(grain != OUTPUT_GRAIN || restricted > 1)
        return CORE_BAD_ARG;
    if(g_open)
        return CORE_PORT_FULL;
    g_open = 1;
    return 0;
}

int sceCustomMusicCoreBgmOutput(const void* frames)
{
    if(!g_open)
        return CORE_PORT_CLOSED;
    if(frames)
    {
        g_last = frames;
        memcpy(g_copy, frames, sizeof(g_copy));
    }
    return 0;
}

int sceCustomMusicCoreBgmStart(void)
{
    if(!g_open)
        return CORE_PORT_CLOSED;
    g_started = 1;
    g_port_volume = 19; /* the registry's default, -6 dB */
    return 0;
}

int sceCustomMusicCoreBgmStop(void)
{
    if(!g_open)
        return CORE_PORT_CLOSED;
    g_started = 0;
    return 0;
}

int sceCustomMusicCoreBgmClose(void)
{
    if(!g_open)
        return CORE_PORT_CLOSED;
    g_open = g_started = 0;
    return 0;
}

/* The port's own volume, not saved. */
int sceCustomMusicCoreBgmSetAudioVolume(uint32_t step)
{
    if(step > 25)
        return CORE_BAD_ARG;
    if(!g_open)
        return CORE_PORT_CLOSED;
    g_port_volume = step;
    return 0;
}

int sceCustomMusicCoreGetBgmAuthorityStatus(uint32_t* banned)
{
    if(!g_open)
        return CORE_PORT_CLOSED;
    *banned = g_banned;
    return 0;
}

int fake_core_port_open(void)
{
    return g_open;
}

int fake_core_started(void)
{
    return g_started;
}

uint32_t fake_core_port_volume(void)
{
    return g_port_volume;
}

const int16_t* fake_core_last_grain(const int16_t** buffer)
{
    if(buffer)
        *buffer = g_last;
    return g_copy;
}

void fake_core_set_banned(uint32_t banned)
{
    g_banned = banned;
}
