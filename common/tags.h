#ifndef BACKSOUND_TAGS_H
#define BACKSOUND_TAGS_H

#include <stddef.h>
#include <stdint.h>

/* A file's titles, whatever its format: ID3, Vorbis comments, MP4 atoms or
   RIFF INFO. UTF-8, each one empty when absent. */

#define AUDIO_TEXT_MAX 256

struct audio_tags
{
    char title[AUDIO_TEXT_MAX];
    char artist[AUDIO_TEXT_MAX];
    char album[AUDIO_TEXT_MAX];
};

enum tags_encoding
{
    TAGS_LATIN1,
    TAGS_UTF16LE,
    TAGS_UTF16BE,
    TAGS_UTF8,  /* bad sequences become U+FFFD */
    TAGS_GUESS, /* UTF-8 when it all is, else Latin-1 (RIFF INFO) */
};

/* Writes the text of n bytes (it ends at a NUL) into dst, AUDIO_TEXT_MAX
   bytes, as UTF-8 without its trailing spaces. A character that does not
   fit ends it. */
void tags_text(char* dst, const uint8_t* text, size_t n, enum tags_encoding enc);

#endif
