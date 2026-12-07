#include "output.h"

#include <math.h>
#include <stdlib.h>

#include "core.h"
#include "trace.h"

/* The background (BGM) port of the system's audio server, through
   libSceCustomMusicCore (daemon/core.h): the library opens it for the
   companion and gives it the server's rights on the media bus, as for
   Spotify's. It takes 16-bit stereo at 48 kHz; restricted, it stays out of
   captures and broadcasts, as the system's BGM player's port. */

#define PORT_RESTRICTED 1

int sceCustomMusicCoreBgmOpen(uint32_t grain, uint32_t restricted);
int sceCustomMusicCoreBgmOutput(const void* frames);
int sceCustomMusicCoreBgmStart(void);
int sceCustomMusicCoreBgmStop(void);
int sceCustomMusicCoreBgmClose(void);

/* The library has one port for the process: whether it is open, and
   started. */
static int g_open, g_started;

struct output
{
    /* Two grains used in turn: the port reads one while the next is made. */
    int16_t pcm[2][2 * OUTPUT_GRAIN];
    int index;
    int traced;
    uint32_t banned;
};

/* The library tells the media bus (module 0x400 of the audio server) at
   start and at stop. At start it sets the port to the background volume:
   the port is put back to full scale, BackSound applying its own volume
   (daemon/core.c). A port closed is stopped already. */
int output_set_playing(int playing)
{
    if(!playing && !g_open)
        return 0;
    int rc = playing ? sceCustomMusicCoreBgmStart() : sceCustomMusicCoreBgmStop();
    if(playing && rc == 0)
        rc = sceCustomMusicCoreBgmSetAudioVolume(CORE_VOLUME_STEPS);
    if(rc == 0)
        g_started = playing;
    trace("output: %s: 0x%x", playing ? "start" : "stop", (unsigned)rc);
    return rc < 0 ? rc : 0;
}

int output_open(struct output** out)
{
    struct output* o = calloc(1, sizeof(*o));
    if(!o)
        return -1;
    int rc = sceCustomMusicCoreBgmOpen(OUTPUT_GRAIN, PORT_RESTRICTED);
    if(rc < 0)
    {
        free(o);
        return rc;
    }
    g_open = 1;
    *out = o;
    return 0;
}

/* Traces who holds the background bus, when it changed since the last
   call. */
void output_trace_state(struct output* o)
{
    uint32_t banned = 0;
    int rc = sceCustomMusicCoreGetBgmAuthorityStatus(&banned);
    if(o->traced && banned == o->banned)
        return;
    o->traced = 1;
    o->banned = banned;
    trace("output: background bus %s: 0x%x", banned == 1 ? "taken by another" : "ours", (unsigned)rc);
}

/* Stopped first, as Spotify's companion does. BgmOutput(NULL) waits for
   the last grain queued: the port closes only once it has played. */
void output_close(struct output* o)
{
    if(!o)
        return;
    if(g_started && sceCustomMusicCoreBgmStop() == 0)
        g_started = 0;
    int waited = sceCustomMusicCoreBgmOutput(NULL);
    int rc = sceCustomMusicCoreBgmClose();
    if(rc < 0)
        trace("output: close: 0x%x (wait 0x%x)", (unsigned)rc, (unsigned)waited);
    g_open = g_started = 0;
    free(o);
}

int output_write(struct output* o, const float* frames)
{
    int16_t* pcm = o->pcm[o->index];
    o->index ^= 1;
    for(size_t i = 0; i < 2 * OUTPUT_GRAIN; i++)
    {
        float v = frames[i] > 1.0f ? 1.0f : frames[i] < -1.0f ? -1.0f : frames[i];
        pcm[i] = (int16_t)lrintf(v * 32767.0f);
    }
    int rc = sceCustomMusicCoreBgmOutput(pcm);
    return rc < 0 ? rc : 0;
}
