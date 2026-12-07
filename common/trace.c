#include "trace.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#include "paths.h"

/* Past TRACE_MAX bytes the log becomes backsound.log.old and a new one
   starts: the log stays readable and bounded on the console's disk. */
#define TRACE_MAX (512 * 1024)

static const char* g_who = "?";
static int g_console;

void trace_console(void)
{
    int fd = open("/dev/console", O_RDWR);
    if(fd < 0)
        return;
    dup2(fd, 1);
    dup2(fd, 2);
    if(fd > 2)
        close(fd);
}

void trace_init(const char* who, int to_console)
{
    g_who = who;
    g_console = to_console;
}

/* Each line is appended on its own, without waiting for the disk: the
   audio thread traces too, and a flush can last longer than a grain. The
   service also copies each line to the kernel log, which a capture keeps
   even if the console crashes. Failures (missing directory, full disk) are
   ignored: tracing must never break the app. */
void trace(const char* fmt, ...)
{
    char line[512];
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    int n = snprintf(line, sizeof(line), "%lld.%03ld %s: ", (long long)ts.tv_sec,
                     ts.tv_nsec / 1000000, g_who);
    if(n < 0 || n >= (int)sizeof(line))
        return;
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof(line) - n - 1, fmt, ap);
    va_end(ap);
    if(m < 0)
        return;
    n += m;
    if(n > (int)sizeof(line) - 2)
        n = sizeof(line) - 2;
    line[n++] = '\n';
    if(g_console)
    {
        /* write() on stderr: on the console, lines written through stdio
           never reached the kernel log. */
        ssize_t unused = write(2, line, n);
        (void)unused;
    }
    int fd = open(BS_LOG, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if(fd < 0)
        return;
    if(lseek(fd, 0, SEEK_END) > TRACE_MAX)
    {
        close(fd);
        rename(BS_LOG, BS_LOG ".old");
        fd = open(BS_LOG, O_WRONLY | O_CREAT | O_APPEND, 0666);
        if(fd < 0)
            return;
    }
    ssize_t unused = write(fd, line, n);
    (void)unused;
    close(fd);
}
