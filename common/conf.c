#include "conf.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "file.h"

#define CONF_MAX 4096

int conf_get_int(const char* path, const char* key, int fallback, int min, int max)
{
    int fd = open(path, O_RDONLY);
    if(fd < 0)
        return fallback;
    char buf[CONF_MAX + 1];
    size_t n = file_pread(fd, buf, CONF_MAX, 0);
    close(fd);
    if(!n)
        return fallback;
    buf[n] = 0;
    size_t klen = strlen(key);
    for(char* line = buf; line && *line;)
    {
        char* next = strchr(line, '\n');
        if(next)
            *next++ = 0;
        if(!strncmp(line, key, klen) && line[klen] == '=')
        {
            char* end;
            long v = strtol(line + klen + 1, &end, 10);
            if(end != line + klen + 1 && (*end == 0 || *end == '\r') && v >= min && v <= max)
                return (int)v;
            return fallback;
        }
        line = next;
    }
    return fallback;
}

int conf_write_ints(const char* path, const char* const* keys, const int* values, int count)
{
    char buf[CONF_MAX];
    size_t len = 0;
    for(int i = 0; i < count; i++)
    {
        int n = snprintf(buf + len, sizeof(buf) - len, "%s=%d\n", keys[i], values[i]);
        if(n < 0 || (size_t)n >= sizeof(buf) - len)
            return -1;
        len += (size_t)n;
    }
    return file_replace(path, buf, len, 0666);
}
