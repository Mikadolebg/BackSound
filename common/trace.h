#ifndef BACKSOUND_TRACE_H
#define BACKSOUND_TRACE_H

/* One line per call in BS_LOG (readable over FTP), prefixed with the name
   given to trace_init(). With to_console, the line also goes to stderr,
   which both programs redirect to /dev/console (the kernel log). */
void trace_init(const char* who, int to_console);

/* stdout and stderr to /dev/console, the kernel log (readable on port
   3232 with GoldHEN). */
void trace_console(void);
void trace(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

#endif
