#ifndef BACKSOUND_I18N_H
#define BACKSOUND_I18N_H

#include <stddef.h>

/* The languages of the app and of the remote control page. Texts are
   written by key in i18n/<code>.json and turned into tables at build time
   by tools/i18n.py; English is the reference, and a key a language lacks
   shows in English. */

#define I18N_SONY_MAX 4

struct i18n_lang
{
    const char* code;   /* "fr", "zh-Hans" */
    const char* name;   /* in the language itself */
    int rtl;            /* written right to left */
    int sony[I18N_SONY_MAX]; /* the console's language numbers it serves, -1 after */
    const char* const* texts; /* by key index; NULL where it lacks one */
};

extern const struct i18n_lang i18n_langs[]; /* English first */
extern const size_t i18n_lang_count;
extern const char* const i18n_keys[]; /* sorted */
extern const size_t i18n_key_count;

/* The text of key in language lang (an index of i18n_langs): its own,
   else English's, else the key itself (a key English lacks stops the
   build). */
const char* i18n_text(int lang, const char* key);

/* The language serving one of the console's language numbers
   (sceSystemServiceParamGetInt), English when none does. */
int i18n_from_sony(int sony);

/* The console's number for language lang: how the app and the service
   name it to each other and in their settings files, which outlive a
   change in the order of i18n_langs. */
int i18n_sony(int lang);

/* The language T() and the service's page use; any thread. */
void i18n_use(int lang);
int i18n_in_use(void);

#define T(key) i18n_text(i18n_in_use(), key)

#endif
