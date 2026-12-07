#ifndef BACKSOUND_CONF_H
#define BACKSOUND_CONF_H

/* Small "key=value" files (one per line) for the settings kept between
   launches. */

/* Value of key in path, or fallback when the file or the key is missing or
   the value is not a number in [min, max]. */
int conf_get_int(const char* path, const char* key, int fallback, int min, int max);

/* Rewrites path with the given keys and values (count pairs). Written to a
   temporary file then renamed: a power cut leaves the old or the new file,
   never half of one. 0 or -1. */
int conf_write_ints(const char* path, const char* const* keys, const int* values, int count);

#endif
