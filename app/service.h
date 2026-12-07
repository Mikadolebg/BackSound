#ifndef BACKSOUND_SERVICE_H
#define BACKSOUND_SERVICE_H

#include <stddef.h>

/* Starting and stopping the background service. The service is the app's
   companion, eboot2.bin of its package: the app signs up with the system's
   audio server (NPXS21007, the Music Core Server that plays Spotify), which
   launches the companion under the title ShellCore gave the app at install
   (the package's category "gdn"). Unlike the app, it keeps running when a
   game starts, and the quick menu shows it (daemon/core.h). The caller has
   left the sandbox. */

/* 0 once the service runs and answers on its socket (started, or replaced
   when it runs from an older package). Else -1 with the reason, for the
   screen, in err. */
int service_start(char* err, size_t len);

/* Asks the service to quit (signals as a last resort). */
void service_stop(void);

#endif
