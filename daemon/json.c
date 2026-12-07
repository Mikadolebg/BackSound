#include "json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void jb_put(struct jbuf* b, const char* s, size_t n)
{
    if(b->failed)
        return;
    if(b->n + n + 1 > b->cap)
    {
        size_t cap = b->cap ? b->cap : 1024;
        while(b->n + n + 1 > cap)
            cap *= 2;
        char* p = realloc(b->p, cap);
        if(!p)
        {
            b->failed = 1;
            return;
        }
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

void jb_raw(struct jbuf* b, const char* s)
{
    jb_put(b, s, strlen(s));
}

void jb_fmt(struct jbuf* b, const char* fmt, ...)
{
    char tmp[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if(n > 0)
        jb_put(b, tmp, (size_t)n < sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1);
}

void jb_str(struct jbuf* b, const char* s)
{
    jb_put(b, "\"", 1);
    for(const unsigned char* c = (const unsigned char*)s; *c; c++)
    {
        if(*c == '<')
            jb_put(b, "\\u003c", 6);
        else if(*c == '"' || *c == '\\')
        {
            char e[2] = {'\\', (char)*c};
            jb_put(b, e, 2);
        }
        else if(*c < 0x20)
            jb_fmt(b, "\\u%04x", *c);
        else
            jb_put(b, (const char*)c, 1);
    }
    jb_put(b, "\"", 1);
}
