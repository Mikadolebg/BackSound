/* Tables in the shape tools/i18n.py writes them: three keys, English, a
   French that lacks one, an Arabic. */
#include <stddef.h>

#include "i18n.h"

const size_t i18n_key_count = 3;
const char* const i18n_keys[] = {"a.one", "a.two", "b.three"};

static const char* const texts_en[] = {"One", "Two %d", "Three"};
static const char* const texts_fr[] = {"Un", NULL, "Trois"};
static const char* const texts_ar[] = {"\xd9\x88\xd8\xa7\xd8\xad\xd8\xaf", "\xd8\xa7\xd8\xab\xd9\x86\xd8\xa7\xd9\x86 %d",
                                       "\xd8\xab\xd9\x84\xd8\xa7\xd8\xab\xd8\xa9"};

const struct i18n_lang i18n_langs[] = {
    {"en", "English", 0, {1, 18, -1, -1}, texts_en},
    {"fr", "Fran\xc3\xa7" "ais", 0, {2, 22, -1, -1}, texts_fr},
    {"ar", "\xd8\xa7\xd9\x84\xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a\xd8\xa9", 1, {21, -1, -1, -1}, texts_ar},
};
const size_t i18n_lang_count = 3;
