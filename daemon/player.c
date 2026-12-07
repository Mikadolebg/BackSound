#include "player.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "library.h"
#include "mic.h"
#include "output.h"
#include "source.h"
#include "trace.h"

#define QUEUE_LEN 16
/* "Previous" restarts the current file once it has played this long. */
#define RESTART_ON_PREVIOUS_MS 3000
/* Files in a row that cannot be played (unreadable, or without audio)
   before the player stops: a folder of such files is not looped over. */
#define MAX_UNPLAYABLE 32
/* Stack of the audio thread: its deepest path holds a few path buffers. */
#define AUDIO_STACK (256 * 1024)

struct request
{
    uint32_t command;
    int32_t arg;
    char path[BS_PATH_MAX];
};

struct player
{
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    player_notify_fn notify;
    void* ctx;

    /* Written under lock. The audio thread writes st and set, except volume
       and repeat, which player_request() sets directly; the audio thread
       may read its own fields without the lock. */
    struct request queue[QUEUE_LEN];
    unsigned q_head;
    unsigned q_count;
    int quit;
    struct player_settings set;
    struct bs_status st;
    struct mic* mic; /* NULL without a microphone */

    /* Audio thread only. */
    struct source src;
    struct output* out;
    float* grains; /* two grains used in turn (see output_write) */
    int grain_idx;
    int64_t base_ms;         /* position of the first frame queued */
    uint64_t frames_played;  /* output frames queued since base_ms */
    int64_t notified_second; /* last whole second announced */
    int unplayable;          /* files in a row that gave none */
    int bus_playing;         /* the media bus was told the service plays */
};

static void lock(struct player* p)
{
    pthread_mutex_lock(&p->lock);
}

static void unlock(struct player* p)
{
    pthread_mutex_unlock(&p->lock);
}

static void notify(struct player* p)
{
    if(p->notify)
        p->notify(p->ctx);
}

static struct mic* player_mic(struct player* p)
{
    lock(p);
    struct mic* m = p->mic;
    unlock(p);
    return m;
}

static void set_error(struct player* p, uint32_t site, int32_t code)
{
    lock(p);
    p->st.error_site = site;
    p->st.error = code;
    unlock(p);
    trace("player: error site=%u code=0x%x", site, (unsigned)code);
}

static void set_state(struct player* p, uint32_t state)
{
    lock(p);
    p->st.state = state;
    unlock(p);
}

static void output_drop(struct player* p)
{
    if(!p->out)
        return;
    output_close(p->out);
    p->out = NULL;
}

static int ensure_output(struct player* p)
{
    if(p->out)
        return 0;
    int rc = output_open(&p->out);
    if(rc < 0)
    {
        set_error(p, BS_ERR_AUDIO_OUT, rc);
        return rc;
    }
    trace("player: port open");
    output_trace_state(p->out);
    return 0;
}

static void set_position(struct player* p, int64_t ms)
{
    p->base_ms = ms;
    p->frames_played = 0;
    p->notified_second = ms / 1000;
    lock(p);
    p->st.position_ms = ms;
    unlock(p);
}

/* Closes everything and reports the stop. */
static void stop(struct player* p)
{
    source_close(&p->src);
    output_drop(p);
    lock(p);
    p->st.state = BS_STATE_STOPPED;
    p->st.position_ms = 0;
    unlock(p);
}

/* Lets the grains already queued play out before the port closes, at the
   natural end of the playback (a stop asked for cuts at once). */
static void drain(struct player* p)
{
    if(!p->out)
        return;
    for(int i = 0; i < 2; i++)
    {
        float* grain = p->grains + (size_t)2 * OUTPUT_GRAIN * p->grain_idx;
        memset(grain, 0, sizeof(float) * 2 * OUTPUT_GRAIN);
        p->grain_idx ^= 1;
        if(output_write(p->out, grain) != 0)
            return;
    }
}

/* Opens path and starts playing it from start_ms. The port, if open,
   stays open: one file follows the other without a gap. 0, or -1 with the
   player stopped and the error in its status. */
static int start_track(struct player* p, const char* path, int64_t start_ms)
{
    char name[BS_PATH_MAX];
    snprintf(name, sizeof(name), "%s", path);
    lock(p);
    snprintf(p->st.path, sizeof(p->st.path), "%s", name);
    p->st.duration_ms = 0;
    p->st.sample_rate = p->st.bitrate_kbps = p->st.channels = 0;
    p->st.error = 0;
    p->st.error_site = BS_ERR_NONE;
    unlock(p);
    struct source* s = &p->src;
    if(source_open(s, name, start_ms) != 0)
    {
        set_error(p, s->error_site, s->error);
        stop(p);
        return -1;
    }
    /* Where the reader is, not where it was asked to be. */
    start_ms = (int64_t)s->reader->start_ms;
    int64_t dur = (int64_t)s->info.duration_ms;
    lock(p);
    p->st.duration_ms = dur;
    p->st.sample_rate = s->info.sample_rate;
    p->st.bitrate_kbps = s->info.bitrate_kbps;
    p->st.channels = s->info.channels;
    unlock(p);
    set_position(p, start_ms);
    if(ensure_output(p) != 0)
    {
        stop(p);
        return -1;
    }
    set_state(p, BS_STATE_PLAYING);
    trace("player: playing %s from %lld ms (%u Hz, %u kbit/s, %lld ms)", name, (long long)start_ms,
          s->info.sample_rate, s->info.bitrate_kbps, (long long)dur);
    return 0;
}

static void seek_track(struct player* p, int64_t ms)
{
    source_seek(&p->src, ms);
    set_position(p, (int64_t)p->src.reader->start_ms);
}

/* Starts the file after (dir > 0) or before `from` in its folder, passing
   over the files that cannot be opened (at most MAX_UNPLAYABLE). wrap goes
   around the ends. 0 when a file plays; -1 at the end of the folder, back
   at `from`, or when every candidate failed (the last error stays in the
   status). */
static int advance(struct player* p, const char* from, int dir, int wrap)
{
    char cur[BS_PATH_MAX], next[BS_PATH_MAX];
    snprintf(cur, sizeof(cur), "%s", from);
    for(int i = 0; i < MAX_UNPLAYABLE; i++)
    {
        if(library_neighbour(cur, dir, wrap, next, sizeof(next)) != 0 || !strcmp(next, from))
            return -1;
        if(start_track(p, next, 0) == 0)
            return 0;
        snprintf(cur, sizeof(cur), "%s", next);
    }
    return -1;
}

/* What follows the end of a file, after the repeat setting. A file that
   gave no audio is not repeated, and after MAX_UNPLAYABLE such files in a
   row the player stops: a folder of them is not looped over. */
static void end_of_track(struct player* p)
{
    char path[BS_PATH_MAX];
    lock(p);
    snprintf(path, sizeof(path), "%s", p->st.path);
    uint32_t repeat = p->set.repeat;
    unlock(p);
    int played = p->src.played;
    p->unplayable = played ? 0 : p->unplayable + 1;
    if(p->unplayable >= MAX_UNPLAYABLE)
    {
        trace("player: %d files in a row without audio, stopping", p->unplayable);
        set_error(p, BS_ERR_FORMAT, 0);
        p->unplayable = 0;
        stop(p);
        return;
    }
    if(repeat == BS_REPEAT_TRACK && played)
    {
        if(start_track(p, path, 0) != 0)
            stop(p);
        return;
    }
    if(advance(p, path, 1, repeat == BS_REPEAT_FOLDER) == 0)
        return;
    /* A folder with no other playable file, on repeat: this one again. */
    if(repeat == BS_REPEAT_FOLDER && played && start_track(p, path, 0) == 0)
        return;
    trace("player: end of the folder");
    drain(p);
    stop(p);
}

/* One request; returns 1 when the status changed. */
static int apply(struct player* p, const struct request* rq)
{
    uint32_t state = p->st.state;
    switch(rq->command)
    {
    case BS_CMD_PLAY:
        start_track(p, rq->path, rq->arg);
        return 1;
    case BS_CMD_TOGGLE_PAUSE:
        if(state == BS_STATE_PLAYING)
            set_state(p, BS_STATE_PAUSED);
        else if(state == BS_STATE_PAUSED)
            set_state(p, BS_STATE_PLAYING);
        else if(p->st.path[0])
        {
            char path[BS_PATH_MAX];
            snprintf(path, sizeof(path), "%s", p->st.path);
            start_track(p, path, 0);
        }
        return 1;
    case BS_CMD_STOP:
        stop(p);
        return 1;
    case BS_CMD_SEEK:
        if(p->src.fd < 0)
            return 0;
        seek_track(p, p->st.position_ms + rq->arg);
        return 1;
    case BS_CMD_SKIP:
    {
        if(!p->st.path[0])
            return 0;
        if(rq->arg < 0 && p->src.fd >= 0 && p->st.position_ms > RESTART_ON_PREVIOUS_MS)
        {
            seek_track(p, 0);
            return 1;
        }
        char from[BS_PATH_MAX];
        snprintf(from, sizeof(from), "%s", p->st.path);
        int was_paused = state == BS_STATE_PAUSED;
        if(advance(p, from, rq->arg < 0 ? -1 : 1, 1) != 0)
            return 1; /* nothing else to play: the state, maybe an error, is reported */
        if(was_paused)
            set_state(p, BS_STATE_PAUSED);
        return 1;
    }
    }
    return 0;
}

/* Decodes until a grain is ready and queues it on the port. Returns 1, 0
   at the end of the file, or -1 with the error recorded. */
static int produce_grain(struct player* p)
{
    struct source* s = &p->src;
    int r = source_fill(s);
    if(r < 0)
        set_error(p, s->error_site, s->error);
    if(r <= 0)
        return r;
    lock(p);
    float g = output_gain(p->set.volume);
    unlock(p);
    float* grain = p->grains + (size_t)2 * OUTPUT_GRAIN * p->grain_idx;
    for(size_t i = 0; i < 2 * OUTPUT_GRAIN; i++)
        grain[i] = s->buf.fifo[i] * g;
    struct mic* m = player_mic(p);
    if(m)
        mic_mix(m, grain, OUTPUT_GRAIN);
    source_take_grain(s);
    p->grain_idx ^= 1;
    int rc = output_write(p->out, grain);
    if(rc < 0)
    {
        set_error(p, BS_ERR_AUDIO_OUT, rc);
        return -1;
    }
    p->frames_played += OUTPUT_GRAIN;
    return 1;
}

/* A grain of the microphone alone, while no file plays. 0, or -1 with the
   port's error recorded and the microphone's stream ended: the page or the
   client sees it end instead of the port being tried again at once. */
static int produce_mic_grain(struct player* p, struct mic* m)
{
    if(ensure_output(p) != 0)
    {
        mic_stop(m);
        return -1;
    }
    float* grain = p->grains + (size_t)2 * OUTPUT_GRAIN * p->grain_idx;
    memset(grain, 0, sizeof(float) * 2 * OUTPUT_GRAIN);
    mic_mix(m, grain, OUTPUT_GRAIN);
    p->grain_idx ^= 1;
    int rc = output_write(p->out, grain);
    if(rc < 0)
    {
        set_error(p, BS_ERR_AUDIO_OUT, rc);
        output_drop(p);
        mic_stop(m);
        return -1;
    }
    return 0;
}

/* The port opened for the microphone closes once its stream ends, while no
   file is loaded (a paused file keeps its port). */
static void release_mic_output(struct player* p, struct mic* m)
{
    if(!p->out || p->st.state != BS_STATE_STOPPED || (m && mic_streaming(m)))
        return;
    drain(p);
    output_drop(p);
    trace("player: port closed, the microphone ended");
}

/* After a grain: the position, announced once per whole second. */
static int advance_position(struct player* p)
{
    int64_t ms = p->base_ms + (int64_t)(p->frames_played * 1000 / OUTPUT_RATE);
    int64_t dur = (int64_t)p->src.info.duration_ms;
    if(dur && ms > dur)
        ms = dur;
    lock(p);
    p->st.position_ms = ms;
    unlock(p);
    if(ms / 1000 == p->notified_second)
        return 0;
    p->notified_second = ms / 1000;
    return 1;
}

/* The media bus is told when the port starts or stops sounding, after it
   is open: a file playing (a pause counts as stopped), or the microphone. */
static void announce_playing(struct player* p, struct mic* m)
{
    int playing = p->out && (p->st.state == BS_STATE_PLAYING || (m && mic_streaming(m)));
    if(playing == p->bus_playing)
        return;
    output_set_playing(playing);
    p->bus_playing = playing;
}

static void* audio_main(void* arg)
{
    struct player* p = arg;
    for(;;)
    {
        struct mic* m = player_mic(p);
        release_mic_output(p, m);
        announce_playing(p, m);
        /* Requests one at a time, all of them before the next grain. */
        struct request rq;
        int have = 0;
        lock(p);
        while(!p->quit && p->q_count == 0 && p->st.state != BS_STATE_PLAYING && !(p->mic && mic_streaming(p->mic)))
            pthread_cond_wait(&p->cond, &p->lock);
        int quit = p->quit;
        if(p->q_count)
        {
            rq = p->queue[p->q_head];
            p->q_head = (p->q_head + 1) % QUEUE_LEN;
            p->q_count--;
            have = 1;
        }
        unlock(p);
        if(quit)
            break;
        if(have)
        {
            if(apply(p, &rq))
                notify(p);
            continue;
        }
        int changed = 0;
        if(p->st.state == BS_STATE_PLAYING)
        {
            int r = produce_grain(p);
            if(r > 0)
            {
                if(advance_position(p))
                {
                    /* Once a second: a change in the port's status, as
                       when a game starts, shows in the log. */
                    changed = 1;
                    output_trace_state(p->out);
                }
            }
            else
            {
                if(r == 0)
                    end_of_track(p);
                else
                    stop(p);
                changed = 1;
            }
        }
        else if(m && mic_streaming(m) && produce_mic_grain(p, m) != 0)
            changed = 1;
        if(changed)
            notify(p);
    }
    if(p->bus_playing)
        output_set_playing(0);
    source_close(&p->src);
    output_drop(p);
    return NULL;
}

int player_create(struct player** out, const struct player_settings* s, player_notify_fn notify_fn, void* ctx)
{
    struct player* p = calloc(1, sizeof(*p));
    if(!p)
        return -1;
    p->notify = notify_fn;
    p->ctx = ctx;
    p->set = *s;
    p->st.state = BS_STATE_STOPPED;
    p->st.volume = s->volume;
    p->st.repeat = s->repeat;
    p->st.seek_back_s = s->seek_back_s;
    p->st.seek_forward_s = s->seek_forward_s;
    p->grains = malloc(sizeof(float) * 2 * 2 * OUTPUT_GRAIN);
    if(source_init(&p->src) != 0 || !p->grains)
        goto fail;
    if(pthread_mutex_init(&p->lock, NULL) != 0)
        goto fail;
    if(pthread_cond_init(&p->cond, NULL) != 0)
    {
        pthread_mutex_destroy(&p->lock);
        goto fail;
    }
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, AUDIO_STACK);
    int rc = pthread_create(&p->thread, &attr, audio_main, p);
    pthread_attr_destroy(&attr);
    if(rc != 0)
    {
        pthread_cond_destroy(&p->cond);
        pthread_mutex_destroy(&p->lock);
        goto fail;
    }
    *out = p;
    return 0;
fail:
    source_free(&p->src);
    free(p->grains);
    free(p);
    return -1;
}

void player_destroy(struct player* p)
{
    lock(p);
    p->quit = 1;
    pthread_cond_signal(&p->cond);
    unlock(p);
    pthread_join(p->thread, NULL);
    pthread_cond_destroy(&p->cond);
    pthread_mutex_destroy(&p->lock);
    source_free(&p->src);
    free(p->grains);
    free(p);
}

void player_request(struct player* p, uint32_t command, int32_t arg, const char* path)
{
    lock(p);
    /* Settings that need no audio work take effect at once. */
    if(command == BS_CMD_VOLUME)
    {
        p->set.volume = p->st.volume = (uint32_t)(arg < 0 ? 0 : arg > 100 ? 100 : arg);
        unlock(p);
        notify(p);
        return;
    }
    if(command == BS_CMD_SEEK_STEPS)
    {
        uint32_t back = (uint32_t)arg & 0xffff, forward = (uint32_t)arg >> 16;
        if(back >= BS_SEEK_STEP_MIN && back <= BS_SEEK_STEP_MAX && forward >= BS_SEEK_STEP_MIN &&
           forward <= BS_SEEK_STEP_MAX)
        {
            p->set.seek_back_s = p->st.seek_back_s = back;
            p->set.seek_forward_s = p->st.seek_forward_s = forward;
        }
        unlock(p);
        notify(p);
        return;
    }
    if(command == BS_CMD_REPEAT)
    {
        if(arg >= BS_REPEAT_OFF && arg <= BS_REPEAT_FOLDER)
            p->set.repeat = p->st.repeat = (uint32_t)arg;
        unlock(p);
        notify(p);
        return;
    }
    if(p->q_count == QUEUE_LEN)
    {
        /* Commands come from button presses: this only happens if the
           audio thread is stuck, and the oldest command matters least. */
        p->q_head = (p->q_head + 1) % QUEUE_LEN;
        p->q_count--;
    }
    struct request* rq = &p->queue[(p->q_head + p->q_count) % QUEUE_LEN];
    rq->command = command;
    rq->arg = arg;
    snprintf(rq->path, sizeof(rq->path), "%s", path ? path : "");
    p->q_count++;
    pthread_cond_signal(&p->cond);
    unlock(p);
}

void player_status(struct player* p, struct bs_status* st)
{
    lock(p);
    *st = p->st;
    struct mic* m = p->mic;
    unlock(p);
    if(m)
    {
        struct mic_state ms;
        mic_get(m, &ms);
        st->mic_enabled = (uint32_t)ms.enabled;
        st->mic_live = (uint32_t)ms.live;
        st->mic_muted = (uint32_t)ms.muted;
        st->mic_volume = ms.volume;
    }
}

/* mic_push() wakes the audio thread asleep with nothing playing. */
static void wake(void* ctx)
{
    struct player* p = ctx;
    lock(p);
    pthread_cond_signal(&p->cond);
    unlock(p);
}

void player_set_mic(struct player* p, struct mic* m)
{
    if(m)
        mic_set_wake(m, wake, p);
    lock(p);
    p->mic = m;
    pthread_cond_signal(&p->cond);
    unlock(p);
}

void player_get_settings(struct player* p, struct player_settings* s)
{
    lock(p);
    *s = p->set;
    unlock(p);
}
