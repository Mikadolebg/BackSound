#ifndef BACKSOUND_UTF8_H
#define BACKSOUND_UTF8_H

#include <stddef.h>
#include <stdint.h>

#define UTF8_REPLACEMENT 0xfffdu

/* Decodes the code point at s (len bytes available) into *cp and returns
   the bytes it used, at least 1. Malformed, overlong or truncated
   sequences and surrogates give U+FFFD and consume one byte. */
static inline size_t utf8_decode(const unsigned char* s, size_t len, uint32_t* cp)
{
    unsigned c = s[0];
    size_t n;
    uint32_t v, min;
    if(c < 0x80)
    {
        *cp = c;
        return 1;
    }
    if((c & 0xe0) == 0xc0)
        n = 2, v = c & 0x1f, min = 0x80;
    else if((c & 0xf0) == 0xe0)
        n = 3, v = c & 0x0f, min = 0x800;
    else if((c & 0xf8) == 0xf0)
        n = 4, v = c & 0x07, min = 0x10000;
    else
    {
        *cp = UTF8_REPLACEMENT;
        return 1;
    }
    if(n > len)
    {
        *cp = UTF8_REPLACEMENT;
        return 1;
    }
    for(size_t i = 1; i < n; i++)
    {
        if((s[i] & 0xc0) != 0x80)
        {
            *cp = UTF8_REPLACEMENT;
            return 1;
        }
        v = (v << 6) | (s[i] & 0x3f);
    }
    if(v < min || v > 0x10ffff || (v >= 0xd800 && v < 0xe000))
    {
        *cp = UTF8_REPLACEMENT;
        return 1;
    }
    *cp = v;
    return n;
}

/* Writes cp as UTF-8 into out (room for 4 bytes) and returns its length. */
static inline size_t utf8_encode(uint32_t cp, char* out)
{
    if(cp > 0x10ffff || (cp >= 0xd800 && cp < 0xe000))
        cp = UTF8_REPLACEMENT;
    if(cp < 0x80)
    {
        out[0] = (char)cp;
        return 1;
    }
    if(cp < 0x800)
    {
        out[0] = (char)(0xc0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3f));
        return 2;
    }
    if(cp < 0x10000)
    {
        out[0] = (char)(0xe0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
        out[2] = (char)(0x80 | (cp & 0x3f));
        return 3;
    }
    out[0] = (char)(0xf0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
    out[3] = (char)(0x80 | (cp & 0x3f));
    return 4;
}

#endif
