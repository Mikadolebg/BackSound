#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <orbis/Sysmodule.h>
#include <orbis/libkernel.h>

#include "canvas.h"
#include "client.h"
#include "clock.h"
#include "conf.h"
#include "crash.h"
#include "font.h"
#include "i18n.h"
#include "inet.h"
#include "jailbreak.h"
#include "library.h"
#include "pad.h"
#include "paths.h"
#include "refresh.h"
#include "service.h"
#include "trace.h"
#include "ui.h"
#include "video.h"
#include "watch.h"

/* The app: lists the audio files, sends commands to the background service
   and shows its status. Closing it, or starting a game, leaves the
   playback going on in the service. */

/* The controller is read once per video frame while the app has the
   focus, four times a second otherwise; nothing is drawn while another
   screen has the focus. The focus is checked once per second. */
#define FRAME_US        16667
#define BACKGROUND_US   250000
#define FOCUS_CHECK_MS  1000
#define SYSMODULE_FREETYPE 0x009A
#define PARAM_LANG         1    /* the system's language (common/i18n.h) */
#define PARAM_ENTER_BUTTON 1000 /* 1: cross confirms */
#define LANG_SYSTEM_SAVED  -1   /* ui.conf's "lang" when the system's is followed */

/* The console's own interface fonts, read at run time: SST for Latin,
   Greek and Cyrillic, and a face for each script SST lacks, for the
   languages and the titles of files. */
static const struct
{
    int slot;
    const char* path;
} kFonts[] = {
    {FONT_REGULAR, "/preinst/common/font/SST-Roman.otf"},
    {FONT_MEDIUM, "/preinst/common/font/SST-Medium.otf"},
    {FONT_ARABIC, "/preinst/common/font/SSTArabic-Roman.otf"},
    {FONT_ARABIC_MEDIUM, "/preinst/common/font/SSTArabic-Medium.otf"},
    {FONT_JAPANESE, "/preinst/common/font/SSTJpPro-Regular.otf"},
    {FONT_CHINESE, "/preinst/common/font/DFHEI5-SONY.ttf"},
    {FONT_KOREAN, "/preinst/common/font/SCEPS4Yoongd-Medium.otf"},
};

int sceSystemServiceParamGetInt(int32_t id, int32_t* value);
int sceSystemServiceGetStatus(void* status);

static struct canvas g_canvas;
static struct ui g_ui;
static struct library g_lib;
static struct client g_client;
static int g_jailbroken;
static struct refresh g_refresh;
static uint64_t g_scanned_signature; /* of the folders at the last scan */
/* The library folders present at the last look. */
static struct library_roots g_roots;

static void present(void)
{
    ui_draw(&g_ui, &g_canvas);
    memcpy(video_buffer(), g_canvas.px, (size_t)VIDEO_WIDTH * VIDEO_HEIGHT * 4);
    video_flip();
}

/* SceSystemServiceStatus: an int, then isSystemUiOverlaid and
   isInBackgroundExecution. */
static int in_background(void)
{
    unsigned char status[256];
    memset(status, 0, sizeof(status));
    return sceSystemServiceGetStatus(status) == 0 && status[5];
}

static void failed(const char* message, const char* detail)
{
    g_ui.screen = UI_FAILED;
    snprintf(g_ui.message, sizeof(g_ui.message), "%s", message);
    snprintf(g_ui.detail, sizeof(g_ui.detail), "%s", detail);
    trace("%s %s", message, detail);
}

static uint64_t roots_signature(void)
{
    library_find_roots(&g_roots, 1);
    return library_signature(g_roots.list, g_roots.n);
}

/* Scans the folders, then watches those of the disk and /data (where the
   BackSound folder may be made or renamed). */
static void scan_library(void)
{
    library_find_roots(&g_roots, 1);
    long long t0 = clock_now_ms();
    library_scan(&g_lib, g_roots.list, g_roots.n, g_roots.usb_from);
    g_scanned_signature = library_signature(g_roots.list, g_roots.n);
    trace("%zu tracks found in %lld ms", g_lib.count, clock_now_ms() - t0);
    const char* dirs[LIBRARY_MAX_FOLDERS + 1];
    size_t n = 0;
    for(size_t i = 0; i < g_lib.nfolders; i++)
        dirs[n++] = g_lib.folders[i];
    dirs[n++] = BS_LIBRARY_PARENT;
    watch_folders(dirs, n);
}

static void rescan(void)
{
    g_ui.screen = UI_SCANNING;
    present();
    scan_library();
    g_ui.screen = UI_LIBRARY;
    ui_library_changed(&g_ui);
}

/* After a change seen by the kernel: no scanning screen, and the focus
   stays on the file it was on when that file is still there. */
static void rescan_quietly(void)
{
    char focused[BS_PATH_MAX] = "";
    if(g_ui.focus < g_lib.count)
        snprintf(focused, sizeof(focused), "%s", g_lib.items[g_ui.focus].path);
    scan_library();
    long i = focused[0] ? library_find(&g_lib, focused) : -1;
    if(i >= 0)
        g_ui.focus = (size_t)i;
    else
        ui_library_changed(&g_ui);
}

/* The jumps as BS_CMD_SEEK_STEPS carries them. */
static int32_t seek_steps_arg(void)
{
    return (int32_t)((uint32_t)g_ui.seek_back_s | (uint32_t)g_ui.seek_forward_s << 16);
}

/* Starts the service when needed and connects to it. */
static int connect_service(void)
{
    char err[256];
    if(service_start(err, sizeof(err)) != 0)
    {
        failed(T("app.no_start"), err);
        return -1;
    }
    if(client_connect(&g_client, BS_SOCKET) != 0)
    {
        snprintf(err, sizeof(err), T("app.refused"), errno);
        failed(T("app.no_answer"), err);
        return -1;
    }
    g_ui.service_up = 1;
    /* The page shows in the app's language, and jumps as the app does. */
    client_send(&g_client, BS_CMD_LANG, i18n_sony(ui_language(&g_ui)), NULL);
    client_send(&g_client, BS_CMD_SEEK_STEPS, seek_steps_arg(), NULL);
    client_send(&g_client, BS_CMD_STATUS, 0, NULL);
    return 0;
}

/* Starting or stopping the service blocks for up to several seconds (the
   system launches it, or it is given time to quit): the screen says so
   first. */
static void busy(const char* message)
{
    g_ui.screen = UI_STARTING;
    snprintf(g_ui.message, sizeof(g_ui.message), "%s", message);
    present();
}

static void start(void)
{
    busy(T("app.starting"));
    trace("start screen shown");
    if(!g_jailbroken)
    {
        failed(T("app.no_jailbreak"), T("app.start_goldhen"));
        return;
    }
    if(connect_service() == 0)
        rescan();
}

static void send_command(const struct ui_action* a)
{
    /* A command after the service was stopped starts it again. */
    if(!client_connected(&g_client))
    {
        busy(T("app.starting"));
        if(connect_service() != 0)
            return;
        g_ui.screen = UI_LIBRARY;
    }
    if(client_send(&g_client, a->command, a->arg, a->path) != 0)
    {
        g_ui.service_up = 0;
        trace("command %u not sent, service gone", a->command);
    }
}

/* The app's own settings, kept between launches. The language is saved
   by its console number, LANG_SYSTEM_SAVED for the system's. */
static void save_ui_settings(void)
{
    static const char* const keys[] = {"text_px",   "lang",      "volume_step", "mic_volume_step",
                                       "zoom_lock", "seek_back", "seek_forward"};
    int lang = g_ui.lang_choice >= 0 ? i18n_sony(g_ui.lang_choice) : LANG_SYSTEM_SAVED;
    int v[] = {g_ui.text_px,     lang,           g_ui.volume_step,  g_ui.mic_volume_step,
               g_ui.zoom_locked, g_ui.seek_back_s, g_ui.seek_forward_s};
    if(conf_write_ints(BS_UI_CONF, keys, v, (int)(sizeof(v) / sizeof(v[0]))) != 0)
        trace("settings not saved (errno %d)", errno);
}

/* The settings save_ui_settings() wrote, and the system's language. */
static void load_ui_settings(int enter_cross)
{
    ui_init(&g_ui, &g_lib, conf_get_int(BS_UI_CONF, "text_px", UI_TEXT_DEFAULT, UI_TEXT_MIN, 99), enter_cross);
    g_ui.volume_step = conf_get_int(BS_UI_CONF, "volume_step", UI_VOLUME_STEP_DEFAULT, UI_VOLUME_STEP_MIN,
                                    UI_VOLUME_STEP_MAX);
    g_ui.mic_volume_step = conf_get_int(BS_UI_CONF, "mic_volume_step", UI_VOLUME_STEP_DEFAULT, UI_VOLUME_STEP_MIN,
                                        UI_VOLUME_STEP_MAX);
    g_ui.zoom_locked = conf_get_int(BS_UI_CONF, "zoom_lock", 0, 0, 1);
    g_ui.seek_back_s =
        conf_get_int(BS_UI_CONF, "seek_back", BS_SEEK_STEP_DEFAULT, BS_SEEK_STEP_MIN, BS_SEEK_STEP_MAX);
    g_ui.seek_forward_s =
        conf_get_int(BS_UI_CONF, "seek_forward", BS_SEEK_STEP_DEFAULT, BS_SEEK_STEP_MIN, BS_SEEK_STEP_MAX);
    int32_t sony = 1;
    int rc = sceSystemServiceParamGetInt(PARAM_LANG, &sony);
    int saved = conf_get_int(BS_UI_CONF, "lang", LANG_SYSTEM_SAVED, LANG_SYSTEM_SAVED, 99);
    ui_set_language(&g_ui, saved == LANG_SYSTEM_SAVED ? -1 : i18n_from_sony(saved), i18n_from_sony(sony));
    trace("language %s (system's %d, 0x%x; saved %d)", i18n_langs[ui_language(&g_ui)].code, (int)sony,
          (unsigned)rc, saved);
}

static int handle(const struct ui_action* a)
{
    switch(a->kind)
    {
    case UA_NONE:
        return 0;
    case UA_REDRAW:
        return 1;
    case UA_TEXT_SIZE:
    case UA_VOLUME_STEP:
    case UA_ZOOM_LOCK:
        save_ui_settings();
        return 1;
    case UA_SEEK_STEPS:
        save_ui_settings();
        if(client_connected(&g_client) && client_send(&g_client, BS_CMD_SEEK_STEPS, seek_steps_arg(), NULL) != 0)
            g_ui.service_up = 0;
        return 1;
    case UA_LANGUAGE:
        save_ui_settings();
        /* A stopped service learns it when it starts again. */
        if(client_connected(&g_client) &&
           client_send(&g_client, BS_CMD_LANG, i18n_sony(ui_language(&g_ui)), NULL) != 0)
            g_ui.service_up = 0;
        return 1;
    case UA_RESCAN:
        rescan();
        return 1;
    case UA_COMMAND:
        send_command(a);
        return 1;
    case UA_STOP_SERVICE:
        busy(T("app.stopping"));
        client_close(&g_client);
        service_stop();
        g_ui.service_up = 0;
        g_ui.have_status = 0;
        g_ui.volume_target = -1;
        g_ui.screen = UI_LIBRARY;
        trace("service stopped from the menu");
        return 1;
    case UA_RETRY:
        start();
        return 1;
    }
    return 0;
}

/* The service's news: 1 when the screen changed. */
static int poll_service(void)
{
    if(!client_connected(&g_client))
        return 0;
    struct bs_status st;
    int r = client_poll(&g_client, &st);
    if(r > 0)
    {
        ui_status(&g_ui, &st);
        /* The address shown for the remote control page. */
        if(st.web_port && !g_ui.address[0] && inet_local_address(g_ui.address, sizeof(g_ui.address)) != 0)
            g_ui.address[0] = 0;
        g_ui.service_up = 1;
        return 1;
    }
    if(r < 0)
    {
        trace("connection to the service lost");
        g_ui.service_up = 0;
        return 1;
    }
    return 0;
}

/* The library follows its folders: a change seen by the kernel is scanned
   once the files hold still (a copy may be under way), and only when the
   files differ from the last scan. 1 when the screen changed. */
static int follow_library(long long now)
{
    if(watch_changed())
        refresh_changed(&g_refresh, now, roots_signature());
    if(!refresh_check_due(&g_refresh, now) || !refresh_settled(&g_refresh, now, roots_signature()) ||
       g_refresh.signature == g_scanned_signature)
        return 0;
    rescan_quietly();
    return 1;
}

int main(void)
{
    trace_init("app", 1);
    signal(SIGPIPE, SIG_IGN);
    int rc = sceSysmoduleLoadModule(SYSMODULE_FREETYPE);
    g_jailbroken = jailbreak(1) == 0;
    mkdir(BS_HOME, 0777);
    trace_console();
    crash_report_install("app");
    trace("started, jailbroken %d, FreeType module 0x%x", g_jailbroken, (unsigned)rc);
    /* Each start-up step is traced: a crash between two lines shows where
       it happened, along with the crash report. */
    rc = font_init();
    trace("FreeType init 0x%x", (unsigned)rc);
    for(size_t i = 0; i < sizeof(kFonts) / sizeof(kFonts[0]) && rc == 0; i++)
        trace("font %s: 0x%x", kFonts[i].path, (unsigned)font_add(kFonts[i].slot, kFonts[i].path));
    g_canvas.w = g_canvas.stride = VIDEO_WIDTH;
    g_canvas.h = VIDEO_HEIGHT;
    g_canvas.px = malloc((size_t)VIDEO_WIDTH * VIDEO_HEIGHT * 4);
    rc = video_init();
    trace("video init 0x%x, canvas %s", (unsigned)rc, g_canvas.px ? "allocated" : "not allocated");
    if(rc != 0 || !g_canvas.px)
        return 1;
    rc = pad_init();
    trace("controller 0x%x", (unsigned)rc);
    int32_t enter = 1;
    sceSystemServiceParamGetInt(PARAM_ENTER_BUTTON, &enter);
    client_init(&g_client);
    load_ui_settings(enter == 1);
    watch_open();
    start();
    int dirty = 1, background = 0;
    long long next_focus_check = 0;
    for(;;)
    {
        enum ui_key keys[16];
        int n = pad_poll(keys, 16);
        g_ui.held_ms = pad_held_ms();
        for(int i = 0; i < n; i++)
        {
            struct ui_action a = ui_key(&g_ui, keys[i]);
            dirty |= handle(&a);
        }
        dirty |= poll_service();
        long long now = clock_now_ms();
        if(now >= next_focus_check)
        {
            int bg = in_background();
            if(bg != background)
                trace("%s", bg ? "in the background" : "in the foreground");
            if(!bg && background)
                dirty = 1;
            background = bg;
            next_focus_check = now + FOCUS_CHECK_MS;
        }
        dirty |= follow_library(now);
        if(dirty && !background)
        {
            present();
            dirty = 0;
        }
        sceKernelUsleep(background ? BACKGROUND_US : FRAME_US);
    }
}
