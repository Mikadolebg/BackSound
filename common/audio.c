#include "audio.h"

#include <errno.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "file.h"

static const char* const kExtensions[] = {".mp3", ".wav", ".flac", ".ogg", ".oga", ".opus", ".aac", ".m4a", ".mp2"};

/* The rates the player converts to 48 kHz. Another one (44.101 kHz, say)
   would need a filter of tens of thousands of phases, and one under
   8 kHz more than six output frames per input frame. */
static const uint32_t kRates[] = {8000,  11025, 12000, 16000, 22050,  24000,  32000,
                                  44100, 48000, 64000, 88200, 96000, 176400, 192000};

/* A number of samples at rate as milliseconds, and the reverse. */
static uint64_t ms_of(uint64_t samples, uint32_t rate)
{
    return samples * 1000 / rate;
}

static uint64_t samples_of(uint64_t ms, uint32_t rate)
{
    return ms * rate / 1000;
}

static int usual_rate(uint32_t rate)
{
    for(size_t i = 0; i < sizeof(kRates) / sizeof(kRates[0]); i++)
        if(kRates[i] == rate)
            return 1;
    return 0;
}

size_t audio_name_base(const char* name)
{
    const char* dot = strrchr(name, '.');
    return dot ? (size_t)(dot - name) : strlen(name);
}

int audio_is_name(const char* name)
{
    if(name[0] == '.')
        return 0;
    size_t base = audio_name_base(name);
    if(!base || !name[base])
        return 0;
    for(size_t i = 0; i < sizeof(kExtensions) / sizeof(kExtensions[0]); i++)
        if(!strcasecmp(name + base, kExtensions[i]))
            return 1;
    return 0;
}

static void probe_wav(struct audio_info* info)
{
    const struct wav_info* w = &info->u.wav;
    info->codec = AUDIO_PCM;
    info->channels = w->channels;
    info->sample_rate = w->sample_rate;
    info->bitrate_kbps = (uint32_t)((uint64_t)w->sample_rate * w->block_align * 8 / 1000);
    info->duration_ms = ms_of((w->data_end - w->data_start) / w->block_align, w->sample_rate);
}

static void probe_flac(struct audio_info* info)
{
    const struct flac_info* f = &info->u.flac;
    info->codec = AUDIO_FLAC;
    info->channels = f->channels;
    info->sample_rate = f->sample_rate;
    info->duration_ms = ms_of(f->total_samples, f->sample_rate);
    if(info->duration_ms)
        info->bitrate_kbps = (uint32_t)((f->audio_end - f->audio_start) * 8 / info->duration_ms);
}

static void probe_ogg(struct audio_info* info)
{
    const struct ogg_info* o = &info->u.ogg;
    info->codec = o->codec == OGG_VORBIS ? AUDIO_VORBIS : AUDIO_OPUS;
    info->channels = o->channels;
    info->sample_rate = o->sample_rate;
    info->duration_ms = ms_of(o->total_samples, o->sample_rate);
    if(o->bitrate)
        info->bitrate_kbps = o->bitrate / 1000;
    else if(info->duration_ms)
        info->bitrate_kbps = (uint32_t)((o->audio_end - o->headers_end) * 8 / info->duration_ms);
}

static void probe_adts(struct audio_info* info)
{
    const struct adts_info* a = &info->u.adts;
    info->codec = AUDIO_AAC;
    info->channels = a->first.channels;
    info->sample_rate = a->first.sample_rate;
    info->bitrate_kbps = a->bitrate_kbps;
    info->duration_ms = a->duration_ms;
}

static void probe_mp4(struct audio_info* info, uint64_t size)
{
    const struct mp4_info* m = &info->u.mp4;
    info->codec = AUDIO_AAC_MP4;
    info->channels = m->channels;
    info->sample_rate = m->sample_rate;
    info->duration_ms = m->duration_ms;
    if(m->duration_ms)
        info->bitrate_kbps = (uint32_t)(size * 8 / m->duration_ms);
}

static void probe_mp3(struct audio_info* info)
{
    const struct mp3_info* m = &info->u.mpeg;
    info->codec = m->first.layer == 2 ? AUDIO_MP2 : AUDIO_MP3;
    info->channels = m->first.channels;
    info->sample_rate = m->first.sample_rate;
    info->bitrate_kbps = m->first.bitrate;
    info->duration_ms = m->duration_ms;
}

int audio_probe_fd(int fd, struct audio_info* info, struct audio_tags* tags)
{
    memset(info, 0, sizeof(*info));
    /* The formats told by their first bytes come before MP3, whose frames
       are searched for and could be found by chance in another file. */
    if(wav_probe_fd(fd, &info->u.wav, tags) == 0)
        probe_wav(info);
    else if(flac_probe_fd(fd, &info->u.flac, tags) == 0)
        probe_flac(info);
    else if(ogg_probe_fd(fd, &info->u.ogg, tags) == 0)
        probe_ogg(info);
    else if(mp4_probe_fd(fd, &info->u.mp4, tags) == 0)
    {
        struct stat st;
        probe_mp4(info, fstat(fd, &st) == 0 ? (uint64_t)st.st_size : 0);
    }
    else if(adts_probe_fd(fd, &info->u.adts, tags) == 0)
        probe_adts(info);
    else if(mp3_probe_fd(fd, &info->u.mpeg, tags) == 0)
        probe_mp3(info);
    else
        return -1;
    return usual_rate(info->sample_rate) ? 0 : -1;
}

void audio_reader_init(struct audio_reader* r, int fd, const struct audio_info* info, uint64_t ms)
{
    r->info = info;
    r->fd = fd;
    r->start_ms = ms;
    uint32_t rate = info->sample_rate;
    if(info->codec == AUDIO_PCM)
    {
        const struct wav_info* w = &info->u.wav;
        uint64_t frames = (w->data_end - w->data_start) / w->block_align;
        uint64_t at = samples_of(ms, rate);
        at = at < frames ? at : frames;
        r->u.pcm.pos = w->data_start + at * w->block_align;
        r->u.pcm.end = w->data_end;
        r->start_ms = ms_of(at, rate);
        return;
    }
    if(info->codec == AUDIO_AAC)
    {
        adts_reader_init(&r->u.adts, fd, &info->u.adts, adts_seek_offset(&info->u.adts, ms));
        return;
    }
    if(info->codec == AUDIO_AAC_MP4)
    {
        mp4_reader_init(&r->u.mp4, fd, &info->u.mp4, ms);
        r->start_ms = ms_of((uint64_t)r->u.mp4.sample * ADTS_BLOCK_SAMPLES, rate);
        return;
    }
    if(info->codec == AUDIO_VORBIS || info->codec == AUDIO_OPUS)
    {
        ogg_reader_init(&r->u.ogg, fd, &info->u.ogg, samples_of(ms, rate));
        r->start_ms = ms_of(r->u.ogg.start_sample, rate);
        return;
    }
    if(info->codec == AUDIO_FLAC)
    {
        r->start_ms = ms_of(flac_reader_seek(&r->u.flac, fd, &info->u.flac, samples_of(ms, rate)), rate);
        return;
    }
    mp3_reader_init(&r->u.mpeg, fd, mp3_seek_offset(&info->u.mpeg, ms), info->u.mpeg.audio_end);
}

static int next_pcm(struct audio_reader* r, struct audio_unit* u)
{
    const struct wav_info* w = &r->info->u.wav;
    uint64_t left = (r->u.pcm.end - r->u.pcm.pos) / w->block_align;
    size_t frames = left < AUDIO_PCM_FRAMES ? (size_t)left : AUDIO_PCM_FRAMES;
    if(!frames)
        return 0;
    errno = 0;
    size_t got = file_pread(r->fd, r->u.pcm.buf, frames * w->block_align, r->u.pcm.pos);
    /* Short without an error: the file got shorter since it was looked
       at, so this is its end. */
    if(got < w->block_align)
        return errno ? -1 : 0;
    frames = got / w->block_align;
    r->u.pcm.pos += frames * w->block_align;
    u->data = r->u.pcm.buf;
    u->size = (uint32_t)(frames * w->block_align);
    u->samples = (uint32_t)frames;
    u->sample_rate = w->sample_rate;
    u->channels = w->channels;
    return 1;
}

int audio_reader_next(struct audio_reader* r, struct audio_unit* u)
{
    if(r->info->codec == AUDIO_PCM)
        return next_pcm(r, u);
    if(r->info->codec == AUDIO_AAC)
    {
        struct adts_header h;
        int rc = adts_reader_next(&r->u.adts, &u->data, &h);
        u->size = h.bytes;
        u->samples = h.samples;
        u->sample_rate = h.sample_rate;
        u->channels = h.channels;
        return rc;
    }
    if(r->info->codec == AUDIO_AAC_MP4)
    {
        int rc = mp4_reader_next(&r->u.mp4, &u->data, &u->size);
        u->samples = ADTS_BLOCK_SAMPLES;
        u->sample_rate = r->info->sample_rate;
        u->channels = r->info->channels;
        return rc;
    }
    if(r->info->codec == AUDIO_VORBIS || r->info->codec == AUDIO_OPUS)
    {
        int rc = ogg_reader_next(&r->u.ogg, &u->data, &u->size, &u->samples);
        u->sample_rate = r->info->sample_rate;
        u->channels = r->info->channels;
        return rc;
    }
    if(r->info->codec == AUDIO_FLAC)
    {
        int rc = flac_reader_next(&r->u.flac, &u->data, &u->size, &u->samples);
        u->sample_rate = r->info->sample_rate;
        u->channels = r->info->channels;
        return rc;
    }
    struct mp3_header h;
    const uint8_t* frame;
    const struct mp3_header* first = &r->info->u.mpeg.first;
    int rc;
    /* A frame of another rate or layer than the stream's (a false sync, or
       another stream glued on) is skipped: its decoder is not the one
       opened, and the converter would be rebuilt for each such frame. */
    while((rc = mp3_reader_next(&r->u.mpeg, &h, &frame)) > 0 &&
          (h.sample_rate != first->sample_rate || h.layer != first->layer))
        ;
    if(rc <= 0)
        return rc;
    u->data = frame;
    u->size = h.bytes;
    u->samples = h.samples;
    u->sample_rate = h.sample_rate;
    u->channels = h.channels;
    return 1;
}

void audio_reader_used(struct audio_reader* r, uint32_t used)
{
    if(r->info->codec == AUDIO_VORBIS)
        ogg_reader_used(&r->u.ogg, used);
}

int audio_pcm_unit(const struct audio_info* info, const struct audio_unit* u, uint32_t offset, int16_t* pcm,
                   uint32_t* consumed, uint32_t* pcm_bytes)
{
    const struct wav_info* w = &info->u.wav;
    size_t frames = offset < u->size ? (u->size - offset) / w->block_align : 0;
    if(frames > AUDIO_PCM_FRAMES)
        frames = AUDIO_PCM_FRAMES;
    wav_to_s16(w, u->data + offset, frames, pcm);
    *consumed = (uint32_t)(frames * w->block_align);
    *pcm_bytes = (uint32_t)(frames * w->channels * 2);
    return 0;
}
