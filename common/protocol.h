#ifndef BACKSOUND_PROTOCOL_H
#define BACKSOUND_PROTOCOL_H

#include <stdint.h>

/* Messages between the app and the service over a local stream socket
   (BS_SOCKET). Both programs are built from these sources, so the
   structures travel as they are; magic and version reject anything else.
   The app sends bs_request; the service answers BS_CMD_STATUS and pushes
   a bs_status whenever its state changes, and once per second of
   playback. The sound goes to the background (BGM) port, the only one the
   system lets a background process be heard on (daemon/output.h). */
#define BS_MAGIC    0x444e5342u /* "BSND" */
#define BS_VERSION  6u
#define BS_PATH_MAX 1024

/* How far a jump back or forward goes, in seconds: two settings of the
   app, which the page follows. */
#define BS_SEEK_STEP_MIN     1
#define BS_SEEK_STEP_MAX     600
#define BS_SEEK_STEP_DEFAULT 10

enum bs_command
{
    BS_CMD_PLAY = 1,     /* path: file to play; arg: start position in ms */
    BS_CMD_TOGGLE_PAUSE, /* pause, resume, or replay the last file */
    BS_CMD_STOP,
    BS_CMD_SEEK,         /* arg: relative move in ms */
    BS_CMD_SKIP,         /* arg: +1 next file of the folder, -1 previous */
    BS_CMD_VOLUME,       /* arg: 0 to 100 */
    BS_CMD_REPEAT,       /* arg: enum bs_repeat */
    BS_CMD_WEB,          /* arg: 1 starts the remote control page, 0 stops it */
    BS_CMD_STATUS,       /* asks for a status at once */
    BS_CMD_QUIT,         /* stops playback and ends the service */
    BS_CMD_MIC,          /* arg: 1 takes a computer's microphone (daemon/mic.h), 0 no longer */
    BS_CMD_MIC_MUTE,     /* arg: 1 mutes the microphone, 0 lets it be heard */
    BS_CMD_MIC_VOLUME,   /* arg: 0 to 100 */
    BS_CMD_LANG,         /* arg: the console's number of the page's language (common/i18n.h) */
    BS_CMD_SEEK_STEPS    /* arg: the jump back in seconds in the low 16 bits, forward in the high 16 */
};

enum bs_state
{
    BS_STATE_STOPPED,
    BS_STATE_PLAYING,
    BS_STATE_PAUSED
};

enum bs_repeat
{
    BS_REPEAT_OFF,    /* the rest of the folder, then stop */
    BS_REPEAT_TRACK,
    BS_REPEAT_FOLDER
};

/* Where the last error came from: the app words its message from it. */
enum bs_error_site
{
    BS_ERR_NONE,
    BS_ERR_OPEN,      /* the file could not be opened */
    BS_ERR_FORMAT,    /* not audio the service reads, or at a rate it does not convert */
    BS_ERR_READ,
    BS_ERR_DECODER,   /* the audio coprocessor refused the file */
    BS_ERR_AUDIO_OUT  /* the audio port refused or failed */
};

struct bs_request
{
    uint32_t magic;
    uint32_t version;
    uint32_t command; /* enum bs_command */
    int32_t arg;
    char path[BS_PATH_MAX];
};

struct bs_status
{
    uint32_t magic;
    uint32_t version;
    uint32_t seq;          /* increases with every status sent */
    uint32_t pid;          /* of the service */
    uint32_t state;        /* enum bs_state */
    uint32_t repeat;       /* enum bs_repeat */
    uint32_t volume;       /* 0 to 100 */
    uint32_t sample_rate;  /* of the file */
    uint32_t bitrate_kbps; /* of its first frame */
    uint32_t channels;
    int64_t position_ms;
    int64_t duration_ms;   /* 0 when unknown */
    int32_t error;         /* code of the last error, 0 if none */
    uint32_t error_site;   /* enum bs_error_site */
    uint32_t web_port;     /* of the remote control page, 0 when it is off */
    uint32_t mic_enabled;  /* the microphone setting */
    uint32_t mic_live;     /* a computer sends its microphone */
    uint32_t mic_muted;
    uint32_t mic_volume;   /* 0 to 100 */
    uint32_t seek_back_s;  /* the jumps, BS_SEEK_STEP_MIN to BS_SEEK_STEP_MAX */
    uint32_t seek_forward_s;
    char path[BS_PATH_MAX];
};

#endif
