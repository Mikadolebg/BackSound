#include "ogg.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "file.h"
#include "flac.h"

#define HEADER_BYTES   27
#define FLAG_CONTINUED 0x01
#define FLAG_FIRST     0x02
#define FLAG_LAST      0x04
#define COMMENTS_MAX   (64 * 1024)          /* of the comment header, read for titles */
#define HEADERS_MAX    (16 << 20)           /* header pages looked through (comments may hold pictures) */
#define SYNC_SCAN      (1 << 20)            /* searched for the next page */
#define CHECK_BUDGET   (4 << 20)            /* of false pages read in that search */
#define TAIL_SCAN      (OGG_MAX_PAGE + 4096) /* the file's end searched for the last page */
#define ID_MAX         64                   /* of the identification header */
#define SETUP_TAIL     512                  /* end of the setup header kept: its modes are there */
#define SEEK_SPAN      (64 * 1024)          /* left to go page by page */
#define SEEK_WALK      256                  /* pages gone through so, at most */
#define SEEK_PAGES     16                   /* pages without a position passed over */
#define MAX_GRANULE    (1ull << 43)         /* samples: so that x 1000 cannot overflow */

/* CRC-32 of the pages: polynomial 0x04c11db7, not reflected, from 0. */
static const uint32_t kCrc[256] = {
    0x00000000, 0x04c11db7, 0x09823b6e, 0x0d4326d9, 0x130476dc, 0x17c56b6b,
    0x1a864db2, 0x1e475005, 0x2608edb8, 0x22c9f00f, 0x2f8ad6d6, 0x2b4bcb61,
    0x350c9b64, 0x31cd86d3, 0x3c8ea00a, 0x384fbdbd, 0x4c11db70, 0x48d0c6c7,
    0x4593e01e, 0x4152fda9, 0x5f15adac, 0x5bd4b01b, 0x569796c2, 0x52568b75,
    0x6a1936c8, 0x6ed82b7f, 0x639b0da6, 0x675a1011, 0x791d4014, 0x7ddc5da3,
    0x709f7b7a, 0x745e66cd, 0x9823b6e0, 0x9ce2ab57, 0x91a18d8e, 0x95609039,
    0x8b27c03c, 0x8fe6dd8b, 0x82a5fb52, 0x8664e6e5, 0xbe2b5b58, 0xbaea46ef,
    0xb7a96036, 0xb3687d81, 0xad2f2d84, 0xa9ee3033, 0xa4ad16ea, 0xa06c0b5d,
    0xd4326d90, 0xd0f37027, 0xddb056fe, 0xd9714b49, 0xc7361b4c, 0xc3f706fb,
    0xceb42022, 0xca753d95, 0xf23a8028, 0xf6fb9d9f, 0xfbb8bb46, 0xff79a6f1,
    0xe13ef6f4, 0xe5ffeb43, 0xe8bccd9a, 0xec7dd02d, 0x34867077, 0x30476dc0,
    0x3d044b19, 0x39c556ae, 0x278206ab, 0x23431b1c, 0x2e003dc5, 0x2ac12072,
    0x128e9dcf, 0x164f8078, 0x1b0ca6a1, 0x1fcdbb16, 0x018aeb13, 0x054bf6a4,
    0x0808d07d, 0x0cc9cdca, 0x7897ab07, 0x7c56b6b0, 0x71159069, 0x75d48dde,
    0x6b93dddb, 0x6f52c06c, 0x6211e6b5, 0x66d0fb02, 0x5e9f46bf, 0x5a5e5b08,
    0x571d7dd1, 0x53dc6066, 0x4d9b3063, 0x495a2dd4, 0x44190b0d, 0x40d816ba,
    0xaca5c697, 0xa864db20, 0xa527fdf9, 0xa1e6e04e, 0xbfa1b04b, 0xbb60adfc,
    0xb6238b25, 0xb2e29692, 0x8aad2b2f, 0x8e6c3698, 0x832f1041, 0x87ee0df6,
    0x99a95df3, 0x9d684044, 0x902b669d, 0x94ea7b2a, 0xe0b41de7, 0xe4750050,
    0xe9362689, 0xedf73b3e, 0xf3b06b3b, 0xf771768c, 0xfa325055, 0xfef34de2,
    0xc6bcf05f, 0xc27dede8, 0xcf3ecb31, 0xcbffd686, 0xd5b88683, 0xd1799b34,
    0xdc3abded, 0xd8fba05a, 0x690ce0ee, 0x6dcdfd59, 0x608edb80, 0x644fc637,
    0x7a089632, 0x7ec98b85, 0x738aad5c, 0x774bb0eb, 0x4f040d56, 0x4bc510e1,
    0x46863638, 0x42472b8f, 0x5c007b8a, 0x58c1663d, 0x558240e4, 0x51435d53,
    0x251d3b9e, 0x21dc2629, 0x2c9f00f0, 0x285e1d47, 0x36194d42, 0x32d850f5,
    0x3f9b762c, 0x3b5a6b9b, 0x0315d626, 0x07d4cb91, 0x0a97ed48, 0x0e56f0ff,
    0x1011a0fa, 0x14d0bd4d, 0x19939b94, 0x1d528623, 0xf12f560e, 0xf5ee4bb9,
    0xf8ad6d60, 0xfc6c70d7, 0xe22b20d2, 0xe6ea3d65, 0xeba91bbc, 0xef68060b,
    0xd727bbb6, 0xd3e6a601, 0xdea580d8, 0xda649d6f, 0xc423cd6a, 0xc0e2d0dd,
    0xcda1f604, 0xc960ebb3, 0xbd3e8d7e, 0xb9ff90c9, 0xb4bcb610, 0xb07daba7,
    0xae3afba2, 0xaafbe615, 0xa7b8c0cc, 0xa379dd7b, 0x9b3660c6, 0x9ff77d71,
    0x92b45ba8, 0x9675461f, 0x8832161a, 0x8cf30bad, 0x81b02d74, 0x857130c3,
    0x5d8a9099, 0x594b8d2e, 0x5408abf7, 0x50c9b640, 0x4e8ee645, 0x4a4ffbf2,
    0x470cdd2b, 0x43cdc09c, 0x7b827d21, 0x7f436096, 0x7200464f, 0x76c15bf8,
    0x68860bfd, 0x6c47164a, 0x61043093, 0x65c52d24, 0x119b4be9, 0x155a565e,
    0x18197087, 0x1cd86d30, 0x029f3d35, 0x065e2082, 0x0b1d065b, 0x0fdc1bec,
    0x3793a651, 0x3352bbe6, 0x3e119d3f, 0x3ad08088, 0x2497d08d, 0x2056cd3a,
    0x2d15ebe3, 0x29d4f654, 0xc5a92679, 0xc1683bce, 0xcc2b1d17, 0xc8ea00a0,
    0xd6ad50a5, 0xd26c4d12, 0xdf2f6bcb, 0xdbee767c, 0xe3a1cbc1, 0xe760d676,
    0xea23f0af, 0xeee2ed18, 0xf0a5bd1d, 0xf464a0aa, 0xf9278673, 0xfde69bc4,
    0x89b8fd09, 0x8d79e0be, 0x803ac667, 0x84fbdbd0, 0x9abc8bd5, 0x9e7d9662,
    0x933eb0bb, 0x97ffad0c, 0xafb010b1, 0xab710d06, 0xa6322bdf, 0xa2f33668,
    0xbcb4666d, 0xb8757bda, 0xb5365d03, 0xb1f740b4,
};

/* Samples per frame at 48 kHz, by the configuration of a packet's first
   byte: SILK, hybrid, then CELT. */
static const uint16_t kOpusFrame[32] = {480, 960, 1920, 2880, 480, 960, 1920, 2880, 480, 960, 1920,
                                        2880, 480, 960, 480,  960, 120, 240, 480,  960, 120, 240,
                                        480,  960, 120, 240, 480,  960, 120, 240, 480,  960};

static uint32_t crc32_ogg(uint32_t c, const uint8_t* p, size_t n)
{
    for(size_t i = 0; i < n; i++)
        c = c << 8 ^ kCrc[(c >> 24) ^ p[i]];
    return c;
}

/* A page's header fields. */
struct page
{
    uint8_t flags;
    int64_t granule; /* -1 when no packet ends on the page */
    uint32_t serial;
    size_t len;      /* header, lacing and body */
    size_t lacing;   /* where the body starts */
};

/* 1 with *pg filled when a whole page whose CRC holds starts at p (n bytes
   there). */
static int check_page(const uint8_t* p, size_t n, struct page* pg)
{
    if(n < HEADER_BYTES || memcmp(p, "OggS", 4) || p[4] != 0)
        return 0;
    size_t segs = p[26], lacing = HEADER_BYTES + segs, body = 0;
    if(n < lacing)
        return 0;
    for(size_t i = 0; i < segs; i++)
        body += p[HEADER_BYTES + i];
    if(n < lacing + body)
        return 0;
    static const uint8_t zero[4];
    uint32_t c = crc32_ogg(crc32_ogg(0, p, 22), zero, 4);
    if(crc32_ogg(c, p + 26, lacing + body - 26) != le32(p + 22))
        return 0;
    pg->flags = p[5];
    pg->granule = (int64_t)le64(p + 6);
    pg->serial = le32(p + 14);
    pg->len = lacing + body;
    pg->lacing = lacing;
    return 1;
}

/* Reads the page at pos (before end) into buf, OGG_MAX_PAGE bytes. 1, 0
   when no whole valid page is there, -1 on a read error. The bytes read
   and checked are added to *spent when it is not NULL. */
static int read_page(int fd, uint64_t pos, uint64_t end, uint8_t* buf, struct page* pg, uint64_t* spent)
{
    if(pos >= end)
        return 0;
    uint64_t left = end - pos;
    size_t want = left < HEADER_BYTES + 255 ? (size_t)left : HEADER_BYTES + 255;
    errno = 0;
    size_t got = file_pread(fd, buf, want, pos);
    if(got < want && errno)
        return -1;
    /* The version (0) is checked before the body is read. */
    if(got < HEADER_BYTES || memcmp(buf, "OggS", 4) || buf[4] != 0 || got < (size_t)HEADER_BYTES + buf[26])
        return 0;
    size_t total = HEADER_BYTES + buf[26];
    for(size_t i = 0; i < buf[26]; i++)
        total += buf[HEADER_BYTES + i];
    if(total > left)
        return 0;
    if(spent)
        *spent += total;
    if(total > got)
    {
        errno = 0;
        if(file_pread(fd, buf + got, total - got, pos + got) < total - got)
            return errno ? -1 : 0;
    }
    return check_page(buf, total, pg);
}

/* The next valid page at or after pos, searched for SYNC_SCAN bytes, and
   CHECK_BUDGET bytes of false pages read and checked at most (each
   "OggS" could claim 64 kB); end when none. buf is overwritten. */
static uint64_t find_page(int fd, uint64_t pos, uint64_t end, uint8_t* buf)
{
    uint8_t win[4096];
    if(pos >= end)
        return end;
    uint64_t stop = end - pos > SYNC_SCAN ? pos + SYNC_SCAN : end, spent = 0;
    while(pos + 4 <= stop && spent < CHECK_BUDGET)
    {
        size_t n = file_pread(fd, win, sizeof(win), pos);
        if(n < 4)
            break;
        for(size_t i = 0; i + 4 <= n && spent < CHECK_BUDGET; i++)
        {
            struct page pg;
            if(!memcmp(win + i, "OggS", 4) && read_page(fd, pos + i, end, buf, &pg, &spent) == 1)
                return pos + i;
        }
        pos += n - 3;
    }
    return end;
}

uint32_t opus_packet_samples(const uint8_t* p, size_t n)
{
    if(!n)
        return 0;
    unsigned code = p[0] & 3, frames = code == 0 ? 1 : code < 3 ? 2 : 0;
    if(code == 3)
    {
        if(n < 2)
            return 0;
        frames = p[1] & 0x3f;
    }
    uint32_t total = frames * kOpusFrame[p[0] >> 3];
    return frames && total <= OPUS_MAX_SAMPLES ? total : 0;
}

/* The identification header: Vorbis or Opus, one or two channels. */
static int parse_id(const uint8_t* p, size_t n, struct ogg_info* o)
{
    if(n >= 30 && !memcmp(p, "\x01vorbis", 7))
    {
        int32_t nominal = (int32_t)le32(p + 20);
        o->codec = OGG_VORBIS;
        o->channels = p[11];
        o->sample_rate = le32(p + 12);
        o->bitrate = nominal > 0 ? (uint32_t)nominal : 0;
        o->block_log[0] = p[28] & 15;
        o->block_log[1] = p[28] >> 4;
        return le32(p + 7) == 0 && o->channels >= 1 && o->channels <= 2 && o->sample_rate >= 8000 &&
                       o->sample_rate <= 192000 && o->block_log[0] >= 6 && o->block_log[0] <= o->block_log[1] &&
                       o->block_log[1] <= 13
                   ? 0
                   : -1;
    }
    if(n >= 19 && !memcmp(p, "OpusHead", 8))
    {
        o->codec = OGG_OPUS;
        o->channels = p[9];
        o->pre_skip = le16(p + 10);
        o->sample_rate = OPUS_RATE;
        /* Major version 0 and channel mapping family 0 (mono or stereo). */
        return (p[8] >> 4) == 0 && p[18] == 0 && o->channels >= 1 && o->channels <= 2 ? 0 : -1;
    }
    return -1;
}

static void parse_comments(const struct ogg_info* o, const uint8_t* c, size_t n, struct audio_tags* tags)
{
    if(o->codec == OGG_VORBIS && n >= 7 && !memcmp(c, "\x03vorbis", 7))
        flac_parse_comments(c + 7, n - 7, tags);
    else if(o->codec == OGG_OPUS && n >= 8 && !memcmp(c, "OpusTags", 8))
        flac_parse_comments(c + 8, n - 8, tags);
}

/* What the header packets assembled so far hold. */
struct headers
{
    uint8_t id[ID_MAX];
    size_t id_len;
    uint8_t* comments;
    size_t comments_len;
    uint8_t setup[SETUP_TAIL]; /* Vorbis: the setup header's last bytes */
    size_t setup_len;
    int setup_ok;              /* the packet starts as a setup header does */
    int packet; /* being assembled */
    int need;   /* header packets of the codec, once known */
};

/* Reads the Vorbis setup header backwards, from its end (the n last bytes
   at t), for its modes, as ffmpeg's parser does: after the framing bit,
   each mode is 41 bits (block flag, window and transform types, both 0,
   mapping), preceded by their count less one in 6 bits. Read from the end,
   a field comes out with its value. The count is the last one met that
   matches. 0, or -1 when it does not read as such. */
static int parse_modes(const uint8_t* t, size_t n, struct ogg_info* o)
{
    size_t total = n * 8, pos = 0;
#define BACK_BIT(i) ((t[n - 1 - (i) / 8] >> (7 - (i) % 8)) & 1)
    while(pos < 8 && pos < total && !BACK_BIT(pos))
        pos++;
    if(pos >= 8 || pos >= total)
        return -1;
    size_t framing = ++pos;
    unsigned count = 0, found = 0;
    while(total - pos >= 97)
    {
        uint32_t fields[3] = {0, 0, 0};
        static const unsigned widths[3] = {8, 16, 16};
        for(int f = 0; f < 3; f++)
            for(unsigned b = 0; b < widths[f]; b++, pos++)
                fields[f] = fields[f] << 1 | BACK_BIT(pos);
        if(fields[0] > 63 || fields[1] || fields[2])
            break;
        pos++; /* the block flag */
        if(++count > 64)
            break;
        uint32_t declared = 0;
        for(unsigned b = 0; b < 6; b++)
            declared = declared << 1 | BACK_BIT(pos + b);
        if(declared + 1 == count)
            found = count;
    }
    if(!found)
        return -1;
    o->mode_count = (uint8_t)found;
    o->long_modes = 0;
    pos = framing;
    for(unsigned m = found; m-- > 0;)
    {
        pos += 40;
        o->long_modes |= (uint64_t)BACK_BIT(pos) << m;
        pos++;
    }
#undef BACK_BIT
    return 0;
}

/* Keeps the last SETUP_TAIL bytes of the setup header. */
static void setup_segment(struct headers* h, const uint8_t* d, size_t len)
{
    if(!h->setup_len && !h->setup_ok)
        h->setup_ok = len >= 7 && !memcmp(d, "\x05vorbis", 7);
    if(len >= SETUP_TAIL)
    {
        memcpy(h->setup, d + len - SETUP_TAIL, SETUP_TAIL);
        h->setup_len = SETUP_TAIL;
        return;
    }
    size_t keep = h->setup_len + len > SETUP_TAIL ? SETUP_TAIL - len : h->setup_len;
    memmove(h->setup, h->setup + h->setup_len - keep, keep);
    memcpy(h->setup + keep, d, len);
    h->setup_len = keep + len;
}

/* Takes a segment of the header packets; 1 when they are all complete. */
static int header_segment(struct headers* h, struct ogg_info* o, const uint8_t* d, size_t len)
{
    if(h->packet == 0 && h->id_len < ID_MAX)
    {
        size_t k = len < ID_MAX - h->id_len ? len : ID_MAX - h->id_len;
        memcpy(h->id + h->id_len, d, k);
        h->id_len += k;
    }
    else if(h->packet == 1 && h->comments && h->comments_len < COMMENTS_MAX)
    {
        size_t k = len < COMMENTS_MAX - h->comments_len ? len : COMMENTS_MAX - h->comments_len;
        memcpy(h->comments + h->comments_len, d, k);
        h->comments_len += k;
    }
    else if(h->packet == 2)
        setup_segment(h, d, len);
    if(len == 255)
        return 0;
    if(h->packet == 0)
        h->need = parse_id(h->id, h->id_len, o) == 0 ? (o->codec == OGG_VORBIS ? 3 : 2) : -1;
    if(h->packet == 2 && (!h->setup_ok || parse_modes(h->setup, h->setup_len, o) != 0))
        o->mode_count = 0;
    h->packet++;
    return h->need > 0 && h->packet == h->need;
}

/* Walks the header pages: the identification packet, the comments, and
   where the audio starts (the end of the page of the last header). */
static int read_headers(int fd, uint64_t size, struct ogg_info* o, struct audio_tags* tags, uint8_t* page)
{
    struct headers h;
    memset(&h, 0, sizeof(h));
    h.comments = tags ? malloc(COMMENTS_MAX) : NULL;
    int rc = -1;
    for(uint64_t pos = 0; pos < size && pos < HEADERS_MAX && rc < 0 && h.need >= 0;)
    {
        struct page pg;
        if(read_page(fd, pos, size, page, &pg, NULL) != 1 || (pos == 0 && !(pg.flags & FLAG_FIRST)) ||
           (pos && pg.serial != o->serial))
            break;
        o->serial = pg.serial;
        size_t body = pg.lacing;
        for(int s = 0; s < page[26] && rc < 0 && h.need >= 0; s++)
        {
            size_t len = page[HEADER_BYTES + s];
            if(header_segment(&h, o, page + body, len))
                rc = 0;
            body += len;
        }
        pos += pg.len;
        o->headers_end = pos;
    }
    if(rc == 0 && tags)
        parse_comments(o, h.comments, h.comments_len, tags);
    free(h.comments);
    return rc;
}

/* The position of the stream's last page that ends a packet; -1 when none
   is found. */
static int64_t last_granule(int fd, uint64_t size, const struct ogg_info* o, uint8_t* page)
{
    uint64_t start = size - o->headers_end > TAIL_SCAN ? size - TAIL_SCAN : o->headers_end;
    int64_t g = -1;
    for(uint64_t pos = find_page(fd, start, size, page); pos < size;)
    {
        struct page pg;
        if(read_page(fd, pos, size, page, &pg, NULL) != 1)
        {
            pos = find_page(fd, pos + 1, size, page);
            continue;
        }
        if(pg.serial == o->serial && pg.granule >= 0)
            g = pg.granule;
        pos += pg.len;
    }
    return g;
}

int ogg_probe_fd(int fd, struct ogg_info* o, struct audio_tags* tags)
{
    memset(o, 0, sizeof(*o));
    struct stat st;
    uint8_t magic[4];
    if(fstat(fd, &st) != 0 || file_pread(fd, magic, 4, 0) != 4 || memcmp(magic, "OggS", 4))
        return -1;
    if(tags)
        memset(tags, 0, sizeof(*tags));
    uint8_t* page = malloc(OGG_MAX_PAGE);
    if(!page)
        return -1;
    uint64_t size = (uint64_t)st.st_size;
    int rc = read_headers(fd, size, o, tags, page);
    if(rc == 0)
    {
        o->audio_end = size;
        int64_t g = last_granule(fd, size, o, page);
        uint64_t skip = o->codec == OGG_OPUS ? o->pre_skip : 0;
        /* A granule past MAX_GRANULE (years at 48 kHz) is damage:
           the duration is not known. */
        o->total_samples = g > 0 && (uint64_t)g > skip && (uint64_t)g <= MAX_GRANULE ? (uint64_t)g - skip : 0;
    }
    free(page);
    return rc;
}

/* The first page of the stream that starts at or after pos and before end
   and holds a position: 1 with the offset just past it and its position
   (a file_probe; ctx is the reader). */
static int position_near(void* ctx, uint64_t pos, uint64_t end, uint64_t* after, uint64_t* granule)
{
    struct ogg_reader* r = ctx;
    uint64_t audio_end = r->info->audio_end;
    for(int i = 0; i < SEEK_PAGES; i++)
    {
        struct page pg;
        pos = find_page(r->fd, pos, audio_end, r->page);
        if(pos >= end || read_page(r->fd, pos, audio_end, r->page, &pg, NULL) != 1)
            return 0;
        pos += pg.len;
        if(pg.serial == r->info->serial && pg.granule >= 0)
        {
            *after = pos;
            *granule = (uint64_t)pg.granule;
            return 1;
        }
    }
    return 0;
}

/* The page to start from for target (a position, pre-skip included): the
   one after the last page whose position is at or before it, found by
   bisection (the bytes of a page vary with the sound, so a place
   proportional to the size can be minutes off in a long file), that
   position in *granule. */
static uint64_t seek_page(struct ogg_reader* r, uint64_t target, uint64_t* granule)
{
    const struct ogg_info* o = r->info;
    uint64_t lo = o->headers_end, lo_granule = 0, after, g;
    file_bisect(position_near, r, target, SEEK_SPAN, &lo, &lo_granule, o->audio_end);
    /* Then page by page. */
    for(int i = 0; i < SEEK_WALK && position_near(r, lo, o->audio_end, &after, &g) && g <= target; i++)
        lo = after, lo_granule = g;
    *granule = lo_granule;
    return lo;
}

void ogg_reader_init(struct ogg_reader* r, int fd, const struct ogg_info* o, uint64_t sample)
{
    r->fd = fd;
    r->info = o;
    r->body = 0;
    r->seg = r->segs = 0;
    r->packet_len = 0;
    uint64_t start = o->headers_end, skip = o->codec == OGG_OPUS ? o->pre_skip : 0, granule = skip;
    if(sample && o->total_samples && sample < o->total_samples)
        start = seek_page(r, sample + skip, &granule);
    else if(sample && o->total_samples)
        start = o->audio_end, granule = o->total_samples + skip;
    r->start_sample = granule > skip ? granule - skip : 0;
    r->pos = start;
    r->skip_partial = start != o->headers_end;
    /* Vorbis is read by the coprocessor from its headers on: from the
       start, one run of the file; after a seek, the header pages first. */
    int from_start = start == o->headers_end;
    r->headers = (struct ogg_run){from_start ? o->headers_end : 0, o->headers_end, 0, 0};
    r->audio = (struct ogg_run){from_start ? 0 : start, o->audio_end, 0, 0};
    r->win_len = r->win_pages = r->used = 0;
    r->used_known = 0;
}

/* The page at the reader's position, or after a damaged spot the next
   one: 1, 0 at the end of the stream, -1 on a read error. */
static int next_page(struct ogg_reader* r, uint64_t* pos, struct page* pg)
{
    for(;;)
    {
        int rc = read_page(r->fd, *pos, r->info->audio_end, r->page, pg, NULL);
        if(rc < 0)
            return -1;
        if(rc == 1)
            return pg->serial == r->info->serial;
        *pos = find_page(r->fd, *pos + 1, r->info->audio_end, r->page);
        if(*pos >= r->info->audio_end)
            return 0;
        r->skip_partial = 1;
    }
}

/* Samples a Vorbis packet whose first byte is b adds, (previous block +
   its block) / 4, its block (0 short, 1 long) in *block; prev is the
   previous packet's block (a long one carries it in its first byte). 0
   for a header packet; -1 when the modes are unknown or b names none. */
static int64_t packet_samples(const struct ogg_info* o, uint8_t b, int prev, int* block)
{
    if(b & 1)
        return 0;
    if(!o->mode_count)
        return -1;
    unsigned bits = 0;
    while((1u << bits) < o->mode_count)
        bits++;
    unsigned mode = (b >> 1) & ((1u << bits) - 1);
    if(mode >= o->mode_count)
        return -1;
    *block = (int)(o->long_modes >> mode & 1);
    if(*block)
        prev = (b >> (1 + bits)) & 1;
    return ((1 << o->block_log[prev]) + (1 << o->block_log[*block])) / 4;
}

/* The position of a piece of page, segments [first, first + count): that
   of the last packet it ends, from the page's own (its last packet's) less
   the samples of the packets the page ends after it; -1 when it ends none,
   or when they are unknown and it does not end the page's last packet. */
static int64_t piece_granule(const struct ogg_info* o, const uint8_t* page, uint32_t first, uint32_t count)
{
    const uint8_t* lacing = page + HEADER_BYTES;
    const uint8_t* body = lacing + page[26];
    uint32_t segs = page[26], ends = 0, mine = 0, found = 0;
    /* Each packet the page ends: its first byte, EMPTY, or UNSEEN when it
       began on an earlier page. */
    enum
    {
        EMPTY = -1,
        UNSEEN = -2
    };
    int first_byte[255];
    size_t off = 0, start = 0;
    int seen = !(page[5] & FLAG_CONTINUED);
    for(uint32_t s = 0; s < segs; s++)
    {
        if(s && lacing[s - 1] < 255)
            start = off, seen = 1;
        off += lacing[s];
        if(lacing[s] == 255)
            continue;
        first_byte[ends] = !seen ? UNSEEN : off == start ? EMPTY : body[start];
        if(s >= first && s < first + count)
            mine = ends, found = 1;
        ends++;
    }
    int64_t g = (int64_t)le64(page + 6);
    if(!found || g < 0)
        return -1;
    if(mine == ends - 1)
        return g;
    int block = 0; /* short, when the first packet's is not known */
    if(first_byte[0] >= 0)
        packet_samples(o, (uint8_t)first_byte[0], 0, &block);
    int64_t after = 0;
    for(uint32_t k = 1; k < ends; k++)
    {
        int64_t n = first_byte[k] == EMPTY ? 0 : packet_samples(o, (uint8_t)first_byte[k], block, &block);
        if(n < 0)
            return -1;
        if(k > mine)
            after += n;
    }
    return g - after;
}

/* The segments of page from first on that make a piece of a window at
   most: up to the last packet end, or the page's end, that fits; inside a
   packet only when none does (a packet longer than a window). The cut
   does not depend on what the window holds: a piece given again, not
   taken, is the same page. The decoder may have begun reading it (seen on
   the console after a seek: the headers taken, then another cut of the
   page that followed them refused, and every page after it). *len: the
   piece's length. */
static uint32_t cut_piece(const uint8_t* page, uint32_t first, uint32_t* len)
{
    const uint8_t* lacing = page + HEADER_BYTES;
    uint32_t segs = page[26], count = 0, cut = 0, cut_len = 0;
    *len = HEADER_BYTES;
    while(first + count < segs && *len + 1u + lacing[first + count] <= VORBIS_WINDOW)
    {
        *len += 1u + lacing[first + count];
        count++;
        if(lacing[first + count - 1] < 255 || first + count == segs)
            cut = count, cut_len = *len;
    }
    if(cut)
        *len = cut_len;
    return cut ? cut : count;
}

/* Writes the segments [first, first + count) of page as a page of their
   own at out, numbered on by delta. Its flags are the original's where
   they apply: continued when the segment before ends no packet, first
   for the first piece, last for the last; its position, piece_granule's.
   Its length. */
static uint32_t write_piece(const struct ogg_info* o, uint8_t* out, const uint8_t* page, uint32_t first, uint32_t count,
                            uint32_t delta)
{
    const uint8_t* lacing = page + HEADER_BYTES;
    uint32_t segs = page[26], skip = 0, body = 0;
    for(uint32_t i = 0; i < first; i++)
        skip += lacing[i];
    for(uint32_t i = first; i < first + count; i++)
        body += lacing[i];
    uint8_t flags = page[5];
    int64_t g = piece_granule(o, page, first, count);
    memcpy(out, page, HEADER_BYTES);
    out[5] = (uint8_t)((first ? (lacing[first - 1] == 255 ? FLAG_CONTINUED : 0) : (flags & FLAG_CONTINUED)) |
                       (first ? 0 : (flags & FLAG_FIRST)) | (first + count == segs ? (flags & FLAG_LAST) : 0));
    put_le32(out + 6, (uint32_t)(uint64_t)g);
    put_le32(out + 10, (uint32_t)((uint64_t)g >> 32)); /* the position, -1 included */
    put_le32(out + 18, le32(page + 18) + delta);
    out[26] = (uint8_t)count;
    memcpy(out + HEADER_BYTES, lacing + first, count);
    memcpy(out + HEADER_BYTES + count, page + HEADER_BYTES + segs + skip, body);
    uint32_t len = HEADER_BYTES + count + body;
    memset(out + 22, 0, 4);
    put_le32(out + 22, crc32_ogg(0, out, len));
    return len;
}

/* Appends to the window the pages that follow run->pos while they fit:
   the file's own, but a page longer than a window cut into pieces that
   fit, and the pages after such a cut numbered on. It stops at a page
   that does not fit (whole, in the next window), is damaged, or belongs
   to another stream (which ends the run). Pages appended, or -1 on a read
   error. */
static int append_run(struct ogg_reader* r, struct ogg_run* run, int headers)
{
    int added = 0;
    struct ogg_run at = *run;
    while(at.pos < at.end && r->win_pages < VORBIS_WINDOW_PAGES)
    {
        uint32_t room = VORBIS_WINDOW - r->win_len;
        struct page pg;
        int rc = read_page(r->fd, at.pos, at.end, r->page, &pg, NULL);
        if(rc < 0)
            return -1;
        if(rc == 0)
            break;
        if(pg.serial != r->info->serial)
        {
            run->end = at.pos;
            break;
        }
        uint32_t segs = r->page[26], count = segs, len = (uint32_t)pg.len;
        int whole = !at.seg && pg.len <= VORBIS_WINDOW;
        if(whole && len > room)
            break;
        if(!whole)
        {
            count = cut_piece(r->page, at.seg, &len);
            if(!count || len > room)
                break;
        }
        uint8_t* out = r->window + r->win_len;
        if(whole && !at.delta)
            memcpy(out, r->page, len);
        else
            len = write_piece(r->info, out, r->page, at.seg, count, at.delta);
        r->win_len += len;
        struct ogg_window_page* e = &r->pages[r->win_pages++];
        e->next_page = at.pos + pg.len;
        if(at.seg + count == segs)
            at.pos += pg.len, at.seg = 0;
        else
            at.seg += count, at.delta++;
        e->end = r->win_len;
        e->headers = (uint8_t)headers;
        e->after = at;
        added++;
    }
    return added;
}

/* Moves the runs past the pages the decoder took whole. None: the
   window's first page cannot be decoded; a header page ends the stream,
   an audio page is skipped with the rest of the file's page. */
static void take_window(struct ogg_reader* r)
{
    if(!r->win_pages)
        return;
    uint32_t used = r->used_known ? r->used : r->win_len, taken = 0;
    for(; taken < r->win_pages && r->pages[taken].end <= used; taken++)
    {
        const struct ogg_window_page* e = &r->pages[taken];
        if(e->headers)
            r->headers = e->after;
        else
        {
            r->headers.pos = r->headers.end;
            r->audio = e->after;
        }
    }
    if(!taken && (r->pages[0].headers || r->audio.pos < r->info->headers_end))
        r->headers.pos = r->headers.end, r->audio.pos = r->audio.end;
    else if(!taken)
        r->audio.pos = r->pages[0].next_page, r->audio.seg = 0;
    r->win_len = r->win_pages = r->used = 0;
    r->used_known = 0;
}

static int next_vorbis(struct ogg_reader* r, const uint8_t** data, uint32_t* size, uint32_t* samples)
{
    take_window(r);
    for(;;)
    {
        int headers = r->headers.pos < r->headers.end ? append_run(r, &r->headers, 1) : 0;
        if(headers < 0)
            return -1;
        if(!headers && r->headers.pos < r->headers.end)
            return 0; /* the header pages are damaged: nothing can be decoded */
        /* The audio after the header pages, once they are all in. */
        int headers_in = !headers || r->pages[r->win_pages - 1].after.pos >= r->headers.end;
        if(headers_in && append_run(r, &r->audio, 0) < 0)
            return -1;
        if(r->win_pages)
            break;
        if(r->audio.pos >= r->audio.end)
            return 0;
        /* A damaged page: on to the next one. */
        r->audio.pos = find_page(r->fd, r->audio.pos + 1, r->audio.end, r->page);
        r->audio.seg = 0;
    }
    *data = r->window;
    *size = r->win_len;
    *samples = 0;
    return 1;
}

void ogg_reader_used(struct ogg_reader* r, uint32_t used)
{
    if(r->info->codec != OGG_VORBIS)
        return;
    r->used = used < r->win_len ? used : r->win_len;
    r->used_known = 1;
}

static int next_opus(struct ogg_reader* r, const uint8_t** data, uint32_t* size, uint32_t* samples)
{
    for(;;)
    {
        if(r->seg >= r->segs)
        {
            struct page pg;
            int rc = next_page(r, &r->pos, &pg);
            if(rc <= 0)
                return rc;
            r->pos += pg.len;
            r->segs = r->page[26];
            r->seg = 0;
            r->body = pg.lacing;
            /* A packet left unfinished by a page that does not go on: lost;
               a page that goes on a packet begun unseen: its start lost. */
            if(!(pg.flags & FLAG_CONTINUED))
            {
                r->packet_len = 0;
                r->skip_partial = 0;
            }
            continue;
        }
        size_t len = r->page[HEADER_BYTES + r->seg];
        if(!r->skip_partial && r->packet_len + len <= OGG_MAX_PACKET)
            memcpy(r->packet + r->packet_len, r->page + r->body, len);
        r->packet_len += len;
        r->body += len;
        r->seg++;
        if(len == 255)
            continue;
        size_t n = r->packet_len;
        r->packet_len = 0;
        if(r->skip_partial)
        {
            r->skip_partial = 0;
            continue;
        }
        uint32_t s = n <= OGG_MAX_PACKET ? opus_packet_samples(r->packet, n) : 0;
        if(!s)
            continue; /* too long, or malformed: skipped */
        *data = r->packet;
        *size = (uint32_t)n;
        *samples = s;
        return 1;
    }
}

int ogg_reader_next(struct ogg_reader* r, const uint8_t** data, uint32_t* size, uint32_t* samples)
{
    return r->info->codec == OGG_VORBIS ? next_vorbis(r, data, size, samples) : next_opus(r, data, size, samples);
}
