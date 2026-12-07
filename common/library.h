#ifndef BACKSOUND_LIBRARY_H
#define BACKSOUND_LIBRARY_H

#include <stddef.h>
#include <stdint.h>

/* The audio files the app offers: the BackSound folder of /data and of
   each USB drive, sorted the way the service walks a folder (path order,
   ignoring case). */

#define LIBRARY_MAX_TRACKS  2000
#define LIBRARY_MAX_DEPTH   4
/* Folders of the console's disk kept for watching (app/watch.h). */
#define LIBRARY_MAX_FOLDERS 64

struct track
{
    char* path;
    char* title;    /* tag title, else the file name */
    char* subtitle; /* artist and album, else the folder name */
    uint32_t duration_ms; /* 0 when unknown */
    uint8_t on_usb;
};

struct library
{
    struct track* items;
    size_t count;
    size_t cap;
    /* The folders walked outside USB drives, roots included, at most
       LIBRARY_MAX_FOLDERS: the ones whose changes the app watches. */
    char** folders;
    size_t nfolders;
};

/* Scans roots[0..nroots) (missing folders are skipped); the previous
   content is freed. usb_from: index of the first root on a USB drive. */
void library_scan(struct library* lib, const char* const* roots, size_t nroots, size_t usb_from);
void library_free(struct library* lib);

/* Index of path, or -1. */
long library_find(const struct library* lib, const char* path);

/* The file after (dir > 0) or before path in its folder, of those the
   library lists, in its order; wrap goes around the ends. 0 with out set
   (len bytes), or -1. */
int library_neighbour(const char* path, int dir, int wrap, char* out, size_t len);

/* The folder of parent named name, compared without case, written to out:
   0, or -1 when parent has none (or out is too small). */
int library_folder(const char* parent, const char* name, char* out, size_t len);

#define LIBRARY_MAX_ROOTS 9 /* /data and the 8 USB ports */

struct library_roots
{
    char path[LIBRARY_MAX_ROOTS][256];
    const char* list[LIBRARY_MAX_ROOTS];
    size_t n;
    size_t usb_from; /* index of the first USB drive's */
};

/* The BackSound folders present now, in any case: /data's first (made
   when make is set and /data has none), then each USB drive's. */
void library_find_roots(struct library_roots* r, int make);

/* A digest of the files the library would list under roots (paths, sizes,
   modification times): it changes while a file is still being copied. */
uint64_t library_signature(const char* const* roots, size_t nroots);

#endif
