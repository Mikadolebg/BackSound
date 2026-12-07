#include "tags.h"

#include <string.h>

#include "utf8.h"

/* Text being written into a fixed buffer, always NUL-terminated; a code
   point that does not fit ends it. */
struct text_out
{
    char* s;
    size_t cap;
    size_t n;
    int full;
};

static void out_cp(struct text_out* o, uint32_t cp)
{
    char tmp[4];
    size_t k = utf8_encode(cp, tmp);
    if(o->full || o->n + k >= o->cap)
    {
        o->full = 1;
        return;
    }
    memcpy(o->s + o->n, tmp, k);
    o->n += k;
    o->s[o->n] = 0;
}

static void out_trim(struct text_out* o)
{
    while(o->n > 0 && (o->s[o->n - 1] == ' ' || o->s[o->n - 1] == '\t'))
        o->s[--o->n] = 0;
}

static void decode_latin1(const uint8_t* d, size_t n, struct text_out* o)
{
    for(size_t i = 0; i < n && d[i]; i++)
        out_cp(o, d[i]);
}

static void decode_utf16(const uint8_t* d, size_t n, int big_endian, struct text_out* o)
{
    for(size_t i = 0; i + 1 < n; i += 2)
    {
        uint32_t u = big_endian ? (uint32_t)d[i] << 8 | d[i + 1] : (uint32_t)d[i + 1] << 8 | d[i];
        if(u == 0)
            break;
        if(u >= 0xd800 && u < 0xdc00 && i + 3 < n)
        {
            uint32_t lo = big_endian ? (uint32_t)d[i + 2] << 8 | d[i + 3] : (uint32_t)d[i + 3] << 8 | d[i + 2];
            if(lo >= 0xdc00 && lo < 0xe000)
            {
                out_cp(o, 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00));
                i += 2;
                continue;
            }
        }
        out_cp(o, (u >= 0xd800 && u < 0xe000) ? UTF8_REPLACEMENT : u);
    }
}

static void decode_utf8(const uint8_t* d, size_t n, struct text_out* o)
{
    size_t i = 0;
    while(i < n && d[i])
    {
        uint32_t cp;
        i += utf8_decode(d + i, n - i, &cp);
        out_cp(o, cp);
    }
}

/* 1 when the n bytes before a NUL are all valid UTF-8 (a replacement
   character counts only when written as such). */
static int valid_utf8(const uint8_t* d, size_t n)
{
    size_t i = 0;
    while(i < n && d[i])
    {
        uint32_t cp;
        size_t k = utf8_decode(d + i, n - i, &cp);
        if(cp == UTF8_REPLACEMENT && !(k == 3 && !memcmp(d + i, "\xef\xbf\xbd", 3)))
            return 0;
        i += k;
    }
    return 1;
}

void tags_text(char* dst, const uint8_t* text, size_t n, enum tags_encoding enc)
{
    struct text_out o = {dst, AUDIO_TEXT_MAX, 0, 0};
    dst[0] = 0;
    if(enc == TAGS_GUESS)
        enc = valid_utf8(text, n) ? TAGS_UTF8 : TAGS_LATIN1;
    if(enc == TAGS_LATIN1)
        decode_latin1(text, n, &o);
    else if(enc == TAGS_UTF8)
        decode_utf8(text, n, &o);
    else
        decode_utf16(text, n, enc == TAGS_UTF16BE, &o);
    out_trim(&o);
}
