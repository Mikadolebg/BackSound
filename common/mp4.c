#include "mp4.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#include "file.h"

#define MAX_BOXES   512  /* children of a box looked at */
#define TEXT_MAX    1024 /* of a title atom */
#define TYPE_LC     2    /* AAC low complexity, the object type */
#define MAX_RUNS    (1u << 20) /* stsc entries: each seek may walk them all */
#define MAX_SKIPPED 4096 /* unusable samples in a row before the end */
#define MAX_DURATION (1ull << 40) /* mdhd units, so that x 1000 cannot overflow */
#define SIZES_BLOCK 256  /* stsz entries read at a time */

struct box
{
    char type[4];
    uint64_t body; /* past the header */
    uint64_t end;
};

/* The box at at, which must end by limit: 1, or 0 when there is none or
   it is malformed. */
static int read_box(int fd, uint64_t at, uint64_t limit, struct box* b)
{
    uint8_t h[16];
    if(at + 8 > limit || file_pread(fd, h, 8, at) != 8)
        return 0;
    uint64_t size = be32(h), header = 8;
    if(size == 1)
    {
        if(at + 16 > limit || file_pread(fd, h + 8, 8, at + 8) != 8)
            return 0;
        size = be64(h + 8);
        header = 16;
    }
    else if(size == 0)
        size = limit - at;
    if(size < header || size > limit - at)
        return 0;
    memcpy(b->type, h + 4, 4);
    b->body = at + header;
    b->end = at + size;
    return 1;
}

/* The first child of the given type in [start, end). */
static int find_box(int fd, uint64_t start, uint64_t end, const char* type, struct box* out)
{
    struct box b;
    for(int i = 0; i < MAX_BOXES && read_box(fd, start, end, &b); i++, start = b.end)
        if(!memcmp(b.type, type, 4))
        {
            *out = b;
            return 1;
        }
    return 0;
}

/* Follows a path of boxes ("mdia", "minf", "stbl"...) from a parent's body. */
static int find_path(int fd, const struct box* parent, const char* const* path, size_t n, struct box* out)
{
    struct box b = *parent;
    for(size_t i = 0; i < n; i++)
        if(!find_box(fd, b.body, b.end, path[i], &b))
            return 0;
    *out = b;
    return 1;
}

/* A descriptor's length: up to four bytes of seven bits. */
static size_t desc_len(const uint8_t* d, size_t n, size_t* pos)
{
    size_t len = 0;
    for(int i = 0; i < 4 && *pos < n; i++)
    {
        uint8_t c = d[(*pos)++];
        len = len << 7 | (c & 0x7f);
        if(!(c & 0x80))
            break;
    }
    return len;
}

/* The AudioSpecificConfig in an esds box's descriptors (d, n bytes past
   its version): object type, rate and channels. */
static int parse_esds(const uint8_t* d, size_t n, struct mp4_info* m)
{
    size_t pos = 0;
    if(pos >= n || d[pos++] != 0x03)
        return -1;
    desc_len(d, n, &pos);
    if(pos + 3 > n)
        return -1;
    uint8_t flags = d[pos + 2];
    pos += 3;
    if(flags & 0x80)
        pos += 2;
    if(flags & 0x40)
        pos += pos < n ? 1u + d[pos] : 0;
    if(flags & 0x20)
        pos += 2;
    if(pos >= n || d[pos++] != 0x04)
        return -1;
    desc_len(d, n, &pos);
    /* MPEG-4 audio, then stream type, buffer size and bit rates. */
    if(pos >= n || d[pos] != 0x40)
        return -1;
    pos += 13;
    if(pos >= n || d[pos++] != 0x05)
        return -1;
    size_t len = desc_len(d, n, &pos);
    if(len < 2 || pos + 2 > n)
        return -1;
    unsigned type = d[pos] >> 3, index = (d[pos] & 7) << 1 | d[pos + 1] >> 7, channels = d[pos + 1] >> 3 & 15;
    if(type != TYPE_LC || !adts_rate(index) || channels < 1 || channels > 2)
        return -1;
    m->rate_index = (uint8_t)index;
    m->channels = (uint8_t)channels;
    m->sample_rate = adts_rate(index);
    return 0;
}

/* stsd's first entry, an mp4a sample entry, and its esds. */
static int parse_stsd(int fd, const struct box* stsd, struct mp4_info* m)
{
    struct box entry, esds;
    uint8_t v[2];
    if(!read_box(fd, stsd->body + 8, stsd->end, &entry) || memcmp(entry.type, "mp4a", 4) ||
       file_pread(fd, v, 2, entry.body + 8) != 2)
        return -1;
    /* Sample entry of version 0, 1 or 2 (QuickTime): 28, 44 or 64 bytes
       before its children. */
    uint16_t version = (uint16_t)(v[0] << 8 | v[1]);
    uint64_t children = entry.body + 28 + (version == 1 ? 16 : version == 2 ? 36 : 0);
    uint8_t d[256];
    if(version > 2 || !find_box(fd, children, entry.end, "esds", &esds) || esds.end - esds.body < 4)
        return -1;
    size_t n = esds.end - esds.body - 4 < sizeof(d) ? (size_t)(esds.end - esds.body - 4) : sizeof(d);
    return file_pread(fd, d, n, esds.body + 4) == n ? parse_esds(d, n, m) : -1;
}

/* The sample tables: where their entries are, checked to be in the file. */
static int parse_tables(int fd, const struct box* stbl, uint64_t size, struct mp4_info* m)
{
    struct box b;
    uint8_t h[12];
    if(!find_box(fd, stbl->body, stbl->end, "stsz", &b) || file_pread(fd, h, 12, b.body) != 12)
        return -1;
    m->constant_size = be32(h + 4);
    m->samples = be32(h + 8);
    m->stsz = b.body + 12;
    /* Samples of one size must fit a frame, and all of them the file. */
    if(!m->samples || (!m->constant_size && m->stsz + 4ull * m->samples > b.end) ||
       m->constant_size > MP4_MAX_SAMPLE || (uint64_t)m->constant_size * m->samples > size)
        return -1;
    m->co64 = !find_box(fd, stbl->body, stbl->end, "stco", &b);
    if(m->co64 && !find_box(fd, stbl->body, stbl->end, "co64", &b))
        return -1;
    if(file_pread(fd, h, 8, b.body) != 8)
        return -1;
    m->chunks = be32(h + 4);
    m->stco = b.body + 8;
    if(!m->chunks || m->stco + (m->co64 ? 8ull : 4ull) * m->chunks > b.end)
        return -1;
    if(!find_box(fd, stbl->body, stbl->end, "stsc", &b) || file_pread(fd, h, 8, b.body) != 8)
        return -1;
    m->runs = be32(h + 4);
    m->stsc = b.body + 8;
    return m->runs && m->runs <= MAX_RUNS && m->stsc + 12ull * m->runs <= b.end && b.end <= size ? 0 : -1;
}

/* The first track whose handler is "soun" and whose samples are AAC-LC. */
static int parse_track(int fd, const struct box* moov, uint64_t size, struct mp4_info* m)
{
    static const char* const mdia[] = {"mdia"};
    static const char* const stbl_path[] = {"minf", "stbl"};
    struct box trak, media, hdlr, mdhd, stbl, stsd;
    uint64_t at = moov->body;
    for(int i = 0; i < MAX_BOXES && read_box(fd, at, moov->end, &trak); i++, at = trak.end)
    {
        uint8_t h[12], t[32];
        if(memcmp(trak.type, "trak", 4) || !find_path(fd, &trak, mdia, 1, &media) ||
           !find_box(fd, media.body, media.end, "hdlr", &hdlr) || file_pread(fd, h, 12, hdlr.body) != 12 ||
           memcmp(h + 8, "soun", 4))
            continue;
        if(!find_box(fd, media.body, media.end, "mdhd", &mdhd) || file_pread(fd, t, 32, mdhd.body) != 32 ||
           !find_path(fd, &media, stbl_path, 2, &stbl) || !find_box(fd, stbl.body, stbl.end, "stsd", &stsd) ||
           parse_stsd(fd, &stsd, m) != 0 || parse_tables(fd, &stbl, size, m) != 0)
            continue;
        uint64_t scale = t[0] == 1 ? be32(t + 20) : be32(t + 12), dur = t[0] == 1 ? be64(t + 24) : be32(t + 16);
        m->duration_ms = scale && dur <= MAX_DURATION ? dur * 1000 / scale
                                                       : (uint64_t)m->samples * ADTS_BLOCK_SAMPLES * 1000 / m->sample_rate;
        return 0;
    }
    return -1;
}

/* The iTunes atoms of moov/udta/meta/ilst: title, artist, album. */
static void parse_titles(int fd, const struct box* moov, struct audio_tags* t)
{
    static const char* const path[] = {"udta", "meta"};
    struct box meta, ilst, item, data;
    if(!find_path(fd, moov, path, 2, &meta))
        return;
    meta.body += 4; /* a full box */
    if(!find_box(fd, meta.body, meta.end, "ilst", &ilst))
        return;
    uint64_t at = ilst.body;
    for(int i = 0; i < MAX_BOXES && read_box(fd, at, ilst.end, &item); i++, at = item.end)
    {
        char* dst = !memcmp(item.type, "\xa9nam", 4)   ? t->title
                    : !memcmp(item.type, "\xa9" "ART", 4) ? t->artist
                    : !memcmp(item.type, "\xa9" "alb", 4) ? t->album
                                                        : NULL;
        uint8_t text[TEXT_MAX];
        if(!dst || dst[0] || !find_box(fd, item.body, item.end, "data", &data) || data.end - data.body < 8)
            continue;
        size_t n = data.end - data.body - 8 < sizeof(text) ? (size_t)(data.end - data.body - 8) : sizeof(text);
        n = file_pread(fd, text, n, data.body + 8);
        tags_text(dst, text, n, TAGS_UTF8);
    }
}

int mp4_probe_fd(int fd, struct mp4_info* m, struct audio_tags* tags)
{
    memset(m, 0, sizeof(*m));
    struct stat st;
    struct box first, moov;
    if(fstat(fd, &st) != 0)
        return -1;
    uint64_t size = (uint64_t)st.st_size;
    if(!read_box(fd, 0, size, &first) || memcmp(first.type, "ftyp", 4) || !find_box(fd, 0, size, "moov", &moov) ||
       parse_track(fd, &moov, size, m) != 0)
        return -1;
    if(tags)
    {
        memset(tags, 0, sizeof(*tags));
        parse_titles(fd, &moov, tags);
    }
    return 0;
}

static int read_u32(int fd, uint64_t at, uint32_t* v)
{
    uint8_t b[4];
    errno = 0;
    if(file_pread(fd, b, 4, at) != 4)
        return -1;
    *v = be32(b);
    return 0;
}

static int sample_size(const struct mp4_reader* r, uint32_t i, uint32_t* size)
{
    if(r->info->constant_size)
    {
        *size = r->info->constant_size;
        return 0;
    }
    return read_u32(r->fd, r->info->stsz + 4ull * i, size);
}

static int chunk_offset(const struct mp4_reader* r, uint32_t c, uint64_t* off)
{
    uint8_t b[8];
    size_t n = r->info->co64 ? 8 : 4;
    errno = 0;
    if(file_pread(r->fd, b, n, r->info->stco + n * c) != n)
        return -1;
    *off = r->info->co64 ? be64(b) : be32(b);
    return 0;
}

/* Adds the sizes of count samples from first on to *total, SIZES_BLOCK
   entries a read: a chunk may hold thousands. */
static int add_sizes(const struct mp4_reader* r, uint32_t first, uint32_t count, uint64_t* total)
{
    if(r->info->constant_size)
    {
        *total += (uint64_t)r->info->constant_size * count;
        return 0;
    }
    uint8_t b[4 * SIZES_BLOCK];
    while(count)
    {
        uint32_t n = count < SIZES_BLOCK ? count : SIZES_BLOCK;
        errno = 0;
        if(file_pread(r->fd, b, 4 * n, r->info->stsz + 4ull * first) != 4 * n)
            return -1;
        for(uint32_t i = 0; i < n; i++)
            *total += be32(b + 4 * i);
        first += n;
        count -= n;
    }
    return 0;
}

/* Enters run (an stsc entry): its samples per chunk and where the next
   run starts. */
static int enter_run(struct mp4_reader* r, uint32_t run)
{
    uint8_t e[12];
    errno = 0;
    if(file_pread(r->fd, e, 12, r->info->stsc + 12ull * run) != 12)
        return -1;
    r->run = run;
    r->per_chunk = be32(e + 4);
    r->next_run = UINT32_MAX;
    if(run + 1 < r->info->runs)
    {
        uint8_t n[4];
        if(file_pread(r->fd, n, 4, r->info->stsc + 12ull * (run + 1)) != 4 || !be32(n))
            return -1;
        r->next_run = be32(n) - 1;
    }
    return r->per_chunk ? 0 : -1;
}

/* Places the reader on sample target: its chunk through the runs, its
   offset through the sizes of the samples before it in the chunk. */
static int seek_sample(struct mp4_reader* r, uint32_t target)
{
    uint32_t sample = 0, chunk = 0;
    if(enter_run(r, 0) != 0)
        return -1;
    for(;;)
    {
        uint64_t span = r->next_run == UINT32_MAX ? UINT64_MAX : (uint64_t)(r->next_run - chunk) * r->per_chunk;
        if(r->next_run != UINT32_MAX && r->next_run < chunk)
            return -1;
        if(target - sample < span)
            break;
        sample += (uint32_t)span;
        chunk = r->next_run;
        if(enter_run(r, r->run + 1) != 0)
            return -1;
    }
    r->chunk = chunk + (target - sample) / r->per_chunk;
    r->in_chunk = (target - sample) % r->per_chunk;
    r->sample = target;
    if(r->chunk >= r->info->chunks || chunk_offset(r, r->chunk, &r->offset) != 0)
        return -1;
    return add_sizes(r, target - r->in_chunk, r->in_chunk, &r->offset);
}

void mp4_reader_init(struct mp4_reader* r, int fd, const struct mp4_info* m, uint64_t ms)
{
    r->fd = fd;
    r->info = m;
    uint64_t target = ms * m->sample_rate / 1000 / ADTS_BLOCK_SAMPLES;
    if(target >= m->samples || seek_sample(r, (uint32_t)target) != 0)
        r->sample = m->samples; /* nothing to read */
}

/* Moves to the next sample's place, through chunks and runs. */
static int advance(struct mp4_reader* r, uint32_t size)
{
    r->sample++;
    r->offset += size;
    if(++r->in_chunk < r->per_chunk)
        return 0;
    r->in_chunk = 0;
    r->chunk++;
    if(r->chunk >= r->info->chunks)
    {
        r->sample = r->info->samples;
        return 0;
    }
    if(r->chunk == r->next_run && enter_run(r, r->run + 1) != 0)
        return -1;
    return chunk_offset(r, r->chunk, &r->offset);
}

int mp4_reader_next(struct mp4_reader* r, const uint8_t** frame, uint32_t* size)
{
    for(unsigned skipped = 0; r->sample < r->info->samples; skipped++)
    {
        /* So many unusable samples in a row: a damaged table, read to the
           end otherwise in one call. */
        if(skipped > MAX_SKIPPED)
            return 0;
        uint32_t s;
        if(sample_size(r, r->sample, &s) != 0)
            return -1;
        uint64_t at = r->offset;
        if(s && s <= MP4_MAX_SAMPLE)
        {
            errno = 0;
            if(file_pread(r->fd, r->buf + ADTS_HEADER, s, at) != s)
                return errno ? -1 : 0;
            adts_make_header(r->buf, r->info->rate_index, r->info->channels, s);
            if(advance(r, s) != 0)
                return -1;
            *frame = r->buf;
            *size = s + ADTS_HEADER;
            return 1;
        }
        if(advance(r, s) != 0)
            return -1;
    }
    return 0;
}
