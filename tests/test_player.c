/* The playback engine with the fake decoder and output: whole files,
   folder order and repeat, pause, seek, skip and the error paths.

   usage: test_player DATA_DIR */
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fcntl.h>

#include "check.h"
#include "fake.h"
#include "helpers.h"
#include "mic.h"
#include "mp3.h"
#include "output.h"
#include "player.h"

/* Polling step and limit of the waits below (the tests' own clock). */
#define STEP_US    2000
#define TIMEOUT_US 20000000

static const char* g_data;
static char g_dir[256];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_notified;

static void on_notify(void* ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    g_notified++;
    pthread_mutex_unlock(&g_lock);
}

static int notified(void)
{
    pthread_mutex_lock(&g_lock);
    int n = g_notified;
    pthread_mutex_unlock(&g_lock);
    return n;
}

static void copy(const char* from, const char* to)
{
    char src[512], dst[512];
    snprintf(src, sizeof(src), "%s/%s", g_data, from);
    snprintf(dst, sizeof(dst), "%s/%s", g_dir, to);
    copy_file(src, dst);
}

/* The tags and the Xing frame of `from`, without any audio frame. */
static void copy_head(const char* from, const char* to)
{
    char src[512], dst[512];
    snprintf(src, sizeof(src), "%s/%s", g_data, from);
    snprintf(dst, sizeof(dst), "%s/%s", g_dir, to);
    int fd = open(src, O_RDONLY);
    struct mp3_info info;
    CHECK(fd >= 0 && mp3_probe_fd(fd, &info, NULL) == 0 && info.header_frame);
    size_t n = (size_t)(info.audio_start + info.first.bytes);
    char* buf = malloc(n);
    CHECK(pread(fd, buf, n, 0) == (ssize_t)n);
    close(fd);
    FILE* f = fopen(dst, "wb");
    fwrite(buf, 1, n, f);
    fclose(f);
    free(buf);
}

static void path_of(char* out, const char* name)
{
    snprintf(out, BS_PATH_MAX, "%s/%s", g_dir, name);
}

/* Waits until the status satisfies pred; 1 when it did. */
static int wait_for(struct player* p, int (*pred)(const struct bs_status*, const void*), const void* arg,
                    struct bs_status* st)
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        player_status(p, st);
        if(pred(st, arg))
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

static int is_state(const struct bs_status* st, const void* arg)
{
    return st->state == *(const uint32_t*)arg;
}

static int is_playing_path(const struct bs_status* st, const void* arg)
{
    return st->state == BS_STATE_PLAYING && !strcmp(st->path, (const char*)arg);
}

static int position_at_least(const struct bs_status* st, const void* arg)
{
    return st->position_ms >= *(const int64_t*)arg;
}

static const uint32_t kStopped = BS_STATE_STOPPED, kPlaying = BS_STATE_PLAYING, kPaused = BS_STATE_PAUSED;

static struct player* start_player(uint32_t repeat)
{
    struct player_settings s = {100, repeat, BS_SEEK_STEP_DEFAULT, BS_SEEK_STEP_DEFAULT};
    struct player* p;
    CHECK_EQ_INT(player_create(&p, &s, on_notify, NULL), 0);
    return p;
}

/* A whole file: its length at 48 kHz, a clean 1 kHz sine, then stop. */
static void test_whole_file(void)
{
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 0);
    fake_output_reset();
    struct player* p = start_player(BS_REPEAT_OFF);
    char a[BS_PATH_MAX];
    path_of(a, "only/a.mp3");
    int before = notified();
    player_request(p, BS_CMD_PLAY, 0, a);
    struct bs_status st;
    CHECK(wait_for(p, is_playing_path, a, &st));
    CHECK(wait_for(p, is_state, &kStopped, &st));
    CHECK(notified() - before >= 4); /* start, three seconds, stop */
    CHECK_EQ_INT(st.error_site, BS_ERR_NONE);
    /* 3 s of sine; the frame count includes the encoder's delay and
       padding, and the last grain is completed with silence. */
    size_t frames = fake_output_frames();
    double seconds = (double)frames / OUTPUT_RATE;
    printf("  whole file: %zu frames (%.3f s), %ld frames decoded\n", frames, seconds, fake_decoder_frames());
    CHECK(seconds > 3.0 && seconds < 3.1);
    static float out[2 * 48000];
    size_t n = fake_output_copy(out, 48000);
    CHECK_EQ_INT(n, 48000);
    /* Zero crossings of the left channel over the second half-second
       (past the filter's start): 1000 per half-second for 1 kHz. */
    int crossings = 0;
    double peak = 0;
    for(size_t i = 24000; i < 48000; i++)
    {
        if((out[2 * i - 2] < 0) != (out[2 * i] < 0))
            crossings++;
        peak = fmax(peak, fabs(out[2 * i]));
    }
    CHECK(crossings >= 998 && crossings <= 1002);
    CHECK(fabs(peak - 0.5) < 0.01);
    CHECK_EQ_INT(fake_output_open_ports(), 0);
    player_destroy(p);
}

/* The other formats, at 44.1 kHz and at 96 kHz (halved before the
   filter): their length at 48 kHz and the tone of their left channel, the
   file's own 440 Hz for WAV, whose samples need no decoder, the fake
   decoder's 1 kHz for FLAC, with its blocks of up to 8192 samples. */
static void test_formats(void)
{
    static const struct
    {
        const char* name;
        double seconds;
        int crossings; /* in 0.25 s */
    } files[] = {{"wav16/s16.wav", 1.5, 220},   {"wav96/f32.wav", 0.5, 220}, {"flac16/s16.flac", 1.5, 500},
                 {"flac96/s24.flac", 0.5, 500}, {"ogg/sine.ogg", 1.5, 500},  {"opus/sine.opus", 1.5, 500},
                 {"aac/sine.aac", 1.5, 500},    {"m4a/sine.m4a", 1.5, 500},
                 {"mp2/sine.mp2", 1.5, 500}};
    for(size_t f = 0; f < sizeof(files) / sizeof(files[0]); f++)
    {
        fake_decoder_set(0, 0, 0);
        fake_output_set(0, 0);
        fake_output_reset();
        struct player* p = start_player(BS_REPEAT_OFF);
        char a[BS_PATH_MAX];
        path_of(a, files[f].name);
        player_request(p, BS_CMD_PLAY, 0, a);
        struct bs_status st;
        CHECK(wait_for(p, is_playing_path, a, &st));
        CHECK(wait_for(p, is_state, &kStopped, &st));
        CHECK_EQ_INT(st.error_site, BS_ERR_NONE);
        double seconds = (double)fake_output_frames() / OUTPUT_RATE;
        static float out[2 * 48000];
        size_t n = fake_output_copy(out, 48000);
        int crossings = 0;
        for(size_t i = 4801; i < 4800 + 12000 && i < n; i++)
            crossings += (out[2 * i - 2] < 0) != (out[2 * i] < 0);
        printf("  %s: %.3f s, %d crossings in 0.25 s\n", files[f].name, seconds, crossings);
        CHECK(seconds >= files[f].seconds && seconds < files[f].seconds + 0.1);
        CHECK(crossings >= files[f].crossings - 2 && crossings <= files[f].crossings + 2);
        player_destroy(p);
    }
}

/* REPEAT_OFF plays the rest of the folder in order, then stops;
   REPEAT_FOLDER goes around; REPEAT_TRACK replays the same file. */
static void test_folder_and_repeat(void)
{
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 0);
    char a[BS_PATH_MAX], b[BS_PATH_MAX], c[BS_PATH_MAX];
    path_of(a, "dir/A.mp3");
    path_of(b, "dir/b.mp3");
    path_of(c, "dir/c.mp3");
    struct bs_status st;

    struct player* p = start_player(BS_REPEAT_OFF);
    player_request(p, BS_CMD_PLAY, 0, b);
    CHECK(wait_for(p, is_playing_path, b, &st));
    CHECK(wait_for(p, is_playing_path, c, &st));
    CHECK(wait_for(p, is_state, &kStopped, &st));
    player_destroy(p);

    p = start_player(BS_REPEAT_FOLDER);
    player_request(p, BS_CMD_PLAY, 0, c);
    CHECK(wait_for(p, is_playing_path, c, &st));
    CHECK(wait_for(p, is_playing_path, a, &st));
    player_request(p, BS_CMD_STOP, 0, NULL);
    CHECK(wait_for(p, is_state, &kStopped, &st));
    player_destroy(p);

    fake_output_set(0, 1000);
    p = start_player(BS_REPEAT_TRACK);
    player_request(p, BS_CMD_PLAY, 0, a);
    int64_t late = 2000;
    CHECK(wait_for(p, position_at_least, &late, &st));
    /* Back to the start of the same file after its end. */
    int looped = 0;
    for(int t = 0; t < TIMEOUT_US && !looped; t += STEP_US)
    {
        player_status(p, &st);
        looped = st.position_ms < 1000 && !strcmp(st.path, a) && st.state == BS_STATE_PLAYING;
        usleep(STEP_US);
    }
    CHECK(looped);
    player_destroy(p);
}

static int playing_state_is(int want)
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        if(fake_output_playing() == want)
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

/* The media bus is told when the service plays, as the system's BGM player
   does: on at play, off at pause, on again, off at stop; nothing at start. */
static void test_playing_state(void)
{
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 20000); /* about real time: the file outlasts the test */
    fake_output_reset();
    struct player* p = start_player(BS_REPEAT_OFF);
    usleep(30000);
    CHECK_EQ_INT(fake_output_playing_calls(), 0);
    char c[BS_PATH_MAX];
    path_of(c, "dir/c.mp3");
    struct bs_status st;
    player_request(p, BS_CMD_PLAY, 0, c);
    CHECK(wait_for(p, is_state, &kPlaying, &st));
    CHECK(playing_state_is(1));
    player_request(p, BS_CMD_TOGGLE_PAUSE, 0, NULL);
    CHECK(wait_for(p, is_state, &kPaused, &st));
    CHECK(playing_state_is(0));
    player_request(p, BS_CMD_TOGGLE_PAUSE, 0, NULL);
    CHECK(wait_for(p, is_state, &kPlaying, &st));
    CHECK(playing_state_is(1));
    player_request(p, BS_CMD_STOP, 0, NULL);
    CHECK(wait_for(p, is_state, &kStopped, &st));
    CHECK(playing_state_is(0));
    CHECK_EQ_INT(fake_output_playing_calls(), 4);
    player_destroy(p);
    CHECK_EQ_INT(fake_output_playing(), 0);
}

static int ports_are(int want)
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        if(fake_output_open_ports() == want)
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

static int frames_at_least(size_t want)
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        if(fake_output_frames() >= want)
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

/* The microphone: heard alone while no file plays, the port opened for it
   and the media bus told, both released when its stream ends; mixed over a
   playing file, whose port stays; its state in the status. */
static void test_microphone(void)
{
    static int16_t pcm[2 * 4096];
    static float out[2 * 4 * OUTPUT_RATE];
    for(size_t i = 0; i < 2 * 4096; i++)
        pcm[i] = 8192; /* a quarter of full scale */
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 2000);
    fake_output_reset();
    struct player* p = start_player(BS_REPEAT_OFF);
    struct mic* m;
    CHECK_EQ_INT(mic_create(&m, 1, 100, NULL, NULL), 0);
    player_set_mic(p, m);
    struct bs_status st;
    player_status(p, &st);
    CHECK(st.mic_enabled && !st.mic_live && !st.mic_muted && st.mic_volume == 100);

    unsigned id = mic_begin(m);
    CHECK_EQ_INT(mic_push(m, id, pcm, sizeof(pcm)), 0);
    CHECK(ports_are(1));
    CHECK(playing_state_is(1));
    CHECK(frames_at_least(8192));
    size_t n = fake_output_copy(out, 8192);
    size_t first = 0;
    while(first < n && out[2 * first] == 0.0f)
        first++;
    int heard = first + 4096 <= n;
    for(size_t i = first; heard && i < first + 4096; i++)
        heard = out[2 * i] == 0.25f && out[2 * i + 1] == 0.25f;
    CHECK(heard);
    player_status(p, &st);
    CHECK(st.mic_live && st.state == BS_STATE_STOPPED);
    mic_end(m, id);
    CHECK(ports_are(0));
    CHECK(playing_state_is(0));

    /* Over a playing file (a sine of half full scale): peaks above it. */
    fake_output_reset();
    char c[BS_PATH_MAX];
    path_of(c, "dir/c.mp3");
    player_request(p, BS_CMD_PLAY, 0, c);
    CHECK(wait_for(p, is_state, &kPlaying, &st));
    id = mic_begin(m);
    CHECK_EQ_INT(mic_push(m, id, pcm, sizeof(pcm)), 0);
    CHECK(frames_at_least(OUTPUT_RATE));
    n = fake_output_copy(out, OUTPUT_RATE);
    float peak = 0;
    for(size_t i = 0; i < 2 * n; i++)
        peak = out[i] > peak ? out[i] : peak;
    CHECK(peak > 0.6f);
    mic_end(m, id);
    usleep(30000);
    CHECK_EQ_INT(fake_output_open_ports(), 1);
    player_status(p, &st);
    CHECK(st.state == BS_STATE_PLAYING && !st.mic_live);
    player_destroy(p);
    mic_destroy(m);
}

static void test_pause_seek_skip(void)
{
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 2000); /* 2 ms per 21 ms grain */
    char a[BS_PATH_MAX], b[BS_PATH_MAX], c[BS_PATH_MAX];
    path_of(a, "dir/A.mp3");
    path_of(b, "dir/b.mp3");
    path_of(c, "dir/c.mp3");
    struct bs_status st;
    struct player* p = start_player(BS_REPEAT_OFF);
    /* c is the 4-second file: room for the seeks below. */
    player_request(p, BS_CMD_PLAY, 0, c);
    int64_t half = 500;
    CHECK(wait_for(p, position_at_least, &half, &st));

    player_request(p, BS_CMD_TOGGLE_PAUSE, 0, NULL);
    CHECK(wait_for(p, is_state, &kPaused, &st));
    size_t frozen = fake_output_frames();
    usleep(100000);
    CHECK_EQ_INT(fake_output_frames(), frozen);
    player_request(p, BS_CMD_TOGGLE_PAUSE, 0, NULL);
    CHECK(wait_for(p, is_state, &kPlaying, &st));

    /* Seeks are made while paused, where the position stays where the
       seek put it. */
    player_request(p, BS_CMD_TOGGLE_PAUSE, 0, NULL);
    CHECK(wait_for(p, is_state, &kPaused, &st));
    int64_t target = st.position_ms + 800;
    player_request(p, BS_CMD_SEEK, 800, NULL);
    CHECK(wait_for(p, position_at_least, &target, &st));
    CHECK_EQ_INT(st.position_ms, target);
    /* Far past the end: one second before it. */
    player_request(p, BS_CMD_SEEK, 3600000, NULL);
    int64_t near_end = st.duration_ms - 1000;
    CHECK(wait_for(p, position_at_least, &near_end, &st));
    CHECK_EQ_INT(st.position_ms, near_end);
    player_request(p, BS_CMD_SEEK, -3600000, NULL);
    usleep(30000);
    player_status(p, &st);
    CHECK_EQ_INT(st.position_ms, 0);

    /* A skip goes around the folder (A, b, c); "previous" restarts the
       file past 3 s, else goes to the previous file. */
    player_request(p, BS_CMD_TOGGLE_PAUSE, 0, NULL);
    CHECK(wait_for(p, is_state, &kPlaying, &st));
    player_request(p, BS_CMD_SKIP, 1, NULL);
    CHECK(wait_for(p, is_playing_path, a, &st));
    player_request(p, BS_CMD_SKIP, 1, NULL);
    CHECK(wait_for(p, is_playing_path, b, &st));
    player_request(p, BS_CMD_SKIP, -1, NULL);
    CHECK(wait_for(p, is_playing_path, a, &st));
    player_request(p, BS_CMD_SKIP, -1, NULL);
    CHECK(wait_for(p, is_playing_path, c, &st));
    player_request(p, BS_CMD_TOGGLE_PAUSE, 0, NULL);
    CHECK(wait_for(p, is_state, &kPaused, &st));
    player_request(p, BS_CMD_SEEK, 3200, NULL); /* stops at 4.05 s - 1 s */
    int64_t past = 3001;
    CHECK(wait_for(p, position_at_least, &past, &st));
    player_request(p, BS_CMD_SKIP, -1, NULL);
    usleep(30000);
    player_status(p, &st);
    CHECK(!strcmp(st.path, c));
    CHECK_EQ_INT(st.position_ms, 0);
    CHECK_EQ_INT(st.state, BS_STATE_PAUSED);
    player_request(p, BS_CMD_SKIP, -1, NULL);
    usleep(30000);
    player_status(p, &st);
    CHECK(!strcmp(st.path, b));
    CHECK_EQ_INT(st.state, BS_STATE_PAUSED);

    player_request(p, BS_CMD_VOLUME, 40, NULL);
    player_request(p, BS_CMD_REPEAT, BS_REPEAT_FOLDER, NULL);
    player_status(p, &st);
    CHECK_EQ_INT(st.volume, 40);
    CHECK_EQ_INT(st.repeat, BS_REPEAT_FOLDER);
    player_request(p, BS_CMD_VOLUME, 250, NULL);
    player_status(p, &st);
    CHECK_EQ_INT(st.volume, 100);
    player_destroy(p);
}

static void test_ports_and_errors(void)
{
    char a[BS_PATH_MAX], missing[BS_PATH_MAX];
    path_of(a, "dir/A.mp3");
    path_of(missing, "dir/missing.mp3");
    struct bs_status st;

    /* A refused port stops the playback, with the error in the status. */
    fake_decoder_set(0, 0, 0);
    fake_output_set((int)0x80260005, 1000);
    fake_output_reset();
    struct player* p = start_player(BS_REPEAT_OFF);
    player_request(p, BS_CMD_PLAY, 0, a);
    usleep(50000);
    player_status(p, &st);
    CHECK_EQ_INT(st.state, BS_STATE_STOPPED);
    CHECK_EQ_INT(st.error_site, BS_ERR_AUDIO_OUT);
    CHECK_EQ_INT((uint32_t)st.error, 0x80260005u);
    CHECK_EQ_INT(fake_output_open_ports(), 0);
    player_destroy(p);

    fake_output_set(0, 0);
    p = start_player(BS_REPEAT_OFF);
    player_request(p, BS_CMD_PLAY, 0, missing);
    usleep(50000);
    player_status(p, &st);
    CHECK_EQ_INT(st.state, BS_STATE_STOPPED);
    CHECK_EQ_INT(st.error_site, BS_ERR_OPEN);

    fake_decoder_set(-77, 0, 0);
    player_request(p, BS_CMD_PLAY, 0, a);
    usleep(50000);
    player_status(p, &st);
    CHECK_EQ_INT(st.state, BS_STATE_STOPPED);
    CHECK_EQ_INT(st.error_site, BS_ERR_DECODER);
    CHECK_EQ_INT(st.error, -77);

    /* A decoder that rejects every frame: the file is given up. */
    fake_decoder_set(0, -5, 0);
    player_request(p, BS_CMD_PLAY, 0, a);
    CHECK(wait_for(p, is_state, &kStopped, &st));
    usleep(50000);
    player_status(p, &st);
    CHECK_EQ_INT(st.error_site, BS_ERR_DECODER);
    CHECK_EQ_INT(fake_output_open_ports(), 0);
    player_destroy(p);

    /* A text file named .mp3. */
    char text[BS_PATH_MAX];
    path_of(text, "bad/not.mp3");
    FILE* f = fopen(text, "w");
    fputs("not audio at all\n", f);
    fclose(f);
    fake_decoder_set(0, 0, 0);
    p = start_player(BS_REPEAT_OFF);
    player_request(p, BS_CMD_PLAY, 0, text);
    usleep(50000);
    player_status(p, &st);
    CHECK_EQ_INT(st.error_site, BS_ERR_FORMAT);
    player_destroy(p);
}

/* Files that cannot be played are passed over by the end of a file and by
   a skip; a FIFO or a file without audio stops the player at once instead
   of blocking it or looping. */
static void test_unplayable(void)
{
    char one[BS_PATH_MAX], three[BS_PATH_MAX], text[BS_PATH_MAX], fifo[BS_PATH_MAX], head[BS_PATH_MAX];
    path_of(one, "mixed/1.mp3");
    path_of(three, "mixed/3.mp3");
    path_of(text, "mixed/2.mp3");
    path_of(fifo, "odd/pipe.mp3");
    path_of(head, "odd/header_only.mp3");
    FILE* f = fopen(text, "w");
    fputs("not audio\n", f);
    fclose(f);
    CHECK_EQ_INT(mkfifo(fifo, 0666), 0);
    struct bs_status st;
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 0);

    struct player* p = start_player(BS_REPEAT_OFF);
    player_request(p, BS_CMD_PLAY, 0, one);
    CHECK(wait_for(p, is_playing_path, three, &st));
    CHECK(wait_for(p, is_state, &kStopped, &st));
    CHECK_EQ_INT(st.error_site, BS_ERR_NONE);
    fake_output_set(0, 2000);
    player_request(p, BS_CMD_PLAY, 0, one);
    CHECK(wait_for(p, is_playing_path, one, &st));
    player_request(p, BS_CMD_SKIP, 1, NULL);
    CHECK(wait_for(p, is_playing_path, three, &st));
    player_request(p, BS_CMD_STOP, 0, NULL);
    CHECK(wait_for(p, is_state, &kStopped, &st));

    /* A FIFO: refused without blocking the audio thread. */
    player_request(p, BS_CMD_PLAY, 0, fifo);
    usleep(50000);
    player_status(p, &st);
    CHECK_EQ_INT(st.state, BS_STATE_STOPPED);
    CHECK_EQ_INT(st.error_site, BS_ERR_FORMAT);

    /* Only a Xing frame, on repeat: refused once, no replay loop. */
    player_request(p, BS_CMD_REPEAT, BS_REPEAT_TRACK, NULL);
    long before = fake_decoder_frames();
    player_request(p, BS_CMD_PLAY, 0, head);
    usleep(100000);
    player_status(p, &st);
    CHECK_EQ_INT(st.state, BS_STATE_STOPPED);
    CHECK_EQ_INT(st.error_site, BS_ERR_FORMAT);
    CHECK_EQ_INT(fake_decoder_frames(), before);
    player_destroy(p);
}

/* Mono MPEG-2 at 22.05 kHz, the decoder giving mono or stereo PCM. */
static void test_mono(void)
{
    char m[BS_PATH_MAX];
    path_of(m, "mono/m.mp3");
    for(int upmix = 0; upmix < 2; upmix++)
    {
        fake_decoder_set(0, 0, upmix);
        fake_output_set(0, 0);
        fake_output_reset();
        struct player* p = start_player(BS_REPEAT_OFF);
        player_request(p, BS_CMD_PLAY, 0, m);
        struct bs_status st;
        CHECK(wait_for(p, is_playing_path, m, &st));
        CHECK(wait_for(p, is_state, &kStopped, &st));
        double seconds = (double)fake_output_frames() / OUTPUT_RATE;
        CHECK(seconds > 2.0 && seconds < 2.15);
        static float out[2 * 24000];
        size_t n = fake_output_copy(out, 24000);
        double diff = 0;
        for(size_t i = 0; i < n; i++)
            diff = fmax(diff, fabs(out[2 * i] - out[2 * i + 1]));
        CHECK(diff < 1e-6); /* both channels carry the mono signal */
        player_destroy(p);
    }
}

int main(int argc, char** argv)
{
    g_data = argc > 1 ? argv[1] : "tests/data";
    snprintf(g_dir, sizeof(g_dir), "/tmp/bs_player_%d", (int)getpid());
    const char* sub[] = {"",       "/only",  "/dir",   "/mono",   "/bad",  "/mixed",
                         "/odd",   "/wav16", "/wav96", "/flac16", "/flac96", "/ogg", "/opus", "/aac", "/m4a", "/mp2"};
    for(size_t i = 0; i < sizeof(sub) / sizeof(sub[0]); i++)
    {
        char d[300];
        snprintf(d, sizeof(d), "%s%s", g_dir, sub[i]);
        mkdir(d, 0777);
    }
    copy("cbr44.mp3", "only/a.mp3");
    copy("cbr44.mp3", "dir/A.mp3");
    copy("s48.mp3", "dir/b.mp3");
    copy("vbr44.mp3", "dir/c.mp3");
    copy("mono22.mp3", "mono/m.mp3");
    copy("cbr44.mp3", "mixed/1.mp3");
    copy("s48.mp3", "mixed/3.mp3");
    copy_head("vbr44.mp3", "odd/header_only.mp3");
    copy("s16.wav", "wav16/s16.wav");
    copy("f32.wav", "wav96/f32.wav");
    copy("s16.flac", "flac16/s16.flac");
    copy("s24.flac", "flac96/s24.flac");
    copy("sine.ogg", "ogg/sine.ogg");
    copy("sine.opus", "opus/sine.opus");
    copy("sine.aac", "aac/sine.aac");
    copy("sine.m4a", "m4a/sine.m4a");
    copy("sine.mp2", "mp2/sine.mp2");
    test_whole_file();
    test_formats();
    test_playing_state();
    test_microphone();
    test_folder_and_repeat();
    test_pause_seek_skip();
    test_ports_and_errors();
    test_unplayable();
    test_mono();
    char cmd[400];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_dir);
    CHECK(system(cmd) == 0);
    return check_report("test_player");
}
