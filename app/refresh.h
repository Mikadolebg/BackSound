#ifndef BACKSOUND_REFRESH_H
#define BACKSOUND_REFRESH_H

#include <stdint.h>

/* When to scan the library again after the kernel reported a change in its
   folders: once their signature (library_signature) has held still for
   REFRESH_SETTLE_MS. A file still being copied (over FTP) keeps changing
   it, so the scan reads it once complete. Nothing runs while nothing
   changes. */

#define REFRESH_SETTLE_MS 1000

struct refresh
{
    int pending;
    long long due_ms;
    uint64_t signature;
};

/* A change was reported; signature is the folders' signature now. */
void refresh_changed(struct refresh* r, long long now_ms, uint64_t signature);

/* 1 when the signature is to be taken again (a change is pending and its
   delay has passed). */
int refresh_check_due(const struct refresh* r, long long now_ms);

/* With the signature taken after the delay: 1 when it held still, the
   library is to be scanned and nothing is pending any more; 0 when it
   moved, and the delay starts again. */
int refresh_settled(struct refresh* r, long long now_ms, uint64_t signature);

#endif
