/* app/text.c: Arabic letters joined (initial, medial, final, isolated,
   lam-alef), the order of a line (Arabic right to left, numbers and Latin
   words left to right inside it, Arabic inside a Latin line), brackets
   turned, marks kept after their letter, and Latin, Chinese and Japanese
   left as they are.

   usage: test_text */
#include <stdarg.h>
#include <string.h>

#include "check.h"
#include "text.h"

/* text_visual(utf8) == the n code points that follow. */
static int visual_is(const char* utf8, size_t n, ...)
{
    uint32_t line[TEXT_MAX];
    size_t len = text_visual(line, text_decode(utf8, line, TEXT_MAX));
    va_list ap;
    va_start(ap, n);
    int same = len == n;
    for(size_t i = 0; i < n; i++)
    {
        uint32_t want = va_arg(ap, uint32_t);
        if(same && line[i] != want)
            same = 0;
    }
    va_end(ap);
    if(!same)
    {
        fprintf(stderr, "visual of \"%s\":", utf8);
        for(size_t i = 0; i < len; i++)
            fprintf(stderr, " %04X", (unsigned)line[i]);
        fprintf(stderr, "\n");
    }
    return same;
}

static int unchanged(const char* utf8)
{
    uint32_t in[TEXT_MAX], line[TEXT_MAX];
    size_t n = text_decode(utf8, in, TEXT_MAX);
    memcpy(line, in, n * sizeof(*in));
    return text_visual(line, n) == n && !memcmp(in, line, n * sizeof(*in));
}

static int rtl(const char* utf8)
{
    uint32_t line[TEXT_MAX];
    return text_rtl(line, text_decode(utf8, line, TEXT_MAX));
}

int main(void)
{
    /* Left to right text is left alone. */
    CHECK(unchanged("Volume 70% \xe2\x80\x94 Repeat: folder (on)"));
    CHECK(unchanged("\xe6\xa3\xae\xe3\x81\xae\xe9\x9b\xa8\xe9\x9f\xb3 12"));         /* 森の雨音 12 */
    CHECK(unchanged("\xd0\x93\xd1\x80\xd0\xbe\xd0\xbc\xd0\xba\xd0\xbe\xd1\x81\xd1\x82\xd1\x8c 5%")); /* Громкость 5% */
    CHECK(unchanged(""));

    /* بيت: initial beh, medial yeh, final teh, drawn from the right. */
    CHECK(visual_is("\xd8\xa8\xd9\x8a\xd8\xaa", 3, 0xfe96u, 0xfef4u, 0xfe91u));
    /* سلام: lam and alef join into one final ligature; meem follows an
       alef, which never joins forwards: isolated. */
    CHECK(visual_is("\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85", 3, 0xfee1u, 0xfefcu, 0xfeb3u));
    /* لا alone: the isolated ligature. */
    CHECK(visual_is("\xd9\x84\xd8\xa7", 1, 0xfefbu));
    /* A hamza never joins: ماء, final alef after meem, then isolated hamza. */
    CHECK(visual_is("\xd9\x85\xd8\xa7\xd8\xa1", 3, 0xfe80u, 0xfe8eu, 0xfee3u));

    /* الصوت 70%: digits after Arabic read left to right, the sign on
       their left, as browsers show it. */
    CHECK(visual_is("\xd8\xa7\xd9\x84\xd8\xb5\xd9\x88\xd8\xaa 70%", 9, (uint32_t)'%', (uint32_t)'7', (uint32_t)'0',
                    (uint32_t)' ', 0xfe95u, 0xfeeeu, 0xfebcu, 0xfedfu, 0xfe8du));
    /* افتح https://192.168.1.20:8080: the address whole, on the left. */
    CHECK(visual_is("\xd8\xa7\xd9\x81\xd8\xaa\xd8\xad https://192.168.1.20:8080", 30, (uint32_t)'h', (uint32_t)'t',
                    (uint32_t)'t', (uint32_t)'p', (uint32_t)'s', (uint32_t)':', (uint32_t)'/', (uint32_t)'/',
                    (uint32_t)'1', (uint32_t)'9', (uint32_t)'2', (uint32_t)'.', (uint32_t)'1', (uint32_t)'6',
                    (uint32_t)'8', (uint32_t)'.', (uint32_t)'1', (uint32_t)'.', (uint32_t)'2', (uint32_t)'0',
                    (uint32_t)':', (uint32_t)'8', (uint32_t)'0', (uint32_t)'8', (uint32_t)'0', (uint32_t)' ',
                    0xfea2u, 0xfe98u, 0xfed3u, 0xfe8du));
    /* An Arabic word in a Latin line: the line stays left to right. */
    CHECK(visual_is("A \xd8\xb3\xd9\x84\xd8\xa7\xd9\x85 B", 7, (uint32_t)'A', (uint32_t)' ', 0xfee1u, 0xfefcu, 0xfeb3u,
                    (uint32_t)' ', (uint32_t)'B'));
    /* (سلام): brackets face the right way once turned around. */
    CHECK(visual_is("(\xd8\xb3\xd9\x84\xd8\xa7\xd9\x85)", 5, (uint32_t)'(', 0xfee1u, 0xfefcu, 0xfeb3u, (uint32_t)')'));
    /* بَ: the vowel stays after its letter, drawn over it. */
    CHECK(visual_is("\xd8\xa8\xd9\x8e", 2, 0xfe8fu, 0x064eu));
    /* إلى ‎/data: a left-to-right mark keeps the slash with its path,
       and is not drawn. */
    CHECK(visual_is("\xd8\xa5\xd9\x84\xd9\x89 \xe2\x80\x8e/data", 9, (uint32_t)'/', (uint32_t)'d', (uint32_t)'a',
                    (uint32_t)'t', (uint32_t)'a', (uint32_t)' ', 0xfef0u, 0xfedfu, 0xfe87u));
    CHECK(visual_is("a\xe2\x80\x8e" "b\xef\xbb\xbf", 2, (uint32_t)'a', (uint32_t)'b'));
    /* A space ending an Arabic line stays at its end. */
    CHECK(visual_is("\xd9\x84\xd8\xa7 ", 2, (uint32_t)' ', 0xfefbu));

    /* The direction of a line: that of its first letter. */
    CHECK_EQ_INT(rtl("70% \xd8\xb3\xd9\x84\xd8\xa7\xd9\x85"), 1);
    CHECK_EQ_INT(rtl("BackSound \xd8\xb3\xd9\x84\xd8\xa7\xd9\x85"), 0);
    CHECK_EQ_INT(rtl("2024"), 0);

    /* Decoding: a bad byte is one replacement character; the count is
       bounded. */
    uint32_t cps[4];
    CHECK_EQ_INT(text_decode("a\xff" "b", cps, 4), 3);
    CHECK_EQ_INT(cps[1], 0xfffd);
    CHECK_EQ_INT(text_decode("abcdef", cps, 4), 4);
    return check_report("test_text");
}
