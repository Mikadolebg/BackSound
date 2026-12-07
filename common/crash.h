#ifndef BACKSOUND_CRASH_H
#define BACKSOUND_CRASH_H

/* On a fatal signal (SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGSYS),
   writes the signal, the faulting address, the run-time address of
   crash_report_install (the ELF's symbol table gives that function's own
   address, hence the load address) and the saved context, word by word,
   to BS_LOG and to stderr. The signal then takes its default course: the
   process ends and the system makes its own crash report. The handler
   runs on its own stack, so that a stack overflow is reported too.
   Console only (FreeBSD layouts). */
void crash_report_install(const char* who);

#endif
