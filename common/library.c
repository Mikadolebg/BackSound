#include "library.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "audio.h"
#include "file.h"
#include "paths.h"

static char* copy_text(const char* s, size_t n)
{
    char* d = malloc(n + 1);
    if(!d)
        return NULL;
    memcpy(d, s, n);
    d[n] = 0;
    return d;
}

static void add_track(struct library* lib, const char* path, int on_usb)
{
    if(lib->count >= LIBRARY_MAX_TRACKS)
        return;
    /* O_NONBLOCK: a FIFO named .mp3 must not stop the scan. */
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if(fd < 0)
        return;
    struct stat st;
    struct audio_info info;
    struct audio_tags tags;
    int ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && audio_probe_fd(fd, &info, &tags) == 0;
    close(fd);
    if(!ok)
        return; /* not audio the service reads */
    if(lib->count == lib->cap)
    {
        size_t cap = lib->cap ? lib->cap * 2 : 64;
        struct track* grown = realloc(lib->items, cap * sizeof(*grown));
        if(!grown)
            return;
        lib->items = grown;
        lib->cap = cap;
    }
    const char* slash = strrchr(path, '/');
    const char* file = slash ? slash + 1 : path;
    char sub[2 * AUDIO_TEXT_MAX + 8];
    if(tags.artist[0] && tags.album[0])
        snprintf(sub, sizeof(sub), "%s \xe2\x80\x94 %s", tags.artist, tags.album);
    else if(tags.artist[0] || tags.album[0])
        snprintf(sub, sizeof(sub), "%s", tags.artist[0] ? tags.artist : tags.album);
    else
    {
        /* The folder holding the file. */
        const char* end = slash ? slash : path;
        const char* start = end;
        while(start > path && start[-1] != '/')
            start--;
        snprintf(sub, sizeof(sub), "%.*s", (int)(end - start), start);
    }
    struct track* t = &lib->items[lib->count];
    t->path = copy_text(path, strlen(path));
    t->title = tags.title[0] ? copy_text(tags.title, strlen(tags.title)) : copy_text(file, audio_name_base(file));
    t->subtitle = copy_text(sub, strlen(sub));
    /* A duration past 49 days comes from a bogus frame count: unknown. */
    t->duration_ms = info.duration_ms > UINT32_MAX ? 0 : (uint32_t)info.duration_ms;
    t->on_usb = (uint8_t)on_usb;
    if(!t->path || !t->title || !t->subtitle)
    {
        free(t->path);
        free(t->title);
        free(t->subtitle);
        return;
    }
    lib->count++;
}

static void add_folder(struct library* lib, const char* dir)
{
    if(lib->nfolders >= LIBRARY_MAX_FOLDERS)
        return;
    if(!lib->folders)
    {
        lib->folders = calloc(LIBRARY_MAX_FOLDERS, sizeof(*lib->folders));
        if(!lib->folders)
            return;
    }
    char* copy = copy_text(dir, strlen(dir));
    if(copy)
        lib->folders[lib->nfolders++] = copy;
}

/* Whether a folder entry is a file the library lists: an audio name, not
   a folder. */
static int listed_file(const struct dirent* de)
{
    return audio_is_name(de->d_name) && (de->d_type == DT_REG || de->d_type == DT_UNKNOWN);
}

static void scan_dir(struct library* lib, const char* dir, int depth, int on_usb)
{
    DIR* d = opendir(dir);
    if(!d)
        return;
    if(!on_usb)
        add_folder(lib, dir);
    struct dirent* de;
    while((de = readdir(d)) && lib->count < LIBRARY_MAX_TRACKS)
    {
        if(de->d_name[0] == '.')
            continue; /* ".", "..", hidden files and macOS "._" companions */
        char path[1024];
        if(snprintf(path, sizeof(path), "%s/%s", dir, de->d_name) >= (int)sizeof(path))
            continue;
        int is_dir = de->d_type == DT_DIR;
        if(de->d_type == DT_UNKNOWN)
        {
            struct stat st;
            if(stat(path, &st) != 0)
                continue;
            is_dir = S_ISDIR(st.st_mode);
        }
        if(is_dir)
        {
            if(depth < LIBRARY_MAX_DEPTH)
                scan_dir(lib, path, depth + 1, on_usb);
        }
        else if(listed_file(de))
            add_track(lib, path, on_usb);
    }
    closedir(d);
}

static int compare_tracks(const void* a, const void* b)
{
    const struct track* x = a;
    const struct track* y = b;
    if(x->on_usb != y->on_usb)
        return x->on_usb - y->on_usb;
    return strcasecmp(x->path, y->path);
}

void library_free(struct library* lib)
{
    for(size_t i = 0; i < lib->count; i++)
    {
        free(lib->items[i].path);
        free(lib->items[i].title);
        free(lib->items[i].subtitle);
    }
    free(lib->items);
    lib->items = NULL;
    lib->count = lib->cap = 0;
    for(size_t i = 0; i < lib->nfolders; i++)
        free(lib->folders[i]);
    free(lib->folders);
    lib->folders = NULL;
    lib->nfolders = 0;
}

void library_scan(struct library* lib, const char* const* roots, size_t nroots, size_t usb_from)
{
    library_free(lib);
    for(size_t i = 0; i < nroots; i++)
        scan_dir(lib, roots[i], 1, i >= usb_from);
    if(lib->count)
        qsort(lib->items, lib->count, sizeof(*lib->items), compare_tracks);
}

long library_find(const struct library* lib, const char* path)
{
    for(size_t i = 0; i < lib->count; i++)
        if(!strcmp(lib->items[i].path, path))
            return (long)i;
    return -1;
}

static int compare_names(const void* a, const void* b)
{
    return strcasecmp(*(char* const*)a, *(char* const*)b);
}

int library_neighbour(const char* path, int dir, int wrap, char* out, size_t len)
{
    char folder[1024];
    snprintf(folder, sizeof(folder), "%s", path);
    char* slash = strrchr(folder, '/');
    if(!slash)
        return -1;
    *slash = 0;
    const char* current = path + (slash - folder) + 1;
    DIR* d = opendir(folder);
    if(!d)
        return -1;
    char** names = NULL;
    size_t count = 0, cap = 0;
    struct dirent* de;
    while((de = readdir(d)))
    {
        if(!listed_file(de))
            continue;
        if(count == cap)
        {
            size_t ncap = cap ? cap * 2 : 64;
            char** grown = realloc(names, ncap * sizeof(*names));
            if(!grown)
                break;
            names = grown;
            cap = ncap;
        }
        names[count] = strdup(de->d_name);
        if(names[count])
            count++;
    }
    closedir(d);
    int found = -1;
    if(count)
    {
        qsort(names, count, sizeof(*names), compare_names);
        /* The position of the current name, or of where it would be. */
        size_t i = 0;
        while(i < count && strcasecmp(names[i], current) < 0)
            i++;
        int here = i < count && !strcmp(names[i], current);
        long next = dir > 0 ? (long)i + (here ? 1 : 0) : (long)i - 1;
        if(wrap)
            next = ((next % (long)count) + (long)count) % (long)count;
        if(next >= 0 && next < (long)count)
        {
            int n = snprintf(out, len, "%s/%s", folder, names[next]);
            if(n > 0 && (size_t)n < len)
                found = 0;
        }
    }
    for(size_t i = 0; i < count; i++)
        free(names[i]);
    free(names);
    return found;
}

int library_folder(const char* parent, const char* name, char* out, size_t len)
{
    DIR* d = opendir(parent);
    if(!d)
        return -1;
    int rc = -1;
    struct dirent* de;
    while(rc != 0 && (de = readdir(d)))
    {
        if(strcasecmp(de->d_name, name) != 0)
            continue;
        int n = snprintf(out, len, "%s/%s", parent, de->d_name);
        struct stat st;
        if(n > 0 && (size_t)n < len && stat(out, &st) == 0 && S_ISDIR(st.st_mode))
            rc = 0;
    }
    closedir(d);
    return rc;
}

void library_find_roots(struct library_roots* r, int make)
{
    r->n = 0;
    char* data = r->path[0];
    if(library_folder(BS_LIBRARY_PARENT, BS_LIBRARY_NAME, data, sizeof(r->path[0])) == 0)
        r->list[r->n++] = data;
    else if(make)
    {
        snprintf(data, sizeof(r->path[0]), "%s/%s", BS_LIBRARY_PARENT, BS_LIBRARY_NAME);
        mkdir(data, 0777);
        r->list[r->n++] = data;
    }
    r->usb_from = r->n;
    for(int i = 0; i < BS_USB_COUNT && r->n < LIBRARY_MAX_ROOTS; i++)
    {
        char parent[32];
        snprintf(parent, sizeof(parent), BS_USB_PARENT, i);
        if(library_folder(parent, BS_LIBRARY_NAME, r->path[r->n], sizeof(r->path[0])) == 0)
        {
            r->list[r->n] = r->path[r->n];
            r->n++;
        }
    }
}

/* The walk of scan_dir, without opening the files. */
static uint64_t sign_dir(uint64_t h, const char* dir, int depth)
{
    DIR* d = opendir(dir);
    if(!d)
        return h;
    struct dirent* de;
    while((de = readdir(d)))
    {
        if(de->d_name[0] == '.')
            continue;
        char path[1024];
        if(snprintf(path, sizeof(path), "%s/%s", dir, de->d_name) >= (int)sizeof(path))
            continue;
        struct stat st;
        if(stat(path, &st) != 0)
            continue;
        if(S_ISDIR(st.st_mode))
        {
            if(depth < LIBRARY_MAX_DEPTH)
                h = sign_dir(file_fnv(h, path, strlen(path)), path, depth + 1);
        }
        else if(S_ISREG(st.st_mode) && audio_is_name(de->d_name))
        {
            int64_t facts[3] = {(int64_t)st.st_size, (int64_t)st.st_mtim.tv_sec, (int64_t)st.st_mtim.tv_nsec};
            h = file_fnv(file_fnv(h, path, strlen(path)), facts, sizeof(facts));
        }
    }
    closedir(d);
    return h;
}

uint64_t library_signature(const char* const* roots, size_t nroots)
{
    uint64_t h = FNV_OFFSET;
    for(size_t i = 0; i < nroots; i++)
        h = sign_dir(h, roots[i], 1);
    return h;
}
