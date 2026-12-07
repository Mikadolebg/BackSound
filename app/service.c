#include "service.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <orbis/Sysmodule.h>

#include "file.h"
#include "i18n.h"
#include "net.h"
#include "paths.h"
#include "protocol.h"
#include "trace.h"

/* The sign-up was read in libSceCustomMusicService and
   libSceMusicCoreServerClientJsEx on firmware 10.50. */

#define SYSMODULE_CUSTOM_MUSIC_SERVICE 0xf8
/* The kind of companion the audio server launches from the app's package. */
#define CORE_TYPE "customcore"
/* The thread that brings the companion's events to the app. */
#define EVENT_PRIORITY 700
#define EVENT_STACK    0x20000
/* The audio server gives a companion 10 s to connect after its launch;
   the service then opens its socket. Polled: the socket gives no event
   before it exists. */
#define START_TIMEOUT_MS 15000
#define START_STEP_MS    100
/* Stop: QUIT, then SIGTERM, then SIGKILL, each given this long. */
#define STOP_WAIT_STEPS 30
#define STOP_STEP_US    100000

typedef void (*core_event_fn)(const char* type, const char* name, const char* payload);
int sceMusicCoreServerRegistEventCallback(const char* type, core_event_fn cb, uint32_t priority, uint64_t stack,
                                          const char* thread);
int sceMusicCoreServerTriggerEvent(const char* name, const char* payload);
int sceMusicCoreServerCheckCoreStatus(const char* type);

/* The pid file: the service's pid and the digest of the eboot2.bin it
   runs from. -1 without one. */
static pid_t read_pid(uint64_t* digest)
{
    int fd = open(BS_SERVICE_PID, O_RDONLY);
    if(fd < 0)
        return -1;
    char buf[40];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if(n <= 0)
        return -1;
    buf[n] = 0;
    char* end;
    long p = strtol(buf, &end, 10);
    if(digest)
        *digest = strtoull(end, NULL, 16);
    return p > 0 ? (pid_t)p : -1;
}

/* EPERM means alive too: the process exists but may not be signalled. */
static int pid_alive(pid_t p)
{
    return kill(p, 0) == 0 || errno == EPERM;
}

static int wait_gone(pid_t p)
{
    for(int i = 0; i < STOP_WAIT_STEPS; i++)
    {
        if(!pid_alive(p))
            return 1;
        usleep(STOP_STEP_US);
    }
    return !pid_alive(p);
}

/* QUIT over the socket: 0 when sent, -1 when nothing answers. */
static int send_quit(void)
{
    int fd = net_connect(BS_SOCKET);
    if(fd < 0)
        return -1;
    struct bs_request rq;
    memset(&rq, 0, sizeof(rq));
    rq.magic = BS_MAGIC;
    rq.version = BS_VERSION;
    rq.command = BS_CMD_QUIT;
    net_send_all(fd, &rq, sizeof(rq));
    close(fd);
    return 0;
}

/* QUIT; SIGTERM then SIGKILL only when the socket answered (the pid is
   then surely the service's). When it does not answer, the pid file
   outlived the service and its number may belong to another process:
   nothing is signalled. 0 when the service is gone, -1 if it lives on. */
static int stop_process(pid_t p)
{
    if(send_quit() != 0)
    {
        trace("service: no answer on the socket, pid file of %d taken as stale", (int)p);
        return 0;
    }
    if(wait_gone(p))
        return 0;
    trace("service: pid %d did not quit, SIGTERM", (int)p);
    kill(p, SIGTERM);
    if(wait_gone(p))
        return 0;
    trace("service: pid %d ignored SIGTERM, SIGKILL", (int)p);
    kill(p, SIGKILL);
    return wait_gone(p) ? 0 : -1;
}

static int wait_socket(int timeout_ms)
{
    for(int t = 0; t <= timeout_ms; t += START_STEP_MS)
    {
        int fd = net_connect(BS_SOCKET);
        if(fd >= 0)
        {
            close(fd);
            return 1;
        }
        usleep(START_STEP_MS * 1000);
    }
    return 0;
}

/* The companion sends the app nothing: traced if it ever does. */
static void on_core_event(const char* type, const char* name, const char* payload)
{
    (void)payload;
    trace("service: event \"%s\" from the %s", name, type);
}

/* Signs the app up with the audio server, once per process, and asks for
   the companion. The asynchronous event is what launches it for an app
   such as this one: the synchronous calls load a companion only for the
   mini app in the foreground (a web app, as Spotify's). The server
   launches it again when it is gone. 0, or a negative error. */
static int sign_up(void)
{
    static int signed_up;
    if(!signed_up)
    {
        int rc = sceSysmoduleLoadModule(SYSMODULE_CUSTOM_MUSIC_SERVICE);
        trace("service: audio server library 0x%x", (unsigned)rc);
        rc = sceMusicCoreServerRegistEventCallback(CORE_TYPE, on_core_event, EVENT_PRIORITY, EVENT_STACK,
                                                   "BackSoundCore");
        trace("service: signed up as %s (0x%x)", CORE_TYPE, (unsigned)rc);
        if(rc < 0)
            return rc;
        signed_up = 1;
    }
    /* 0: the companion runs; 0x80fd000f: it is to be launched; any other
       code: the server turned the app away. */
    trace("service: companion status 0x%x", (unsigned)sceMusicCoreServerCheckCoreStatus(CORE_TYPE));
    int rc = sceMusicCoreServerTriggerEvent("start", "{}");
    trace("service: start requested (0x%x)", (unsigned)rc);
    return rc;
}

/* A service that answers without a pid file was not launched as the
   companion: it would keep the socket's clients and its sound. Asked to
   quit; 0 once its socket no longer answers. */
static int quit_unlisted(void)
{
    trace("service: a service without a pid file answers, asked to quit");
    if(send_quit() != 0)
        return 0;
    for(int i = 0; i < STOP_WAIT_STEPS; i++)
    {
        if(!wait_socket(0))
            return 0;
        usleep(STOP_STEP_US);
    }
    return -1;
}

int service_start(char* err, size_t len)
{
    uint64_t package = file_digest(BS_SERVICE_EBOOT_APP), running = 0;
    pid_t pid = read_pid(&running);
    trace("service: start (pid %d, eboot2.bin %016llx, running %016llx)", (int)pid, (unsigned long long)package,
          (unsigned long long)running);
    int stuck = 0;
    if(pid > 0 && pid_alive(pid))
        stuck = running != package && stop_process(pid) != 0;
    else if(wait_socket(0))
        stuck = quit_unlisted() != 0;
    if(stuck)
    {
        snprintf(err, len, T("app.service_stuck"), (int)pid);
        return -1;
    }
    if(pid <= 0 || !pid_alive(pid))
        unlink(BS_SERVICE_PID);
    /* At each launch, as Spotify's app: a companion that runs is kept and
       learns that the app is back. */
    int rc = sign_up();
    if(rc >= 0 && wait_socket(START_TIMEOUT_MS))
        return 0;
    int status = sceMusicCoreServerCheckCoreStatus(CORE_TYPE);
    trace("service: no socket (companion status 0x%x)", (unsigned)status);
    snprintf(err, len, T("app.service_launch"), (unsigned)(rc < 0 ? rc : status));
    return -1;
}

void service_stop(void)
{
    pid_t pid = read_pid(NULL);
    if(pid > 0 && pid_alive(pid) && stop_process(pid) != 0)
    {
        trace("service: pid %d survived SIGKILL", (int)pid);
        return;
    }
    unlink(BS_SERVICE_PID);
}
