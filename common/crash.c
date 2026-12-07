#include "crash.h"

#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

#include "paths.h"

/* The PS4 kernel is FreeBSD 9. The OpenOrbis signal.h gives struct
   sigaction its FreeBSD layout, but SA_SIGINFO, SA_ONSTACK, SA_RESETHAND,
   SIGBUS, SIGSYS and stack_t their Linux values or layout: the FreeBSD
   definitions are written here, and <signal.h> is not included. si_addr
   is at 24 in siginfo_t (freebsd-headers, sys/signal.h). The ucontext_t
   of the PS4 does not follow FreeBSD 9 (the stack pointer reads zero
   where FreeBSD keeps it), so its first words are written raw:
   the registers are recognised by their values, and the system's own
   report, made when the handler returns, gives them by name. */
struct fbsd_sigaction
{
    void (*handler)(int, void*, void*);
    int flags;
    uint32_t mask[4];
};

struct fbsd_stack
{
    void* sp;
    size_t size;
    int flags;
};

int sigaction(int sig, const void* act, void* old);
int sigaltstack(const void* ss, void* old);

#define FBSD_SA_ONSTACK   0x0001
#define FBSD_SA_RESETHAND 0x0004
#define FBSD_SA_SIGINFO   0x0040
#define SIGINFO_ADDR      24
#define CONTEXT_WORDS     48 /* the signal mask and every register slot */
#define WORDS_PER_LINE    8
#define ALT_STACK_SIZE    (64 * 1024)

static const int kFatal[] = {4 /* SIGILL */, 6 /* SIGABRT */, 8 /* SIGFPE */, 10 /* SIGBUS */,
                             11 /* SIGSEGV */, 12 /* SIGSYS */};

static const char* g_who = "?";
static char g_alt_stack[ALT_STACK_SIZE];

/* Formatting without stdio: the handler may run in a broken process. */
struct line
{
    char buf[512];
    size_t n;
};

static void put_str(struct line* l, const char* s)
{
    while(*s && l->n < sizeof(l->buf) - 1)
        l->buf[l->n++] = *s++;
}

static void put_hex(struct line* l, uint64_t v)
{
    char tmp[19] = "0x";
    for(int i = 0; i < 16; i++)
        tmp[2 + i] = "0123456789abcdef"[(v >> (60 - 4 * i)) & 15];
    tmp[18] = 0;
    put_str(l, tmp);
}

static void put_dec(struct line* l, int v)
{
    char tmp[12];
    int i = 11;
    tmp[i] = 0;
    unsigned u = v < 0 ? (unsigned)-v : (unsigned)v;
    do
        tmp[--i] = (char)('0' + u % 10);
    while((u /= 10) && i > 1);
    if(v < 0)
        tmp[--i] = '-';
    put_str(l, tmp + i);
}

static void emit(struct line* l)
{
    l->buf[l->n++] = '\n';
    int fd = open(BS_LOG, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if(fd >= 0)
    {
        ssize_t unused = write(fd, l->buf, l->n);
        (void)unused;
        close(fd);
    }
    ssize_t unused = write(2, l->buf, l->n);
    (void)unused;
    l->n = 0;
}

static void on_fatal(int sig, void* info, void* uctx)
{
    /* Only memory the kernel gave the handler is read: the signal
       information and the saved context. */
    const uint64_t* uc = uctx;
    struct line l = {.n = 0};
    put_str(&l, g_who);
    put_str(&l, ": crash: signal ");
    put_dec(&l, sig);
    put_str(&l, " addr ");
    put_hex(&l, *(const uint64_t*)((const uint8_t*)info + SIGINFO_ADDR));
    put_str(&l, " crash_report_install ");
    put_hex(&l, (uint64_t)(uintptr_t)&crash_report_install);
    emit(&l);
    for(int i = 0; i < CONTEXT_WORDS; i += WORDS_PER_LINE)
    {
        put_str(&l, g_who);
        put_str(&l, ": crash: context +");
        put_dec(&l, i * 8);
        for(int k = 0; k < WORDS_PER_LINE; k++)
        {
            put_str(&l, " ");
            put_hex(&l, uc[i + k]);
        }
        emit(&l);
    }
    /* SA_RESETHAND restored the default action: returning runs the
       faulting instruction again, which now ends the process with the
       system's report (registers by name, last branch, libraries). */
}

void crash_report_install(const char* who)
{
    g_who = who;
    struct fbsd_stack ss = {g_alt_stack, sizeof(g_alt_stack), 0};
    int onstack = sigaltstack(&ss, NULL) == 0 ? FBSD_SA_ONSTACK : 0;
    struct fbsd_sigaction act = {on_fatal, FBSD_SA_SIGINFO | FBSD_SA_RESETHAND | onstack, {0, 0, 0, 0}};
    for(size_t i = 0; i < sizeof(kFatal) / sizeof(kFatal[0]); i++)
        sigaction(kFatal[i], &act, NULL);
}
