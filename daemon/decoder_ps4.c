#include "decoder.h"

#include <stdlib.h>
#include <string.h>

#include <orbis/Sysmodule.h>

#include "trace.h"

/* libSceAudiodec, the decoders of the audio coprocessor (sceAjm) the
   system's BGM player (BgmPlayerCore, started by the Music Core Server,
   NPXS21007) uses: the calling thread waits, the CPU cores are not used.

   The SDK structures are not public. These layouts and rules were read in
   libSceAudiodec.sprx of firmware 10.50 (sceAudiodecCreateDecoder,
   sceAudiodecDecode and the handlers of each type) and checked on the
   console:
   - a decoder is made from four pointers: a parameter block and a stream
     information block, each its own size per type, and the input and
     output buffers, described by 0x18-byte blocks (size, address, byte
     count) whose counts come back as what was consumed and written;
   - the information block holds the coprocessor's result of the last call;
   - MP3 is type 2 (sceAjm codec 0): parameter {8, 1 = 16-bit output},
     information 0x14 bytes, result at +0x10; one call takes one frame (at
     most 0x5a1 bytes) and writes at most 0x2400 bytes;
   - FLAC is type 10 (codec 20): parameter 0x48 bytes made of STREAMINFO
     (block and frame sizes, rate, channels - 1, bits - 1, total samples,
     MD5), information 0x1c bytes, result at +0x18; one call takes one
     frame (at most 0x1000f bytes) and writes 16-bit samples, even from a
     24-bit stream, but wants room for 32-bit ones then (DECODER_PCM_BYTES;
     its result says 0x10, which the library turns into 0x807f0012);
   - Vorbis is type 7 (codec 14): parameter {0xc, 1, 0}, information 0x28
     bytes, result at +0x24; it reads the Ogg stream's bytes themselves,
     at most 0x3000 bytes a call, as a flow: its first call took both
     header pages; then it writes at most 0x1000 bytes a call, taking a
     page only with its last samples. Given one page a call, the header
     page alone first, nothing came out, and a piece of a page longer
     than 0x3000 bytes is refused (0x807f0000; both seen on the console):
     it gets windows of whole pages that fit (common/ogg.h);
   - AAC is type 3: for a process like this one, which is not a game, the
     library takes codec 11 ("MPEG4 AAC Decoder for No game"; codec 2 is
     refused, seen on the console); parameter 0x20 bytes {0x20, 1, header
     type 1 (ADTS), rate index, channels, SBR 0, 0, 0}, information 0x14
     bytes, result at +0x10; one call takes one ADTS frame (at most 0x1867
     bytes) and writes at most 0x8000 bytes; the first two frames give
     nothing (the decoder's start);
   - MP2 is type 6 (codec 9, "MPEG2 BC Decoder"): parameter {0x14, 1, 0,
     0, 0}, information 0x40 bytes, result at +0x2c; one call takes one
     frame (at most 0x1000 bytes) and writes 16-bit samples, 0x9000 bytes
     at most.
   Opus goes to the coprocessor without the library (libSceOpusDec, which
   drives it, exports its functions under numbers only): a context of its
   own with codec 21 alone registered (a context with every codec makes
   every job fail, seen on the console), an instance of (channels << 3) | 1,
   an initialising job {48000, 0, 0, 0, 0, 0}, then one job per packet,
   whose result block (0x40 bytes) holds the result, the bytes consumed and
   the bytes written. */
#define TYPE_MP3           2
#define TYPE_AAC           3
#define TYPE_MP2           6
#define TYPE_VORBIS        7
#define TYPE_FLAC          10
#define AJM_OPUS           21
#define AJM_JOB_INIT       0x4001ULL
#define AJM_JOB_DECODE     0xc00000000801ULL
#define AJM_PRIORITY       0x28
#define AJM_WAIT_FOREVER   0xffffffffu
#define WORD_16BIT         1
#define SYSMODULE_AUDIODEC 0x0088
#define TRACED_FAILURES    4    /* failed calls traced per decoder */
#define PARAM_WORDS        0x12 /* the largest parameter block: FLAC's */
#define INFO_WORDS         0x10 /* the largest information block */

struct audiodec_buffer
{
    uint32_t size; /* sizeof(struct audiodec_buffer) */
    uint32_t reserved0;
    const void* addr;
    uint32_t bytes; /* in: available; out: consumed or written */
    uint32_t reserved1;
};

struct audiodec_ctrl
{
    void* param;
    void* info;
    struct audiodec_buffer* au;
    struct audiodec_buffer* pcm;
};

_Static_assert(sizeof(struct audiodec_buffer) == 0x18, "buffer block");
_Static_assert(DECODER_PCM_BYTES >= DECODER_MAX_FRAMES * 2 * 4, "room for a FLAC block of 32-bit samples");
_Static_assert(VORBIS_WINDOW <= 0x3000, "the Vorbis decoder's input");

int sceAudiodecInitLibrary(uint32_t type);
int sceAudiodecCreateDecoder(struct audiodec_ctrl* ctrl, uint32_t type);
int sceAudiodecDecode(int handle, struct audiodec_ctrl* ctrl);
int sceAudiodecClearContext(int handle);
int sceAudiodecDeleteDecoder(int handle);

int sceAjmInitialize(int64_t reserved, uint32_t* ctx);
int sceAjmFinalize(uint32_t ctx);
int sceAjmModuleRegister(uint32_t ctx, uint32_t codec, int64_t reserved);
int sceAjmInstanceCreate(uint32_t ctx, uint32_t codec, uint64_t flags, uint32_t* inst);
int sceAjmInstanceDestroy(uint32_t ctx, uint32_t inst);
void* sceAjmBatchJobControlBufferRa(void* batch, uint32_t inst, uint64_t flags, const void* in, size_t in_size,
                                    void* out, size_t out_size, void* ret);
void* sceAjmBatchJobRunBufferRa(void* batch, uint32_t inst, uint64_t flags, const void* in, size_t in_size, void* out,
                                size_t out_size, void* result, size_t result_size, void* ret);
int sceAjmBatchStartBuffer(uint32_t ctx, const void* batch, size_t size, int priority, void* error, uint32_t* id);
int sceAjmBatchWait(uint32_t ctx, uint32_t id, uint32_t timeout, void* error);

/* What a decoding job leaves. */
struct ajm_result
{
    int32_t result;
    int32_t internal;
    uint32_t consumed;
    uint32_t written;
    uint8_t rest[0x30];
};

/* What a failed batch says. */
struct ajm_error
{
    int32_t code;
    int32_t reserved;
    const void* job;
    uint32_t offset;
    uint32_t reserved2;
    const void* ra;
};

/* A type of the library. */
struct kind
{
    uint8_t codec;       /* enum audio_codec */
    uint32_t type;       /* of sceAudiodecCreateDecoder */
    uint32_t info_bytes; /* of the information block */
    uint32_t result_at;  /* the coprocessor's result in it */
    uint32_t max_in;     /* input bytes one call takes */
};

static const struct kind kKinds[] = {
    {AUDIO_MP3, TYPE_MP3, 0x14, 0x10, MP3_MAX_FRAME},
    {AUDIO_FLAC, TYPE_FLAC, 0x1c, 0x18, FLAC_MAX_FRAME},
    {AUDIO_VORBIS, TYPE_VORBIS, 0x28, 0x24, VORBIS_WINDOW},
    {AUDIO_AAC, TYPE_AAC, 0x14, 0x10, ADTS_MAX_FRAME},
    {AUDIO_MP2, TYPE_MP2, 0x40, 0x2c, 0x1000},
    {AUDIO_AAC_MP4, TYPE_AAC, 0x14, 0x10, ADTS_MAX_FRAME},
};

struct decoder
{
    const struct audio_info* stream;
    const struct kind* kind; /* NULL for PCM and Opus */
    int handle;
    uint32_t ajm_ctx;        /* Opus: its context and instance */
    uint32_t ajm_inst;
    uint32_t skip;           /* Opus: samples still to drop (pre-skip) */
    uint32_t param[PARAM_WORDS];
    uint32_t info[INFO_WORDS];
    struct audiodec_buffer au;
    struct audiodec_buffer pcm;
    struct audiodec_ctrl ctrl;
    int traced;              /* failed calls traced */
};

int decoder_global_init(void)
{
    /* The library is a needed module of the service, loaded with it; the
       explicit load, as the system's player makes it, only takes a
       reference, and its result is traced, not fatal. */
    int rc = sceSysmoduleLoadModule(SYSMODULE_AUDIODEC);
    trace("decoder: library 0x%x", (unsigned)rc);
    /* Each type registers its codec with the coprocessor, once (AAC serves
       two formats). A type that fails leaves its files unplayable, as
       decoder_open() will say. */
    int first_error = 0;
    for(size_t i = 0; i < sizeof(kKinds) / sizeof(kKinds[0]); i++)
    {
        int done = 0;
        for(size_t j = 0; j < i; j++)
            done |= kKinds[j].type == kKinds[i].type;
        if(done)
            continue;
        int r = sceAudiodecInitLibrary(kKinds[i].type);
        trace("decoder: type %u registered 0x%x", kKinds[i].type, (unsigned)r);
        if(r < 0 && !first_error)
            first_error = r;
    }
    return first_error;
}

/* FLAC's parameter block, from STREAMINFO. */
static void flac_param(uint32_t* p, const struct flac_info* f)
{
    const uint8_t* s = f->streaminfo;
    p[0] = 0x48;
    p[1] = WORD_16BIT;
    p[5] = f->min_block;
    p[6] = f->max_block;
    p[7] = f->min_frame;
    p[8] = f->max_frame;
    p[9] = f->sample_rate;
    p[10] = f->channels - 1u;
    p[11] = f->bits - 1u;
    memcpy(p + 12, &f->total_samples, 8);
    memcpy(p + 14, s + 18, 16);
}

/* Runs one job on the Opus instance and waits for it. 0 or the error. */
static int ajm_job(struct decoder* d, int decode, const void* in, size_t in_size, void* out, size_t out_size,
                   void* result, size_t result_size)
{
    _Alignas(16) uint8_t batch[0x80];
    struct ajm_error error;
    uint32_t id = 0;
    memset(batch, 0, sizeof(batch));
    memset(&error, 0, sizeof(error));
    if(decode)
        sceAjmBatchJobRunBufferRa(batch, d->ajm_inst, AJM_JOB_DECODE, in, in_size, out, out_size, result,
                                  result_size, __builtin_return_address(0));
    else
        sceAjmBatchJobControlBufferRa(batch, d->ajm_inst, AJM_JOB_INIT, in, in_size, out, out_size,
                                      __builtin_return_address(0));
    int rc = sceAjmBatchStartBuffer(d->ajm_ctx, batch, decode ? 0x50 : 0x40, AJM_PRIORITY, &error, &id);
    if(!rc)
        rc = sceAjmBatchWait(d->ajm_ctx, id, AJM_WAIT_FOREVER, &error);
    if(rc)
        trace("decoder: Opus job 0x%x, error 0x%x", (unsigned)rc, (unsigned)error.code);
    return rc;
}

static int opus_init(struct decoder* d)
{
    const uint32_t init[6] = {OPUS_RATE, 0, 0, 0, 0, 0};
    int32_t result[2] = {0, 0};
    int rc = ajm_job(d, 0, init, sizeof(init), result, sizeof(result), NULL, 0);
    return rc ? rc : result[0];
}

static int opus_open(struct decoder* d)
{
    int rc = sceAjmInitialize(0, &d->ajm_ctx);
    if(!rc)
        rc = sceAjmModuleRegister(d->ajm_ctx, AJM_OPUS, 0);
    if(!rc)
        rc = sceAjmInstanceCreate(d->ajm_ctx, AJM_OPUS, (uint64_t)d->stream->channels << 3 | 1, &d->ajm_inst);
    if(!rc)
        rc = opus_init(d);
    d->skip = d->stream->u.ogg.pre_skip;
    if(rc)
        trace("decoder: Opus refused 0x%x", (unsigned)rc);
    return rc;
}

static void opus_close(struct decoder* d)
{
    if(d->ajm_inst)
        sceAjmInstanceDestroy(d->ajm_ctx, d->ajm_inst);
    if(d->ajm_ctx)
        sceAjmFinalize(d->ajm_ctx);
}

/* A decoder of the library, for the stream's type. */
static int audiodec_open(struct decoder* d)
{
    const struct audio_info* info = d->stream;
    memset(d->param, 0, sizeof(d->param));
    memset(d->info, 0, sizeof(d->info));
    if(info->codec == AUDIO_FLAC)
        flac_param(d->param, &info->u.flac);
    else if(info->codec == AUDIO_AAC || info->codec == AUDIO_AAC_MP4)
    {
        d->param[0] = 0x20;
        d->param[1] = WORD_16BIT;
        d->param[2] = 1; /* ADTS */
        d->param[4] = info->channels;
    }
    else
    {
        d->param[0] = info->codec == AUDIO_VORBIS ? 0xc : info->codec == AUDIO_MP2 ? 0x14 : 8;
        d->param[1] = WORD_16BIT;
    }
    d->info[0] = d->kind->info_bytes;
    d->au.size = sizeof(d->au);
    d->pcm.size = sizeof(d->pcm);
    d->ctrl.param = d->param;
    d->ctrl.info = d->info;
    d->ctrl.au = &d->au;
    d->ctrl.pcm = &d->pcm;
    int h = sceAudiodecCreateDecoder(&d->ctrl, d->kind->type);
    if(h < 0)
    {
        trace("decoder: type %u refused 0x%x", d->kind->type, (unsigned)h);
        return h;
    }
    d->handle = h;
    return 0;
}

int decoder_open(struct decoder** out, const struct audio_info* info)
{
    const struct kind* kind = NULL;
    for(size_t i = 0; i < sizeof(kKinds) / sizeof(kKinds[0]); i++)
        if(kKinds[i].codec == info->codec)
            kind = &kKinds[i];
    if(!kind && info->codec != AUDIO_PCM && info->codec != AUDIO_OPUS)
        return -1;
    struct decoder* d = calloc(1, sizeof(*d));
    if(!d)
        return -1;
    d->stream = info;
    d->kind = kind;
    d->handle = -1;
    int rc = kind ? audiodec_open(d) : info->codec == AUDIO_OPUS ? opus_open(d) : 0;
    if(rc)
    {
        decoder_close(d);
        return rc < 0 ? rc : -1;
    }
    *out = d;
    return 0;
}

void decoder_close(struct decoder* d)
{
    if(!d)
        return;
    if(d->handle >= 0)
        sceAudiodecDeleteDecoder(d->handle);
    opus_close(d);
    free(d);
}

/* One Opus packet: 16-bit samples at 48 kHz, the pre-skip dropped. */
static int opus_unit(struct decoder* d, const struct audio_unit* u, uint32_t offset, int16_t* pcm, uint32_t* consumed,
                     uint32_t* pcm_bytes)
{
    struct ajm_result r;
    memset(&r, 0, sizeof(r));
    uint32_t size = offset < u->size ? u->size - offset : 0;
    uint32_t cap = OPUS_MAX_SAMPLES * d->stream->channels * 2;
    int rc = ajm_job(d, 1, u->data + offset, size, pcm, cap, &r, sizeof(r));
    if(rc)
        return rc;
    if(r.result < 0)
        return r.result;
    uint32_t frame = d->stream->channels * 2u, written = r.written > cap ? cap : r.written;
    uint32_t drop = d->skip * frame < written ? d->skip * frame : written - written % frame;
    if(drop)
    {
        memmove(pcm, (uint8_t*)pcm + drop, written - drop);
        d->skip -= drop / frame;
    }
    *consumed = size;
    *pcm_bytes = written - drop;
    return 0;
}

int decoder_unit(struct decoder* d, const struct audio_unit* u, uint32_t offset, int16_t* pcm, uint32_t* consumed,
                 uint32_t* pcm_bytes)
{
    if(d->stream->codec == AUDIO_OPUS)
        return opus_unit(d, u, offset, pcm, consumed, pcm_bytes);
    if(!d->kind)
        return audio_pcm_unit(d->stream, u, offset, pcm, consumed, pcm_bytes);
    uint32_t size = offset < u->size ? u->size - offset : 0;
    int32_t* result = (int32_t*)((uint8_t*)d->info + d->kind->result_at);
    d->au.addr = u->data + offset;
    d->au.bytes = size > d->kind->max_in ? d->kind->max_in : size;
    d->pcm.addr = pcm;
    d->pcm.bytes = DECODER_PCM_BYTES;
    *result = 0;
    int rc = sceAudiodecDecode(d->handle, &d->ctrl);
    /* The library says 0x807f0000 for any failure of the job: the
       coprocessor's own code, in the information block, tells which. */
    if(rc < 0 && d->traced++ < TRACED_FAILURES)
        trace("decoder: type %u call refused 0x%x, coprocessor 0x%x", d->kind->type, (unsigned)rc, (unsigned)*result);
    if(rc < 0)
        return rc;
    /* The library already turns a failed job into a negative return; the
       coprocessor's own result is checked as well. */
    if(*result < 0)
        return *result;
    *consumed = d->au.bytes;
    *pcm_bytes = d->pcm.bytes > DECODER_PCM_BYTES ? DECODER_PCM_BYTES : d->pcm.bytes;
    return 0;
}

void decoder_reset(struct decoder* d)
{
    if(d->stream->codec == AUDIO_OPUS)
    {
        int rc = opus_init(d);
        if(rc)
            trace("decoder: Opus reset 0x%x", (unsigned)rc);
        d->skip = 0;
    }
    else if(d->stream->codec == AUDIO_VORBIS)
    {
        /* The pages of the headers come again: a decoder that reads them
           from the start. */
        sceAudiodecDeleteDecoder(d->handle);
        d->handle = -1;
        audiodec_open(d);
    }
    else if(d->handle >= 0)
        sceAudiodecClearContext(d->handle);
}
