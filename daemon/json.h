#ifndef BACKSOUND_JSON_H
#define BACKSOUND_JSON_H

#include <stddef.h>

/* JSON built into a growing buffer, for the remote control page. After an
   allocation failure the buffer stops growing and failed is set; p is
   freed by the caller. */
struct jbuf
{
    char* p;
    size_t n;
    size_t cap;
    int failed;
};

void jb_put(struct jbuf* b, const char* s, size_t n);
void jb_raw(struct jbuf* b, const char* s);
void jb_fmt(struct jbuf* b, const char* fmt, ...) __attribute__((format(printf, 2, 3)));

/* A JSON string: quotes, backslashes and control characters escaped, and
   "<" too, so that the string may sit in a page's script without ending
   it; UTF-8 passes as it is. */
void jb_str(struct jbuf* b, const char* s);

#endif
