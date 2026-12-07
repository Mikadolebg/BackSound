#include "watch.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "trace.h"

/* FreeBSD's kqueue, from libkernel: the OpenOrbis headers (musl) have no
   sys/event.h, so the structure and values of FreeBSD 9 are written here. */
struct fbsd_kevent
{
    uintptr_t ident;
    int16_t filter;
    uint16_t flags;
    uint32_t fflags;
    intptr_t data;
    void* udata;
};

int kqueue(void);
int kevent(int kq, const struct fbsd_kevent* changes, int nchanges, struct fbsd_kevent* events, int nevents,
           const struct timespec* timeout);

#define EVFILT_VNODE (-4)
#define EVFILT_FS    (-9)
#define EV_ADD       0x0001
#define EV_CLEAR     0x0020
#define EV_ERROR     0x4000
/* A folder's entries changed (NOTE_WRITE), or the folder itself was
   deleted, renamed or revoked (its drive went away). */
#define NOTE_DELETE  0x0001
#define NOTE_WRITE   0x0002
#define NOTE_EXTEND  0x0004
#define NOTE_RENAME  0x0020
#define NOTE_REVOKE  0x0040
#define FOLDER_NOTES (NOTE_DELETE | NOTE_WRITE | NOTE_EXTEND | NOTE_RENAME | NOTE_REVOKE)
/* EVFILT_FS: sys/mount.h's mount and unmount events (vfs_event_signal). */
#define VQ_MOUNT     0x0008
#define VQ_UNMOUNT   0x0010

#define MAX_FOLDERS 80
#define EVENTS      16

static int g_kq = -1;
static int g_fd[MAX_FOLDERS];
static size_t g_nfd;

int watch_open(void)
{
    g_kq = kqueue();
    if(g_kq < 0)
    {
        trace("watch: kqueue failed (errno %d)", errno);
        return -1;
    }
    struct fbsd_kevent fs = {0, EVFILT_FS, EV_ADD | EV_CLEAR, 0, 0, NULL};
    int rc = kevent(g_kq, &fs, 1, NULL, 0, NULL);
    trace("watch: mount events %s", rc == 0 ? "on" : "unavailable");
    return 0;
}

void watch_folders(const char* const* dirs, size_t n)
{
    if(g_kq < 0)
        return;
    /* Closing a descriptor removes its events from the queue. */
    for(size_t i = 0; i < g_nfd; i++)
        close(g_fd[i]);
    g_nfd = 0;
    for(size_t i = 0; i < n && g_nfd < MAX_FOLDERS; i++)
    {
        int fd = open(dirs[i], O_RDONLY);
        if(fd < 0)
            continue;
        struct fbsd_kevent ev = {(uintptr_t)fd, EVFILT_VNODE, EV_ADD | EV_CLEAR, FOLDER_NOTES, 0, NULL};
        if(kevent(g_kq, &ev, 1, NULL, 0, NULL) != 0)
        {
            close(fd);
            continue;
        }
        g_fd[g_nfd++] = fd;
    }
    trace("watch: %zu of %zu folders watched", g_nfd, n);
}

int watch_changed(void)
{
    if(g_kq < 0)
        return 0;
    struct fbsd_kevent ev[EVENTS];
    struct timespec now = {0, 0};
    int changed = 0, n;
    while((n = kevent(g_kq, NULL, 0, ev, EVENTS, &now)) > 0)
    {
        for(int i = 0; i < n; i++)
        {
            if(ev[i].flags & EV_ERROR)
                continue;
            if(ev[i].filter == EVFILT_VNODE)
                changed = 1;
            else if(ev[i].filter == EVFILT_FS && (ev[i].fflags & (VQ_MOUNT | VQ_UNMOUNT)))
                changed = 1;
        }
        if(n < EVENTS)
            break;
    }
    return changed;
}
