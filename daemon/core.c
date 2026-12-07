#include "core.h"

#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <orbis/Sysmodule.h>

#include "audio.h"
#include "paths.h"
#include "player.h"
#include "protocol.h"
#include "trace.h"

/* The layouts and values below were read in libSceCustomMusicCore and in
   Spotify's companion on firmware 10.50. */

#define SYSMODULE_CUSTOM_MUSIC_CORE 0xe6
/* The library's worker thread runs the buttons: the priority and stack
   it checks for. */
#define CORE_PRIORITY 0x2c7
#define CORE_STACK    0x10000
#define CORE_TEXT_MAX 0x155
#define CORE_URI_MAX  0x418

enum
{
    CORE_EVENT_TERMINATE,        /* the process ends 3 s after the callback at most */
    CORE_EVENT_CLIENT_SUSPENDED, /* the app went to the background */
    CORE_EVENT_CLIENT_RESUMED
};

enum
{
    CORE_STATE_STOPPED,
    CORE_STATE_PLAYING,
    CORE_STATE_PAUSED
};

struct core_event
{
    uint32_t type;
    uint32_t pad;
    const uint32_t* client; /* the app's, for a suspension or a resumption */
};

struct core_start_param
{
    uint64_t size;
    uint32_t priority;
    uint32_t reserved;
    uint64_t stack_size;
    void (*event)(const struct core_event* ev, void* arg);
    void* arg;
};

/* The quick menu's buttons, every one given (mode 0), as Spotify's. */
struct core_buttons
{
    uint64_t size;
    uint32_t mode;
    uint32_t reserved;
    void (*play)(void);
    void (*pause)(void);
    void (*previous)(void);
    void (*next)(void);
    void (*set_volume)(int32_t step);
    void (*set_repeat)(uint32_t mode);
    void (*set_shuffle)(uint32_t on);
    void (*seek)(uint64_t position);
};

/* The apps signed up with the companion, and their requests. */
struct core_clients
{
    void (*registered)(uint32_t client);
    void (*unregistered)(uint32_t client);
    void (*request)(uint32_t client, const char* name, const char* payload);
};

struct core_track
{
    char title[CORE_TEXT_MAX];
    char album[CORE_TEXT_MAX];
    char artist[CORE_TEXT_MAX];
    uint8_t notify; /* the system shows a notification for a new title */
    char cover_uri[CORE_URI_MAX];
};

struct core_status
{
    uint64_t size;
    uint32_t state;
    uint32_t bgm_banned; /* the background bus is not ours now */
    uint32_t previous_disabled;
    uint32_t next_disabled;
    uint32_t repeat;
    uint32_t shuffle;
    uint64_t duration_s;
    uint64_t position_s;
};

_Static_assert(sizeof(struct core_event) == 0x10, "core_event");
_Static_assert(sizeof(struct core_start_param) == 0x28, "core_start_param");
_Static_assert(sizeof(struct core_buttons) == 0x50 && offsetof(struct core_buttons, seek) == 0x48, "core_buttons");
_Static_assert(sizeof(struct core_clients) == 0x18, "core_clients");
_Static_assert(sizeof(struct core_track) == 0x818 && offsetof(struct core_track, notify) == 0x3ff &&
                   offsetof(struct core_track, cover_uri) == 0x400,
               "core_track");
_Static_assert(sizeof(struct core_status) == 0x30 && offsetof(struct core_status, duration_s) == 0x20,
               "core_status");
/* Titles, artists and albums always fit. */
_Static_assert(AUDIO_TEXT_MAX <= CORE_TEXT_MAX, "text sizes");

/* libSceCustomMusicCore. The buttons' table has no known name: it is
   imported by its NID, as Spotify's companion imports it. */
int core_register_buttons(const struct core_buttons* t) __asm__("__PS4_NID_4VoG2aG23vk");
int sceCustomMusicCoreRegisterAppExFunctionTable(const struct core_clients* t);
int sceCustomMusicCoreStartOperation2(const struct core_start_param* p);
int sceCustomMusicCoreStopOperation(void);
int sceCustomMusicCoreImposeSetTrackInfo(const struct core_track* t);
int sceCustomMusicCoreImposeSetPlayStatusInfo2(const struct core_status* s);
int sceCustomMusicCoreSetSystemAudioVolume(uint32_t step);
int sceCustomMusicCoreGetSystemAudioVolume(uint32_t* step);

/* What the library's callbacks ask for. They run in its worker thread,
   which must not wait: each only queues its request, which the
   companion's thread carries out in order. */
enum
{
    ACT_PLAY,
    ACT_PAUSE,
    ACT_PREVIOUS,
    ACT_NEXT,
    ACT_VOLUME,
    ACT_REPEAT,
    ACT_SHUFFLE,
    ACT_SEEK,
    ACT_APP_SUSPENDED,
    ACT_APP_RESUMED,
    ACT_APP_SIGNED_UP,
    ACT_APP_LEFT,
    ACT_APP_REQUEST
};

#define ACTION_QUEUE 16
/* How long a toggle of the player may take to show, and how long the
   companion waits for the sound to stop when the audio server ends it
   (which allows 3 s). */
#define TOGGLE_WAIT_MS    1000
#define TERMINATE_WAIT_MS 2000

struct action
{
    int kind;
    int64_t arg;
    char name[32]; /* an app's request */
};

static struct player* g_player;
static player_settings_fn g_save;
static pthread_t g_thread;
/* g_lock: the queue, the flags, and the waits on g_cond, which every
   change of the player's status wakes (core_update). Taken before the
   player's lock, never under it: the player notifies without its lock. */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static struct action g_actions[ACTION_QUEUE];
static unsigned g_head, g_count;
static int g_changed, g_quit, g_started;
/* Callbacks of the end under way: core_stop waits for them. */
static int g_ending;
/* The companion's thread only. */
static char g_path[BS_PATH_MAX];
static struct core_status g_sent;
static uint32_t g_stored_step = UINT32_MAX; /* none yet */
static int g_store_traced;

static void queue_action(int kind, int64_t arg, const char* name)
{
    pthread_mutex_lock(&g_lock);
    if(g_count == ACTION_QUEUE)
    {
        /* Button presses: this only happens if the thread is stuck, and
           the oldest matters least. */
        g_head = (g_head + 1) % ACTION_QUEUE;
        g_count--;
    }
    struct action* a = &g_actions[(g_head + g_count) % ACTION_QUEUE];
    a->kind = kind;
    a->arg = arg;
    snprintf(a->name, sizeof(a->name), "%s", name ? name : "");
    g_count++;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
}

static void on_play(void)
{
    queue_action(ACT_PLAY, 0, NULL);
}

static void on_pause(void)
{
    queue_action(ACT_PAUSE, 0, NULL);
}

static void on_previous(void)
{
    queue_action(ACT_PREVIOUS, 0, NULL);
}

static void on_next(void)
{
    queue_action(ACT_NEXT, 0, NULL);
}

static void on_volume(int32_t step)
{
    queue_action(ACT_VOLUME, step, NULL);
}

static void on_repeat(uint32_t mode)
{
    queue_action(ACT_REPEAT, mode, NULL);
}

static void on_shuffle(uint32_t on)
{
    queue_action(ACT_SHUFFLE, on, NULL);
}

static void on_seek(uint64_t position)
{
    queue_action(ACT_SEEK, position > INT64_MAX ? INT64_MAX : (int64_t)position, NULL);
}

static void on_registered(uint32_t client)
{
    queue_action(ACT_APP_SIGNED_UP, client, NULL);
}

static void on_unregistered(uint32_t client)
{
    queue_action(ACT_APP_LEFT, client, NULL);
}

static void on_request(uint32_t client, const char* name, const char* payload)
{
    (void)payload;
    queue_action(ACT_APP_REQUEST, client, name);
}

static uint32_t player_state(void)
{
    struct bs_status st;
    player_status(g_player, &st);
    return st.state;
}

static void deadline_in(struct timespec* t, long ms)
{
    clock_gettime(CLOCK_REALTIME, t);
    t->tv_sec += ms / 1000;
    t->tv_nsec += (ms % 1000) * 1000000L;
    if(t->tv_nsec >= 1000000000L)
    {
        t->tv_sec++;
        t->tv_nsec -= 1000000000L;
    }
}

/* Under g_lock: waits, ms at most, until the player's state is (is_state)
   or is no longer (!is_state) state; woken by each change of its status. */
static void wait_state(uint32_t state, int is_state, long ms)
{
    struct timespec until;
    deadline_in(&until, ms);
    while((player_state() == state) != is_state)
        if(pthread_cond_timedwait(&g_cond, &g_lock, &until) != 0)
            break;
}

/* The audio server ends the companion: the sound stops before the library
   ends the process, which it does 3 s after this returns at most, without
   the signal handlers. */
static void on_event(const struct core_event* ev, void* arg)
{
    (void)arg;
    if(ev->type == CORE_EVENT_CLIENT_SUSPENDED || ev->type == CORE_EVENT_CLIENT_RESUMED)
    {
        queue_action(ev->type == CORE_EVENT_CLIENT_SUSPENDED ? ACT_APP_SUSPENDED : ACT_APP_RESUMED,
                     ev->client ? *ev->client : 0, NULL);
        return;
    }
    pthread_mutex_lock(&g_lock);
    if(!g_started)
    {
        pthread_mutex_unlock(&g_lock);
        return;
    }
    g_ending++;
    pthread_mutex_unlock(&g_lock);
    trace("core: the audio server ends the companion");
    player_request(g_player, BS_CMD_STOP, 0, NULL);
    pthread_mutex_lock(&g_lock);
    wait_state(BS_STATE_STOPPED, 1, TERMINATE_WAIT_MS);
    g_ending--;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    unlink(BS_SERVICE_PID);
    trace("core: sound stopped, the process ends");
}

/* A toggle when the player is not in the state asked for, then a wait
   until it shows, so that a second press reads the new state. */
static void toggle_to(int playing)
{
    uint32_t state = player_state();
    if((state == BS_STATE_PLAYING) == playing)
        return;
    player_request(g_player, BS_CMD_TOGGLE_PAUSE, 0, NULL);
    pthread_mutex_lock(&g_lock);
    wait_state(state, 0, TOGGLE_WAIT_MS);
    pthread_mutex_unlock(&g_lock);
}

/* The position is taken in seconds, the unit of the one the server is
   given (send_status). */
static void seek_to(int64_t position)
{
    struct bs_status st;
    player_status(g_player, &st);
    int64_t s = position > INT32_MAX / 1000 ? INT32_MAX / 1000 : position;
    int64_t delta = s * 1000 - st.position_ms;
    trace("core: seek to %lld (position %lld ms)", (long long)position, (long long)st.position_ms);
    player_request(g_player, BS_CMD_SEEK, (int32_t)(delta < INT32_MIN ? INT32_MIN : delta > INT32_MAX ? INT32_MAX : delta),
                   NULL);
}

/* BackSound's volume, 0 to 100 (its gain the square, daemon/output.h), and
   the background volume's step, matched by their gain:
   volume = 100 * 10^((step - 25) / 40). */
static uint32_t volume_of_step(uint32_t step)
{
    return step ? (uint32_t)lround(100.0 * pow(10.0, ((double)step - CORE_VOLUME_STEPS) / 40.0)) : 0;
}

static uint32_t step_of_volume(uint32_t volume)
{
    if(!volume)
        return 0;
    long s = lround(CORE_VOLUME_STEPS + 40.0 * log10(volume / 100.0));
    return s < 1 ? 1 : s > CORE_VOLUME_STEPS ? CORE_VOLUME_STEPS : (uint32_t)s;
}

/* The quick menu's volume becomes BackSound's, saved as the app's is. The
   menu sends its value again and again while it is held: a value the
   player has already is let be. */
static void set_volume(int64_t step)
{
    uint32_t s = step < 0 ? 0 : step > CORE_VOLUME_STEPS ? CORE_VOLUME_STEPS : (uint32_t)step;
    uint32_t volume = volume_of_step(s);
    struct player_settings set;
    player_get_settings(g_player, &set);
    if(set.volume == volume)
        return;
    player_request(g_player, BS_CMD_VOLUME, (int32_t)volume, NULL);
    player_get_settings(g_player, &set);
    if(g_save)
        g_save(&set);
}

/* Stores BackSound's volume as the system's background volume, which the
   quick menu shows; the library writes it only while the port is open.
   The port stays at full scale: BackSound applies its volume itself
   (finer, and the microphone's apart). */
static void store_volume(uint32_t volume)
{
    uint32_t step = step_of_volume(volume);
    if(step == g_stored_step || sceCustomMusicCoreSetSystemAudioVolume(step) < 0)
        return;
    sceCustomMusicCoreBgmSetAudioVolume(CORE_VOLUME_STEPS);
    g_stored_step = step;
    uint32_t kept = UINT32_MAX;
    sceCustomMusicCoreGetSystemAudioVolume(&kept);
    if(kept == step)
        trace("core: background volume %u (volume %u)", step, volume);
    else if(!g_store_traced)
        trace("core: background volume %u not kept by the system (it reads %u)", step, kept);
    g_store_traced = kept != step;
}

static void run_action(const struct action* a)
{
    switch(a->kind)
    {
    case ACT_PLAY:
    case ACT_PAUSE:
        trace("core: %s", a->kind == ACT_PLAY ? "play" : "pause");
        toggle_to(a->kind == ACT_PLAY);
        break;
    case ACT_PREVIOUS:
    case ACT_NEXT:
        trace("core: %s", a->kind == ACT_NEXT ? "next" : "previous");
        player_request(g_player, BS_CMD_SKIP, a->kind == ACT_NEXT ? 1 : -1, NULL);
        break;
    case ACT_VOLUME:
        set_volume(a->arg);
        break;
    case ACT_REPEAT:
        /* The modes are taken in the player's order: off, file, folder. */
        trace("core: repeat %lld", (long long)a->arg);
        if(a->arg >= BS_REPEAT_OFF && a->arg <= BS_REPEAT_FOLDER)
            player_request(g_player, BS_CMD_REPEAT, (int32_t)a->arg, NULL);
        break;
    case ACT_SHUFFLE:
        trace("core: shuffle %lld, not offered", (long long)a->arg);
        break;
    case ACT_SEEK:
        seek_to(a->arg);
        break;
    case ACT_APP_SUSPENDED:
    case ACT_APP_RESUMED:
        trace("core: app %lld %s", (long long)a->arg, a->kind == ACT_APP_SUSPENDED ? "suspended" : "resumed");
        break;
    case ACT_APP_SIGNED_UP:
    case ACT_APP_LEFT:
        trace("core: app %lld %s", (long long)a->arg, a->kind == ACT_APP_SIGNED_UP ? "signed up" : "left");
        break;
    case ACT_APP_REQUEST:
        trace("core: request \"%s\" from app %lld, none expected", a->name, (long long)a->arg);
        break;
    }
}

/* The title, artist and album of path: its tags, else its file name. */
static void track_of(const char* path, struct core_track* t)
{
    memset(t, 0, sizeof(*t));
    t->notify = 1;
    struct audio_info info;
    struct audio_tags tags;
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    int ok = fd >= 0 && audio_probe_fd(fd, &info, &tags) == 0;
    if(fd >= 0)
        close(fd);
    const char* slash = strrchr(path, '/');
    const char* file = slash ? slash + 1 : path;
    if(ok && tags.title[0])
        snprintf(t->title, sizeof(t->title), "%s", tags.title);
    else
        snprintf(t->title, sizeof(t->title), "%.*s", (int)audio_name_base(file), file);
    if(ok)
    {
        snprintf(t->artist, sizeof(t->artist), "%s", tags.artist);
        snprintf(t->album, sizeof(t->album), "%s", tags.album);
    }
}

static uint32_t core_state(uint32_t state)
{
    return state == BS_STATE_PLAYING ? CORE_STATE_PLAYING
           : state == BS_STATE_PAUSED ? CORE_STATE_PAUSED
                                      : CORE_STATE_STOPPED;
}

/* A new title once per file, then the state when it changed (the
   position every second while playing). */
static void send_status(void)
{
    struct bs_status st;
    player_status(g_player, &st);
    if(st.path[0] && strcmp(st.path, g_path) != 0)
    {
        struct core_track t;
        track_of(st.path, &t);
        int rc = sceCustomMusicCoreImposeSetTrackInfo(&t);
        trace("core: title \"%s\": 0x%x", t.title, (unsigned)rc);
        snprintf(g_path, sizeof(g_path), "%s", st.path);
    }
    struct core_status cs;
    memset(&cs, 0, sizeof(cs));
    cs.size = sizeof(cs);
    cs.state = core_state(st.state);
    cs.repeat = st.repeat;
    cs.duration_s = (uint64_t)(st.duration_ms + 500) / 1000;
    cs.position_s = (uint64_t)(st.position_ms + 500) / 1000;
    uint32_t banned = 0;
    if(sceCustomMusicCoreGetBgmAuthorityStatus(&banned) == 0)
        cs.bgm_banned = banned == 1;
    store_volume(st.volume);
    if(!memcmp(&cs, &g_sent, sizeof(cs)))
        return;
    int rc = sceCustomMusicCoreImposeSetPlayStatusInfo2(&cs);
    if(rc != 0 || cs.state != g_sent.state || cs.bgm_banned != g_sent.bgm_banned)
        trace("core: state %u, %llu/%llu s, banned %u: 0x%x", cs.state, (unsigned long long)cs.position_s,
              (unsigned long long)cs.duration_s, cs.bgm_banned, (unsigned)rc);
    g_sent = cs;
}

static void* core_main(void* arg)
{
    (void)arg;
    pthread_mutex_lock(&g_lock);
    for(;;)
    {
        while(!g_count && !g_changed && !g_quit)
            pthread_cond_wait(&g_cond, &g_lock);
        if(g_quit)
            break;
        if(g_count)
        {
            struct action a = g_actions[g_head];
            g_head = (g_head + 1) % ACTION_QUEUE;
            g_count--;
            pthread_mutex_unlock(&g_lock);
            run_action(&a);
            pthread_mutex_lock(&g_lock);
            continue;
        }
        g_changed = 0;
        pthread_mutex_unlock(&g_lock);
        send_status();
        pthread_mutex_lock(&g_lock);
    }
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

int core_load(void)
{
    return sceSysmoduleLoadModule(SYSMODULE_CUSTOM_MUSIC_CORE);
}

int core_start(struct player* p, player_settings_fn save)
{
    static const struct core_buttons buttons = {
        .size = sizeof(buttons),
        .play = on_play,
        .pause = on_pause,
        .previous = on_previous,
        .next = on_next,
        .set_volume = on_volume,
        .set_repeat = on_repeat,
        .set_shuffle = on_shuffle,
        .seek = on_seek,
    };
    static const struct core_clients clients = {on_registered, on_unregistered, on_request};
    g_player = p;
    g_save = save;
    int rc = core_register_buttons(&buttons);
    trace("core: buttons 0x%x", (unsigned)rc);
    if(rc < 0)
        return rc;
    rc = sceCustomMusicCoreRegisterAppExFunctionTable(&clients);
    trace("core: clients 0x%x", (unsigned)rc);
    if(rc < 0)
        return rc;
    /* The thread first: StartOperation2 replays the apps already signed
       up, through the callbacks. */
    if(pthread_create(&g_thread, NULL, core_main, NULL) != 0)
    {
        trace("core: no thread");
        return -1;
    }
    pthread_mutex_lock(&g_lock);
    g_started = 1;
    pthread_mutex_unlock(&g_lock);
    struct core_start_param sp = {sizeof(sp), CORE_PRIORITY, 0, CORE_STACK, on_event, NULL};
    rc = sceCustomMusicCoreStartOperation2(&sp);
    trace("core: start 0x%x", (unsigned)rc);
    if(rc < 0)
    {
        core_stop();
        return rc;
    }
    core_update();
    return 0;
}

void core_update(void)
{
    pthread_mutex_lock(&g_lock);
    g_changed = 1;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
}

/* After it, no callback uses the player: the actions ran in the joined
   thread, and an end under way is waited for. */
void core_stop(void)
{
    pthread_mutex_lock(&g_lock);
    int started = g_started;
    g_started = 0;
    pthread_mutex_unlock(&g_lock);
    if(!started)
        return;
    trace("core: stop 0x%x", (unsigned)sceCustomMusicCoreStopOperation());
    pthread_mutex_lock(&g_lock);
    while(g_ending)
        pthread_cond_wait(&g_cond, &g_lock);
    g_quit = 1;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_lock);
    pthread_join(g_thread, NULL);
}
