/* The tables tools/i18n.py made from i18n/: keys sorted (they are
   searched in halves), English first and whole, each language named once
   with numbers of its own, and every text taking the same printf
   arguments as English's (a text that did not would read the wrong ones).

   usage: test_i18n_data */
#include <string.h>

#include "check.h"
#include "i18n.h"

/* The conversions of a printf format, one letter each ("%08X" gives "X");
   -1 on a % that starts none. */
static int conversions(const char* s, char* out, size_t len)
{
    size_t n = 0;
    for(; *s; s++)
    {
        if(*s != '%')
            continue;
        s++;
        if(*s == '%')
            continue;
        while(*s && strchr("-+ #0123456789.hlzjtL", *s))
            s++;
        if(!*s || !strchr("diouxXcsfeEgGp", *s) || n + 1 >= len)
            return -1;
        out[n++] = *s;
    }
    out[n] = 0;
    return 0;
}

int main(void)
{
    CHECK(i18n_key_count > 0);
    for(size_t k = 1; k < i18n_key_count; k++)
        CHECK(strcmp(i18n_keys[k - 1], i18n_keys[k]) < 0);
    CHECK(i18n_lang_count >= 2);
    CHECK(!strcmp(i18n_langs[0].code, "en"));
    for(size_t l = 0; l < i18n_lang_count; l++)
    {
        const struct i18n_lang* lang = &i18n_langs[l];
        for(size_t m = 0; m < l; m++)
            CHECK(strcmp(lang->code, i18n_langs[m].code) != 0);
        CHECK(lang->sony[0] >= 0);
        for(int s = 0; s < I18N_SONY_MAX && lang->sony[s] >= 0; s++)
            CHECK_EQ_INT(i18n_from_sony(lang->sony[s]), l);
        for(size_t k = 0; k < i18n_key_count; k++)
        {
            char want[16], got[16];
            const char* english = i18n_langs[0].texts[k];
            CHECK(english != NULL);
            if(!english || !lang->texts[k])
                continue;
            CHECK_EQ_INT(conversions(english, want, sizeof(want)), 0);
            if(conversions(lang->texts[k], got, sizeof(got)) != 0 || strcmp(want, got) != 0)
            {
                fprintf(stderr, "%s: %s: \"%s\" against \"%s\"\n", lang->code, i18n_keys[k], lang->texts[k], english);
                CHECK(0);
            }
        }
    }
    return check_report("test_i18n_data");
}
