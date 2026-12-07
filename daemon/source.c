#include "source.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "decoder.h"
#include "output.h"
#include "protocol.h"
#include "trace.h"

/* Consecutive frames the decoder may reject before the file is given up:
   a damaged spot is skipped, a file the decoder cannot read is not looped
   over forever. */
#define MAX_BAD_FRAMES 64
/* Calls in a row that give samples without taking bytes before the unit
   is given up: the Vorbis decoder writes 0x1000 bytes a call (1024 stereo
   frames) and says it took a page once it is done with it, and a page may
   hold seconds (ffmpeg makes pages of one second; at 192 kHz, 188
   calls). */
#define MAX_IDLE_CALLS 1024
/* Units refused or left unfinished traced per file: they tell why a file
   does not play. */
#define TRACED_REFUSALS 4
/* Decoder output of one call, at most. */
#define PCM_FRAMES DECODER_MAX_FRAMES
/* Frames converted at a time, and the resampler's output for them at the
   largest ratio (8 kHz to 48 kHz: 6). */
#define RS_PIECE      1152
#define RS_OUT_FRAMES (RS_PIECE * 6 + 2)
/* A grain, and what one decoder call gives once at 48 kHz: the units of
   8 to 12 kHz streams hold at most 1152 frames (6912 at 48 kHz), the
   largest units (FLAC blocks of 8192) come at 16 kHz or more. */
#define FIFO_FRAMES (OUTPUT_GRAIN + 3 * PCM_FRAMES + 8)

/* Clears what belongs to the file, the buffers kept. */
static void clear_file(struct source* s)
{
    struct source_buffers buf = s->buf;
    memset(s, 0, sizeof(*s));
    s->buf = buf;
    s->fd = -1;
}

int source_init(struct source* s)
{
    memset(s, 0, sizeof(*s));
    s->fd = -1;
    s->buf.fifo = malloc(sizeof(float) * 2 * FIFO_FRAMES);
    s->buf.pcm = malloc(DECODER_PCM_BYTES);
    s->buf.conv = malloc(sizeof(float) * 2 * RS_PIECE);
    s->buf.rs_out = malloc(sizeof(float) * 2 * RS_OUT_FRAMES);
    if(s->buf.fifo && s->buf.pcm && s->buf.conv && s->buf.rs_out)
        return 0;
    source_free(s);
    return -1;
}

void source_free(struct source* s)
{
    source_close(s);
    free(s->buf.fifo);
    free(s->buf.pcm);
    free(s->buf.conv);
    free(s->buf.rs_out);
    memset(&s->buf, 0, sizeof(s->buf));
}

void source_close(struct source* s)
{
    if(s->fd < 0)
        return;
    decoder_close(s->dec);
    resampler_free(&s->rs);
    free(s->reader);
    close(s->fd);
    clear_file(s);
}

static int fail(struct source* s, uint32_t site, int32_t code)
{
    source_close(s);
    s->error_site = site;
    s->error = code;
    return -1;
}

int source_open(struct source* s, const char* path, int64_t start_ms)
{
    source_close(s);
    clear_file(s);
    /* O_NONBLOCK: opening a FIFO named .mp3 must not block the thread; it
       changes nothing for a regular file. */
    s->fd = open(path, O_RDONLY | O_NONBLOCK);
    if(s->fd < 0)
    {
        s->error_site = BS_ERR_OPEN;
        s->error = errno;
        return -1;
    }
    struct stat st;
    if(fstat(s->fd, &st) != 0 || !S_ISREG(st.st_mode) || audio_probe_fd(s->fd, &s->info, NULL) != 0)
        return fail(s, BS_ERR_FORMAT, 0);
    s->reader = malloc(sizeof(*s->reader));
    if(!s->reader)
        return fail(s, BS_ERR_READ, ENOMEM);
    int rc = decoder_open(&s->dec, &s->info);
    if(rc < 0)
        return fail(s, BS_ERR_DECODER, rc);
    int64_t dur = (int64_t)s->info.duration_ms;
    if(start_ms < 0 || (dur && start_ms >= dur))
        start_ms = 0;
    audio_reader_init(s->reader, s->fd, &s->info, (uint64_t)start_ms);
    return 0;
}

void source_seek(struct source* s, int64_t ms)
{
    int64_t dur = (int64_t)s->info.duration_ms;
    if(ms < 0)
        ms = 0;
    if(dur && ms > dur - 1000)
        ms = dur > 1000 ? dur - 1000 : 0;
    audio_reader_init(s->reader, s->fd, &s->info, (uint64_t)ms);
    s->has_unit = 0;
    decoder_reset(s->dec);
    resampler_reset(&s->rs);
    s->fifo_frames = 0;
}

/* Builds the resampler for rate when the stream's rate changes. 0, or -1
   with the error set. */
static int ensure_resampler(struct source* s, uint32_t rate)
{
    if(rate == s->rs_rate)
        return 0;
    resampler_free(&s->rs);
    s->rs_rate = 0;
    if(resampler_init(&s->rs, rate, OUTPUT_RATE) != 0)
    {
        s->error_site = BS_ERR_FORMAT;
        s->error = (int32_t)rate;
        return -1;
    }
    s->rs_rate = rate;
    return 0;
}

/* Puts bytes of decoded PCM into the FIFO, resampled. For MP3 and MP2
   stereo or mono is told by the size, for the decoder may give either for
   a mono stream; the other decoders give the stream's channels. */
static void queue_pcm(struct source* s, const struct audio_unit* u, uint32_t bytes)
{
    size_t frames;
    int stereo;
    int mp3 = s->info.codec == AUDIO_MP3 || s->info.codec == AUDIO_MP2;
    if(mp3 && u->samples && bytes == u->samples * 4)
        frames = u->samples, stereo = 1;
    else if(mp3 && u->samples && bytes == u->samples * 2)
        frames = u->samples, stereo = 0;
    else
    {
        stereo = u->channels == 2;
        frames = bytes / (stereo ? 4 : 2);
    }
    if(frames > PCM_FRAMES)
        frames = PCM_FRAMES;
    if(frames)
        s->played = 1;
    const float scale = 1.0f / 32768.0f;
    for(size_t done = 0; done < frames;)
    {
        size_t k = frames - done < RS_PIECE ? frames - done : RS_PIECE;
        /* Never past rs_out or the FIFO: a stream giving more than their
           sizing allows loses the rest of the call. */
        size_t most = resampler_max_out(&s->rs, k);
        if(most > RS_OUT_FRAMES || most > FIFO_FRAMES - s->fifo_frames)
        {
            trace("player: %zu decoded frames dropped, no room", frames - done);
            break;
        }
        const int16_t* in = s->buf.pcm + (stereo ? 2 * done : done);
        for(size_t i = 0; i < k; i++)
        {
            float l = (float)in[stereo ? 2 * i : i] * scale;
            s->buf.conv[2 * i] = l;
            s->buf.conv[2 * i + 1] = stereo ? (float)in[2 * i + 1] * scale : l;
        }
        size_t n = resampler_process(&s->rs, s->buf.conv, k, s->buf.rs_out);
        memcpy(s->buf.fifo + 2 * s->fifo_frames, s->buf.rs_out, sizeof(float) * 2 * n);
        s->fifo_frames += n;
        done += k;
    }
}

/* One decoder call on the current unit, which ends when all its bytes are
   taken, when the decoder neither takes nor gives anything, or when it is
   damaged. A call that gives samples without taking bytes (the Vorbis
   decoder emptying what it holds) is followed by another on the same
   bytes, MAX_IDLE_CALLS times at most. 0, or -1 with the error set. */
static int decode_step(struct source* s)
{
    if(ensure_resampler(s, s->unit.sample_rate) != 0)
        return -1;
    uint32_t used = 0, bytes = 0;
    int rc = decoder_unit(s->dec, &s->unit, s->unit_offset, s->buf.pcm, &used, &bytes);
    if(rc < 0)
    {
        if(s->refused++ < TRACED_REFUSALS)
            trace("player: unit of %u bytes refused at %u: 0x%x", s->unit.size, s->unit_offset, (unsigned)rc);
        s->has_unit = 0;
        audio_reader_used(s->reader, s->unit_offset);
        if(++s->bad_frames > MAX_BAD_FRAMES)
        {
            s->error_site = BS_ERR_DECODER;
            s->error = rc;
            return -1;
        }
        return 0;
    }
    s->bad_frames = 0;
    queue_pcm(s, &s->unit, bytes);
    s->unit_offset += used;
    s->idle_calls = used ? 0 : s->idle_calls + 1;
    if(s->unit_offset >= s->unit.size || (!used && !bytes) || s->idle_calls > MAX_IDLE_CALLS)
    {
        if(s->unit_offset < s->unit.size && s->refused++ < TRACED_REFUSALS)
            trace("player: unit of %u bytes left at %u (%d calls took nothing)", s->unit.size, s->unit_offset,
                  s->idle_calls);
        s->has_unit = 0;
        audio_reader_used(s->reader, s->unit_offset);
    }
    return 0;
}

int source_fill(struct source* s)
{
    while(s->fifo_frames < OUTPUT_GRAIN)
    {
        if(s->has_unit)
        {
            if(decode_step(s) != 0)
                return -1;
            continue;
        }
        int r = audio_reader_next(s->reader, &s->unit);
        if(r < 0)
        {
            s->error_site = BS_ERR_READ;
            s->error = errno;
            return -1;
        }
        if(r == 0)
        {
            if(s->fifo_frames == 0)
                return 0;
            /* The last grain, completed with silence. */
            memset(s->buf.fifo + 2 * s->fifo_frames, 0, sizeof(float) * 2 * (OUTPUT_GRAIN - s->fifo_frames));
            s->fifo_frames = OUTPUT_GRAIN;
            break;
        }
        s->has_unit = 1;
        s->unit_offset = 0;
        s->idle_calls = 0;
    }
    return 1;
}

void source_take_grain(struct source* s)
{
    s->fifo_frames -= OUTPUT_GRAIN;
    memmove(s->buf.fifo, s->buf.fifo + 2 * OUTPUT_GRAIN, sizeof(float) * 2 * s->fifo_frames);
}
