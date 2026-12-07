#ifndef BACKSOUND_AUDIO_H
#define BACKSOUND_AUDIO_H

#include <stddef.h>
#include <stdint.h>

#include "adts.h"
#include "flac.h"
#include "mp3.h"
#include "mp4.h"
#include "ogg.h"
#include "tags.h"
#include "wav.h"

/* The audio files BackSound plays, whatever their format: what a file is
   (told by its bytes, not its name), its duration and titles, and the
   units its decoder takes one at a time. Nothing is decoded here: on the
   console the audio coprocessor decodes (daemon/decoder_ps4.c); PCM needs
   no decoder (audio_pcm_unit). */

enum audio_codec
{
    AUDIO_MP3 = 1, /* MPEG-1, 2 or 2.5 Layer III frames */
    AUDIO_MP2,     /* MPEG-1 or 2 Layer II frames */
    AUDIO_PCM,     /* WAV samples */
    AUDIO_FLAC,    /* FLAC frames */
    AUDIO_VORBIS,  /* Ogg pages of Vorbis */
    AUDIO_OPUS,    /* Opus packets from Ogg pages */
    AUDIO_AAC,     /* AAC-LC frames of ADTS */
    AUDIO_AAC_MP4, /* AAC-LC samples of MP4, made ADTS frames */
};

/* Frames of a PCM unit. */
#define AUDIO_PCM_FRAMES 1152

/* 1 for the names of the files the library lists: an extension of a
   format above, any case, and not a hidden file. */
int audio_is_name(const char* name);

/* Where a name's extension starts (its dot), or its end without one. */
size_t audio_name_base(const char* name);

struct audio_info
{
    uint8_t codec;         /* enum audio_codec */
    uint8_t channels;      /* of the stream: 1 or 2 */
    uint32_t sample_rate;  /* of the first unit */
    uint32_t bitrate_kbps; /* 0 when unknown */
    uint64_t duration_ms;  /* 0 when unknown */
    union
    {
        struct mp3_info mpeg;  /* AUDIO_MP3, AUDIO_MP2 */
        struct wav_info wav;   /* AUDIO_PCM */
        struct flac_info flac; /* AUDIO_FLAC */
        struct ogg_info ogg;   /* AUDIO_VORBIS, AUDIO_OPUS */
        struct adts_info adts; /* AUDIO_AAC */
        struct mp4_info mp4;   /* AUDIO_AAC_MP4 */
    } u;
};

/* Fills info and tags (which may be NULL) from an open file, by pread
   only. 0, or -1 when the file holds no audio BackSound plays. */
int audio_probe_fd(int fd, struct audio_info* info, struct audio_tags* tags);

/* What the decoder takes in one call. */
struct audio_unit
{
    const uint8_t* data;  /* valid until the next audio_reader_next() */
    uint32_t size;
    uint32_t samples;     /* per channel; 0 when the decoder alone knows */
    uint32_t sample_rate;
    uint8_t channels;
};

struct audio_reader
{
    const struct audio_info* info;
    int fd;
    uint64_t start_ms; /* where the first unit starts (see audio_reader_init) */
    union
    {
        struct mp3_reader mpeg;
        struct flac_reader flac;
        struct ogg_reader ogg;
        struct adts_reader adts;
        struct mp4_reader mp4;
        struct
        {
            uint64_t pos, end;
            uint8_t buf[AUDIO_PCM_FRAMES * 8];
        } pcm;
    } u;
};

/* Reads fd from ms, or the nearest place before it a unit starts at.
   start_ms is then that place, found from the stream itself for WAV, MP4
   (its sample tables), FLAC (frame numbers) and Ogg (page positions),
   which a bisection reaches; MPEG and ADTS frames carry no time: there it
   is ms, the place proportional to it (exact at a constant bit rate) or
   read from the Xing table of contents (256 steps over the file). info
   must outlive the reader. */
void audio_reader_init(struct audio_reader* r, int fd, const struct audio_info* info, uint64_t ms);

/* The next unit: 1, 0 at the end of the audio, -1 on a read error (errno
   set). */
int audio_reader_next(struct audio_reader* r, struct audio_unit* u);

/* The decoder took used bytes of the last unit before going no further
   in it. Vorbis's units are windows of the stream: the next one starts
   there (ogg_reader_used). The other formats ignore it. */
void audio_reader_used(struct audio_reader* r, uint32_t used);

/* The decoder of AUDIO_PCM: the unit's frames from offset on as signed
   16-bit samples, which pcm has room for (AUDIO_PCM_FRAMES * 4 bytes).
   Same results as decoder_unit(). */
int audio_pcm_unit(const struct audio_info* info, const struct audio_unit* u, uint32_t offset, int16_t* pcm,
                   uint32_t* consumed, uint32_t* pcm_bytes);

#endif
