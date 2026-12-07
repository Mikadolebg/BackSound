#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "conf.h"
#include "core.h"
#include "crash.h"
#include "decoder.h"
#include "file.h"
#include "i18n.h"
#include "jailbreak.h"
#include "mic.h"
#include "output.h"
#include "paths.h"
#include "player.h"
#include "server.h"
#include "trace.h"
#include "upload.h"
#include "web.h"

/* The background service: the app's companion, launched by the system's
   audio server when the app signs up (daemon/core.h, app/service.c). It
   lives on when the app closes or a game starts, and ends on BS_CMD_QUIT,
   when the audio server stops it, or at power-off. */

#define DEFAULT_VOLUME 70
#define DEFAULT_MIC_VOLUME 100
/* The remote control page listens on the first free port of these. */
#define WEB_FIRST_PORT 8080
#define WEB_LAST_PORT  8089

static const char* const kSettingKeys[] = {"volume", "repeat",    "web",       "mic",
                                           "mic_volume", "lang", "seek_back", "seek_forward"};
#define SETTING_COUNT (int)(sizeof(kSettingKeys) / sizeof(kSettingKeys[0]))

static struct server* g_server;
static struct player* g_player;
static struct mic* g_mic;
/* Commands from the app and from the page arrive on different threads.
   g_conf_lock: the settings file and the saved choice for the page.
   g_switch_lock: turning the page on or off, one at a time. Never held
   with g_conf_lock: a stop waits for the page's requests, which save
   settings.
   g_web_lock: around web_push(); a stop takes the page away under it
   before waiting for its requests, so no push reaches a freed page. */
static pthread_mutex_t g_conf_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_web_wanted;
static pthread_mutex_t g_switch_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_web_lock = PTHREAD_MUTEX_INITIALIZER;
static struct web* g_web;

/* The player's settings now, not s: when two commands cross, the last
   file written holds the latest values. */
static void save_settings(const struct player_settings* s)
{
    (void)s;
    pthread_mutex_lock(&g_conf_lock);
    struct player_settings now;
    player_get_settings(g_player, &now);
    struct mic_state mic;
    mic_get(g_mic, &mic);
    int values[SETTING_COUNT] = {(int)now.volume,      (int)now.repeat,       g_web_wanted,
                                 mic.enabled,          (int)mic.volume,       i18n_sony(i18n_in_use()),
                                 (int)now.seek_back_s, (int)now.seek_forward_s};
    if(conf_write_ints(BS_SERVICE_CONF, kSettingKeys, values, SETTING_COUNT) != 0)
        trace("settings not saved (errno %d)", errno);
    pthread_mutex_unlock(&g_conf_lock);
}

/* player_notify_fn: the status goes to the app, to the pages and to the
   system's audio server. */
static void notify(void* ctx)
{
    (void)ctx;
    core_update();
    server_push(g_server);
    pthread_mutex_lock(&g_web_lock);
    if(g_web)
        web_push(g_web);
    pthread_mutex_unlock(&g_web_lock);
}

static void web_roots(struct library_roots* r)
{
    library_find_roots(r, 0);
}

/* web_upload_dir_fn: the BackSound folder of /data, made when missing. */
static int upload_dir(char* out, size_t len)
{
    struct library_roots r;
    library_find_roots(&r, 1);
    if(r.usb_from == 0)
        return -1;
    int n = snprintf(out, len, "%s", r.list[0]);
    return n > 0 && (size_t)n < len ? 0 : -1;
}

/* Under g_switch_lock. */
static void web_turn_on(void)
{
    if(g_web)
        return;
    struct web* w;
    if(web_start(&w, g_player, WEB_FIRST_PORT, WEB_LAST_PORT, save_settings, web_roots) != 0)
        return;
    web_set_tls(w, BS_TLS_DIR);
    web_set_mic(w, g_mic);
    web_set_uploads(w, upload_dir, &upload_console_limits);
    pthread_mutex_lock(&g_web_lock);
    g_web = w;
    pthread_mutex_unlock(&g_web_lock);
    server_set_web_port(g_server, web_port(w));
}

/* Under g_switch_lock. */
static void web_turn_off(void)
{
    pthread_mutex_lock(&g_web_lock);
    struct web* w = g_web;
    g_web = NULL;
    pthread_mutex_unlock(&g_web_lock);
    if(!w)
        return;
    server_set_web_port(g_server, 0);
    web_stop(w);
}

/* server_web_fn: the choice is kept for the next launches. */
static void switch_web(int on)
{
    pthread_mutex_lock(&g_switch_lock);
    if(on)
        web_turn_on();
    else
        web_turn_off();
    pthread_mutex_unlock(&g_switch_lock);
    pthread_mutex_lock(&g_conf_lock);
    g_web_wanted = on;
    pthread_mutex_unlock(&g_conf_lock);
    save_settings(NULL);
}

/* server_mic_fn: the setting and the volume are kept for the next
   launches; muting lasts until the service ends. */
static void command_mic(uint32_t command, int32_t arg)
{
    if(command == BS_CMD_MIC)
        mic_set_enabled(g_mic, arg != 0);
    else if(command == BS_CMD_MIC_MUTE)
        mic_set_muted(g_mic, arg != 0);
    else
        mic_set_volume(g_mic, (uint32_t)(arg < 0 ? 0 : arg));
    if(command != BS_CMD_MIC_MUTE)
        save_settings(NULL);
}

/* server_lang_fn: the app's language, for the page; kept for the next
   launches, which the page may see before the app tells it again. */
static void command_lang(int32_t sony)
{
    int lang = i18n_from_sony(sony);
    if(lang == i18n_in_use())
        return;
    i18n_use(lang);
    trace("page language %s", i18n_langs[lang].code);
    save_settings(NULL);
    pthread_mutex_lock(&g_web_lock);
    if(g_web)
        web_push(g_web);
    pthread_mutex_unlock(&g_web_lock);
}

/* The app checks this file to know whether the service runs, and whether
   it runs from the package installed now (digest of its eboot2.bin). */
static void write_pid(uint64_t digest)
{
    int fd = open(BS_SERVICE_PID, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if(fd < 0)
    {
        trace("pid file not written (errno %d)", errno);
        return;
    }
    char buf[40];
    int n = snprintf(buf, sizeof(buf), "%d %016llx\n", (int)getpid(), (unsigned long long)digest);
    if(file_write_all(fd, buf, (size_t)n) != 0)
        trace("pid file incomplete (errno %d)", errno);
    close(fd);
}

/* The app sends BS_CMD_QUIT; SIGTERM is its last resort. The kernel
   releases the port and the socket when the process ends; the pid file goes
   too, so that no later process is taken for the service. */
static void on_sigterm(int sig)
{
    (void)sig;
    unlink(BS_SERVICE_PID);
    _exit(0);
}

int main(void)
{
    /* First: the audio server connects to the companion's library once,
       within 10 s of the launch. */
    int core = core_load();
    /* Read from the package before leaving the sandbox, where /app0 is. */
    uint64_t digest = file_digest(BS_SERVICE_EBOOT_SELF);
    trace_init("service", 1);
    /* Nothing outside the sandbox can be written before it. The service
       keeps its own identity (common/jailbreak.h). */
    int jb = jailbreak(0);
    mkdir(BS_HOME, 0777);
    trace_console();
    crash_report_install("service");
    trace("started, pid %d, jailbreak %d, companion library 0x%x, eboot2.bin %016llx", (int)getpid(), jb,
          (unsigned)core, (unsigned long long)digest);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_sigterm);
    write_pid(digest);
    decoder_global_init();
    struct player_settings set = {
        .volume = (uint32_t)conf_get_int(BS_SERVICE_CONF, "volume", DEFAULT_VOLUME, 0, 100),
        .repeat = (uint32_t)conf_get_int(BS_SERVICE_CONF, "repeat", BS_REPEAT_OFF, BS_REPEAT_OFF, BS_REPEAT_FOLDER),
        .seek_back_s = (uint32_t)conf_get_int(BS_SERVICE_CONF, "seek_back", BS_SEEK_STEP_DEFAULT, BS_SEEK_STEP_MIN,
                                              BS_SEEK_STEP_MAX),
        .seek_forward_s = (uint32_t)conf_get_int(BS_SERVICE_CONF, "seek_forward", BS_SEEK_STEP_DEFAULT,
                                                 BS_SEEK_STEP_MIN, BS_SEEK_STEP_MAX),
    };
    i18n_use(i18n_from_sony(conf_get_int(BS_SERVICE_CONF, "lang", i18n_sony(0), 0, 99)));
    int web_wanted = conf_get_int(BS_SERVICE_CONF, "web", 0, 0, 1);
    g_web_wanted = web_wanted;
    if(server_open(&g_server, BS_SOCKET) != 0)
    {
        trace("no control socket, stopping");
        unlink(BS_SERVICE_PID);
        return 1;
    }
    int mic_wanted = conf_get_int(BS_SERVICE_CONF, "mic", 0, 0, 1);
    int mic_volume = conf_get_int(BS_SERVICE_CONF, "mic_volume", DEFAULT_MIC_VOLUME, 0, 100);
    if(mic_create(&g_mic, mic_wanted, (uint32_t)mic_volume, notify, NULL) != 0 ||
       player_create(&g_player, &set, notify, NULL) != 0)
    {
        trace("player or microphone not created, stopping");
        mic_destroy(g_mic);
        server_close(g_server);
        unlink(BS_SERVICE_PID);
        return 1;
    }
    player_set_mic(g_player, g_mic);
    mkdir(BS_TLS_DIR, 0700);
    /* What uploads cut short by a stop of the service left: none runs yet. */
    char folder[256];
    int swept = upload_dir(folder, sizeof(folder)) == 0 ? upload_sweep(folder) : 0;
    if(swept)
        trace("%d unfinished uploads deleted", swept);
    server_set_player(g_server, g_player, save_settings);
    server_set_web(g_server, switch_web);
    server_set_mic(g_server, command_mic);
    server_set_lang(g_server, command_lang);
    /* A page that does not start (no free port) is tried again at the
       next launch: the saved choice stays. */
    pthread_mutex_lock(&g_switch_lock);
    if(web_wanted)
        web_turn_on();
    pthread_mutex_unlock(&g_switch_lock);
    /* Started once the player answers: the quick menu's buttons go to it. */
    core_start(g_player, save_settings);
    server_run(g_server);
    core_stop();
    pthread_mutex_lock(&g_switch_lock);
    web_turn_off();
    pthread_mutex_unlock(&g_switch_lock);
    player_destroy(g_player);
    mic_destroy(g_mic);
    server_close(g_server);
    unlink(BS_SERVICE_PID);
    trace("stopped");
    return 0;
}
