#ifndef BACKSOUND_JAILBREAK_H
#define BACKSOUND_JAILBREAK_H

/* Leaves the app sandbox (jailbreak.c): uid 0, prison0, the real root.
   With system_identity, the Sony credentials of a system process as well:
   the app needs them, the audio server accepting a client with them only
   (app/service.c). Without, the process keeps its own, with bit 60 of
   their first word added: the kernel's registry refuses its entry of the
   background volume to a process without it (daemon/core.c). 0, or -1
   when the kernel cannot be reached (no jailbroken firmware). Done once
   per process. */
int jailbreak(int system_identity);

#endif
