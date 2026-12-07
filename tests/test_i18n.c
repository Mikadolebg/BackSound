/* common/i18n.c over small tables (tests/fake_i18n_data.c): a text in its
   language, in English where the language lacks it, the key itself when
   English lacks it too; the console's language numbers both ways; the
   language in use, kept within the table.

   usage: test_i18n */
#include <string.h>

#include "check.h"
#include "i18n.h"

#define FR 1
#define AR 2

static int text_is(int lang, const char* key, const char* want)
{
    return !strcmp(i18n_text(lang, key), want);
}

int main(void)
{
    CHECK(text_is(FR, "a.one", "Un"));
    CHECK(text_is(FR, "b.three", "Trois")); /* the last key */
    CHECK(text_is(FR, "a.two", "Two %d"));  /* lacking: English */
    CHECK(text_is(0, "a.one", "One"));
    CHECK(text_is(FR, "c.none", "c.none")); /* unknown: the key */
    CHECK(text_is(FR, "", ""));
    CHECK(text_is(99, "a.one", "One"));     /* no such language: English */
    CHECK(text_is(-1, "a.one", "One"));

    /* Every number a language serves leads to it; the others to English. */
    CHECK_EQ_INT(i18n_from_sony(1), 0);
    CHECK_EQ_INT(i18n_from_sony(18), 0);
    CHECK_EQ_INT(i18n_from_sony(2), FR);
    CHECK_EQ_INT(i18n_from_sony(22), FR);
    CHECK_EQ_INT(i18n_from_sony(21), AR);
    CHECK_EQ_INT(i18n_from_sony(0), 0); /* Japanese, not in this table */
    CHECK_EQ_INT(i18n_from_sony(-1), 0);
    CHECK_EQ_INT(i18n_sony(FR), 2);
    CHECK_EQ_INT(i18n_sony(AR), 21);
    CHECK_EQ_INT(i18n_sony(7), 1);

    CHECK_EQ_INT(i18n_in_use(), 0);
    i18n_use(AR);
    CHECK_EQ_INT(i18n_in_use(), AR);
    CHECK(!strcmp(T("a.two"), "\xd8\xa7\xd8\xab\xd9\x86\xd8\xa7\xd9\x86 %d"));
    i18n_use(FR);
    CHECK(!strcmp(T("a.two"), "Two %d"));
    i18n_use(3);
    CHECK_EQ_INT(i18n_in_use(), 0);
    i18n_use(-2);
    CHECK_EQ_INT(i18n_in_use(), 0);
    return check_report("test_i18n");
}
