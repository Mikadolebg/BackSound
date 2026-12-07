/* The control socket, end to end: the app's client against the service's
   server and player (with the fake decoder and output).

   usage: test_server DATA_DIR */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "check.h"
#include "client.h"
#include "fake.h"
#include "net.h"
#include "server.h"

#define STEP_US    2000
#define TIMEOUT_US 10000000

static char g_socket[128];
static char g_track[512];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct player_settings g_saved;
static int g_saves;

static void on_settings(const struct player_settings* s)
{
    pthread_mutex_lock(&g_lock);
    g_saved = *s;
    g_saves++;
    pthread_mutex_unlock(&g_lock);
}

#define TEST_WEB_PORT 8080

static struct server* g_srv;
static int g_web_calls;

/* The service's switch for the remote control page. */
static void on_web(int on)
{
    pthread_mutex_lock(&g_lock);
    g_web_calls++;
    pthread_mutex_unlock(&g_lock);
    server_set_web_port(g_srv, on ? TEST_WEB_PORT : 0);
}

static uint32_t g_mic_command;
static int32_t g_mic_arg;
static int g_mic_calls;

/* The service's handler of the microphone's commands. */
static void on_mic(uint32_t command, int32_t arg)
{
    pthread_mutex_lock(&g_lock);
    g_mic_command = command;
    g_mic_arg = arg;
    g_mic_calls++;
    pthread_mutex_unlock(&g_lock);
}

static int32_t g_lang_arg;
static int g_lang_calls;

/* The service's handler of the page's language. */
static void on_lang(int32_t sony)
{
    pthread_mutex_lock(&g_lock);
    g_lang_arg = sony;
    g_lang_calls++;
    pthread_mutex_unlock(&g_lock);
}

/* The handler of the language called calls times, within TIMEOUT_US. */
static int wait_lang_calls(int calls)
{
    for(int waited = 0; waited < TIMEOUT_US; waited += STEP_US)
    {
        pthread_mutex_lock(&g_lock);
        int n = g_lang_calls;
        pthread_mutex_unlock(&g_lock);
        if(n >= calls)
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

static void* run_server(void* arg)
{
    server_run(arg);
    return NULL;
}

/* Reads statuses until pred holds; 1 when it did. */
static int wait_status(struct client* c, int (*pred)(const struct bs_status*), struct bs_status* st)
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        int r = client_poll(c, st);
        if(r < 0)
            return 0;
        if(r > 0 && pred(st))
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

static int any(const struct bs_status* st)
{
    (void)st;
    return 1;
}

static int playing(const struct bs_status* st)
{
    return st->state == BS_STATE_PLAYING;
}

static int stopped_after_play(const struct bs_status* st)
{
    return st->state == BS_STATE_STOPPED && st->position_ms == 0 && st->path[0];
}

static int volume_40(const struct bs_status* st)
{
    return st->volume == 40;
}

static int repeat_folder(const struct bs_status* st)
{
    return st->repeat == BS_REPEAT_FOLDER;
}

static int seeks_15_90(const struct bs_status* st)
{
    return st->seek_back_s == 15 && st->seek_forward_s == 90;
}

static int web_on(const struct bs_status* st)
{
    return st->web_port == TEST_WEB_PORT;
}

static int web_off(const struct bs_status* st)
{
    return st->web_port == 0;
}

int main(int argc, char** argv)
{
    const char* data = argc > 1 ? argv[1] : "tests/data";
    snprintf(g_socket, sizeof(g_socket), "/tmp/bs_server_%d.sock", (int)getpid());
    snprintf(g_track, sizeof(g_track), "%s/cbr44.mp3", data);
    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 1000);

    struct server* srv;
    CHECK_EQ_INT(server_open(&srv, g_socket), 0);
    struct player_settings set = {70, BS_REPEAT_OFF, BS_SEEK_STEP_DEFAULT, BS_SEEK_STEP_DEFAULT};
    struct player* pl;
    CHECK_EQ_INT(player_create(&pl, &set, server_push, srv), 0);
    server_set_player(srv, pl, on_settings);
    g_srv = srv;
    server_set_web(srv, on_web);
    server_set_mic(srv, on_mic);
    server_set_lang(srv, on_lang);
    pthread_t th;
    pthread_create(&th, NULL, run_server, srv);

    /* A client gets a status as soon as it connects. */
    struct client c;
    client_init(&c);
    CHECK_EQ_INT(client_connect(&c, g_socket), 0);
    struct bs_status st;
    CHECK(wait_status(&c, any, &st));
    CHECK_EQ_INT(st.magic, BS_MAGIC);
    CHECK_EQ_INT(st.state, BS_STATE_STOPPED);
    CHECK_EQ_INT(st.volume, 70);
    CHECK_EQ_INT(st.pid, getpid());

    /* Play, then the pushes follow the playback to its end. */
    uint32_t seq = st.seq;
    CHECK_EQ_INT(client_send(&c, BS_CMD_PLAY, 0, g_track), 0);
    CHECK(wait_status(&c, playing, &st));
    CHECK(st.seq > seq);
    CHECK(!strcmp(st.path, g_track));
    CHECK(wait_status(&c, stopped_after_play, &st));

    /* Settings come back in the status and are saved. */
    CHECK_EQ_INT(client_send(&c, BS_CMD_VOLUME, 40, NULL), 0);
    CHECK(wait_status(&c, volume_40, &st));
    CHECK_EQ_INT(client_send(&c, BS_CMD_REPEAT, BS_REPEAT_FOLDER, NULL), 0);
    CHECK(wait_status(&c, repeat_folder, &st));
    pthread_mutex_lock(&g_lock);
    CHECK(g_saves >= 2);
    CHECK_EQ_INT(g_saved.volume, 40);
    CHECK_EQ_INT(g_saved.repeat, BS_REPEAT_FOLDER);
    pthread_mutex_unlock(&g_lock);

    /* The jumps for the page: back in the low 16 bits, forward in the
       high ones; out of range, the pair is kept as it was. */
    CHECK_EQ_INT(st.seek_back_s, BS_SEEK_STEP_DEFAULT);
    CHECK_EQ_INT(client_send(&c, BS_CMD_SEEK_STEPS, 15 | 90 << 16, NULL), 0);
    CHECK(wait_status(&c, seeks_15_90, &st));
    CHECK_EQ_INT(client_send(&c, BS_CMD_SEEK_STEPS, 0 | 90 << 16, NULL), 0);
    CHECK_EQ_INT(client_send(&c, BS_CMD_SEEK_STEPS, 15 | (BS_SEEK_STEP_MAX + 1) << 16, NULL), 0);
    CHECK_EQ_INT(client_send(&c, BS_CMD_STATUS, 0, NULL), 0);
    CHECK(wait_status(&c, any, &st));
    CHECK(seeks_15_90(&st));
    pthread_mutex_lock(&g_lock);
    CHECK_EQ_INT(g_saved.seek_back_s, 15);
    CHECK_EQ_INT(g_saved.seek_forward_s, 90);
    pthread_mutex_unlock(&g_lock);

    /* The remote control page: the command reaches the service's switch,
       and the page's port comes back in the statuses. */
    CHECK_EQ_INT(client_send(&c, BS_CMD_WEB, 1, NULL), 0);
    CHECK(wait_status(&c, web_on, &st));
    CHECK_EQ_INT(client_send(&c, BS_CMD_WEB, 0, NULL), 0);
    CHECK(wait_status(&c, web_off, &st));
    pthread_mutex_lock(&g_lock);
    CHECK_EQ_INT(g_web_calls, 2);
    pthread_mutex_unlock(&g_lock);

    /* The microphone's commands reach the service's handler, each followed
       by a status. */
    static const uint32_t kMic[] = {BS_CMD_MIC, BS_CMD_MIC_MUTE, BS_CMD_MIC_VOLUME};
    static const int32_t kMicArg[] = {1, 1, 35};
    for(int i = 0; i < 3; i++)
    {
        uint32_t seq = st.seq;
        CHECK_EQ_INT(client_send(&c, kMic[i], kMicArg[i], NULL), 0);
        CHECK(wait_status(&c, any, &st));
        CHECK(st.seq > seq);
        pthread_mutex_lock(&g_lock);
        CHECK_EQ_INT(g_mic_calls, i + 1);
        CHECK_EQ_INT(g_mic_command, kMic[i]);
        CHECK_EQ_INT(g_mic_arg, kMicArg[i]);
        pthread_mutex_unlock(&g_lock);
    }

    /* The language reaches its handler, with the console's number. */
    CHECK_EQ_INT(client_send(&c, BS_CMD_LANG, 2, NULL), 0);
    CHECK(wait_lang_calls(1));
    pthread_mutex_lock(&g_lock);
    CHECK_EQ_INT(g_lang_arg, 2);
    pthread_mutex_unlock(&g_lock);

    /* A second client replaces the first, which is disconnected. */
    struct client c2;
    client_init(&c2);
    CHECK_EQ_INT(client_connect(&c2, g_socket), 0);
    CHECK(wait_status(&c2, any, &st));
    int lost = 0;
    for(int t = 0; t < TIMEOUT_US && !lost; t += STEP_US)
    {
        lost = client_poll(&c, &st) < 0;
        usleep(STEP_US);
    }
    CHECK(lost);
    CHECK_EQ_INT(client_send(&c2, BS_CMD_STATUS, 0, NULL), 0);
    CHECK(wait_status(&c2, any, &st));

    /* A request of another protocol is refused: that client is dropped,
       the service goes on. */
    int raw = net_connect(g_socket);
    CHECK(raw >= 0);
    struct bs_request bad;
    memset(&bad, 0, sizeof(bad));
    bad.magic = 0x12345678;
    CHECK_EQ_INT(net_send_all(raw, &bad, sizeof(bad)), 0);
    char sink[sizeof(struct bs_status) * 4];
    ssize_t n;
    while((n = recv(raw, sink, sizeof(sink), 0)) > 0)
    {
    }
    CHECK_EQ_INT(n, 0);
    close(raw);
    struct client c3;
    client_init(&c3);
    CHECK_EQ_INT(client_connect(&c3, g_socket), 0);
    CHECK(wait_status(&c3, any, &st));

    /* QUIT ends the server loop. */
    CHECK_EQ_INT(client_send(&c3, BS_CMD_QUIT, 0, NULL), 0);
    pthread_join(th, NULL);
    player_destroy(pl);
    server_close(srv);
    client_close(&c2);
    client_close(&c3);
    CHECK(access(g_socket, F_OK) != 0);
    return check_report("test_server");
}
