#ifndef BACKSOUND_TEST_HELPERS_H
#define BACKSOUND_TEST_HELPERS_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "file.h"
#include "i18n.h"

/* What several tests share, besides check.h. */

/* Copies the file at src to dst. */
static inline void copy_file(const char* src, const char* dst)
{
    FILE* a = fopen(src, "rb");
    FILE* b = fopen(dst, "wb");
    char buf[8192];
    size_t n;
    while(a && b && (n = fread(buf, 1, sizeof(buf), a)) > 0)
        fwrite(buf, 1, n, b);
    if(a)
        fclose(a);
    if(b)
        fclose(b);
}

/* The index in i18n_langs of the language code, or -1. */
static inline int find_language(const char* code)
{
    for(size_t l = 0; l < i18n_lang_count; l++)
        if(!strcmp(i18n_langs[l].code, code))
            return (int)l;
    return -1;
}

/* The length of the whole Ogg page at p (n bytes there), and its position
   in *granule; 0 when no whole page starts there. */
static inline uint32_t ogg_page_at(const uint8_t* p, uint32_t n, int64_t* granule)
{
    if(n < 27 || memcmp(p, "OggS", 4) || n < 27u + p[26])
        return 0;
    uint32_t len = 27u + p[26];
    for(unsigned i = 0; i < p[26]; i++)
        len += p[27 + i];
    if(len > n)
        return 0;
    *granule = (int64_t)le64(p + 6);
    return len;
}

#endif
