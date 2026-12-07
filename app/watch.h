#ifndef BACKSOUND_WATCH_H
#define BACKSOUND_WATCH_H

#include <stddef.h>

/* The kernel tells the app when the library may have changed (kqueue): an
   entry added, removed or renamed in a watched folder of the console's
   disk, or a file system mounted or unmounted (a USB drive plugged in or
   out). Folders of USB drives are not held open, so that a drive can
   always be unmounted. Console only (watch_ps4.c); the app asks once per
   frame, without waiting. */

/* 0, or -1 when the kernel queue cannot be made (traced). */
int watch_open(void);

/* Watches dirs from now on, in place of the previous ones. */
void watch_folders(const char* const* dirs, size_t n);

/* 1 when something changed since the last call, else 0. */
int watch_changed(void);

#endif
