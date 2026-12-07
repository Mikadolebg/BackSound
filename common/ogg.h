#ifndef BACKSOUND_OGG_H
#define BACKSOUND_OGG_H

#include <stddef.h>
#include <stdint.h>

#include "tags.h"

/* Ogg streams of Vorbis or Opus: one logical stream, one or two channels.
   The coprocessor reads Vorbis from the stream's pages themselves, as a
   flow (it took the two header pages in its first call, and writes from
   a page before it says it took it), and Opus from its packets one at a
   time. */

#define OGG_MAX_PAGE   (27 + 255 + 255 * 255)
#define OGG_MAX_PACKET (64 * 1024) /* longer packets are skipped (Opus: 61440 at most) */
#define OPUS_RATE      48000
#define OPUS_MAX_SAMPLES 5760      /* 120 ms at 48 kHz, the longest packet */

enum ogg_codec
{
    OGG_VORBIS = 1,
    OGG_OPUS,
};

struct ogg_info
{
    uint8_t codec;          /* enum ogg_codec */
    uint8_t channels;
    uint16_t pre_skip;      /* Opus: samples dropped at the start */
    uint32_t sample_rate;   /* Vorbis's own; OPUS_RATE for Opus */
    uint32_t serial;
    uint32_t bitrate;       /* Vorbis's nominal one, 0 when unknown */
    uint64_t total_samples; /* from the last page, pre-skip off; 0 when unknown */
    uint64_t headers_end;   /* the first page of audio */
    /* Vorbis: what tells each audio packet's samples, (previous block +
       block) / 4: the two block sizes (log2, from the identification
       header) and which of its modes use the long one (read from the end
       of the setup header); mode_count is 0 when that could not be read. */
    uint8_t block_log[2];
    uint8_t mode_count;
    uint64_t long_modes;
    uint64_t audio_end;
};

/* Fills o and tags (which may be NULL; the comment header gives titles)
   from an open file, by pread only. 0, or -1 when it is not such a
   stream. */
int ogg_probe_fd(int fd, struct ogg_info* o, struct audio_tags* tags);

/* Samples per channel, at 48 kHz, an Opus packet decodes to; 0 when its
   first bytes are malformed. */
uint32_t opus_packet_samples(const uint8_t* p, size_t n);

/* The input of one call of the coprocessor's Vorbis decoder. */
#define VORBIS_WINDOW 0x3000

/* Pages of the file given to the Vorbis decoder, [pos, end): pos, the next
   page, moves on by what it takes. The decoder takes whole pages of
   VORBIS_WINDOW bytes at most (a piece of a longer one is refused, seen on
   the console): a longer page is cut into pages that fit, seg being the
   first segment not given yet, and the pages after it are numbered on by
   delta, the pages added. */
struct ogg_run
{
    uint64_t pos, end;
    uint32_t seg;
    uint32_t delta;
};

/* A page in the window: where it ends there, and its run's state after it. */
struct ogg_window_page
{
    uint32_t end;
    uint8_t headers;    /* of the header run */
    struct ogg_run after;
    uint64_t next_page; /* the file's page after the one it comes from */
};

/* Pages in a window, at most: 27 bytes each at least. */
#define VORBIS_WINDOW_PAGES (VORBIS_WINDOW / 27 + 1)

struct ogg_reader
{
    int fd;
    const struct ogg_info* info;
    uint64_t pos;          /* Opus: the next page */
    uint64_t start_sample; /* where the first page given starts, pre-skip off */
    size_t body;           /* Opus: the next segment's byte in page */
    int seg, segs;         /* Opus: the next segment, segments of the page */
    int skip_partial;      /* Opus: the page's first packet began before it */
    size_t packet_len;
    /* Vorbis: the header pages still to give, then the audio's; the last
       window, its pages, and what the decoder took of it when it said so
       (ogg_reader_used). */
    struct ogg_run headers, audio;
    uint32_t win_len, win_pages, used;
    int used_known;
    struct ogg_window_page pages[VORBIS_WINDOW_PAGES];
    uint8_t window[VORBIS_WINDOW];
    uint8_t page[OGG_MAX_PAGE];
    uint8_t packet[OGG_MAX_PACKET];
};

/* Reads from the page that holds sample (of the stream's rate, pre-skip
   off), found by bisection on the pages' positions; start_sample is where
   it starts, the position of the page before it. */
void ogg_reader_init(struct ogg_reader* r, int fd, const struct ogg_info* o, uint64_t sample);

/* The next unit. For Vorbis a window of whole pages, VORBIS_WINDOW bytes
   at most, the way the coprocessor reads them: from the file's start, or
   after a seek the header pages then the pages from the place sought.
   They are the file's own, but for a page longer than a window, cut into
   pages that fit, between its packets (inside one only when a packet is
   longer than a window), each with the position of the last packet it
   ends, as an encoder would have made them; the pages after it are then
   numbered on, their CRC made again: the decoder takes no page that ends
   inside a packet or has no position (it plays a second of noise, then
   refuses).
   The next window starts at the first page the decoder did not take
   whole in this one (see ogg_reader_used; all of it when not told).
   *samples is 0. For Opus a packet (*samples from its first byte). Valid
   until the next call. 1, 0 at the end of the stream, -1 on a read error
   (errno set). */
int ogg_reader_next(struct ogg_reader* r, const uint8_t** data, uint32_t* size, uint32_t* samples);

/* Vorbis: the decoder took used bytes of the last window and goes no
   further in it. No whole page taken: the window's first page cannot be
   decoded and is skipped, with the rest of the file's page it comes from
   (the headers: the stream ends). Opus ignores it. */
void ogg_reader_used(struct ogg_reader* r, uint32_t used);

#endif
