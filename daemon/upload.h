#ifndef BACKSOUND_UPLOAD_H
#define BACKSOUND_UPLOAD_H

#include <stddef.h>

#include "io.h"

/* Audio files sent from the remote control page (daemon/web.c, POST
   /api/upload) into the library folder of /data, where the app and the
   page find them by themselves. A file is written to a hidden temporary
   file of that folder, flushed to the disk, checked to hold audio
   BackSound plays (common/audio.h), then renamed: the folder never shows
   half a file, and never loses one already there (a name taken gets
   " (2)" and so on). */

#define UPLOAD_NAME_MAX 200 /* bytes of a file's name */

struct upload_limits
{
    long long max_bytes;      /* of one file */
    long long reserve_bytes;  /* the disk keeps this much free */
    int rate_window_ms;       /* 0, or each span this long of a file brings */
    long long rate_min_bytes; /* at least this much, else it is given up */
};

/* The limits of the console: files up to 2 GiB, 1 GiB left free, and
   256 KiB every 30 s at least (a page that trickles keeps no place). */
extern const struct upload_limits upload_console_limits;

/* 1 when dir's disk can take length bytes beside what the uploads under
   way have still to write, and keep its reserve free (refused when its
   free space cannot be read). */
int upload_space_ok(const char* dir, long long length, const struct upload_limits* lim);

/* Deletes the temporary files of uploads that a stopped service left in
   dir; only while no upload runs. Returns how many. */
int upload_sweep(const char* dir);

/* 1 when name may be a file of the folder: the name of an audio file
   (audio_is_name), valid UTF-8 of at most UPLOAD_NAME_MAX bytes, without
   a slash, a backslash, a control character or a leading dot. */
int upload_name_ok(const char* name);

/* Receives length bytes from io into dir under name: the first have bytes
   were read with the request's head (first). Returns the HTTP code: 201
   with the name given in saved, 400 for a bad name or length, 413 too
   large, 415 not audio BackSound plays, 507 not enough space, 408 when
   the page stops sending for 30 s or sends too slowly (lim), 500 when the
   disk fails; 0 when the connection broke (nothing to answer). Nothing is
   left in dir but a whole file. */
int upload_receive(struct io* io, const char* dir, const char* name, long long length, const char* first,
                   size_t have, const struct upload_limits* lim, char* saved, size_t saved_len);

/* Answers POST /api/upload_check?name=N&size=S (check: whether the file
   would be taken, its name, its size, the space left) or POST
   /api/upload?name=N, the file as the body, have bytes of it read with
   the head at body; busy: too many under way (503). dir_fn writes the
   folder the file goes to: 0, or -1 (500). */
void upload_request(struct io* io, const char* ip, const char* head, const char* query, int check, int busy,
                    int (*dir_fn)(char* out, size_t len), const struct upload_limits* lim, const char* body,
                    size_t have);

#endif
