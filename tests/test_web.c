/* The remote control page's server, over real sockets: the page, the
   status, the library, the commands and their guards, the live status,
   and a stop with listeners connected. The player runs with the fake
   decoder and output.

   usage: test_web DATA_DIR */
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include "check.h"
#include "clock.h"
#include "fake.h"
#include "helpers.h"
#include "i18n.h"
#include "inet.h"
#include "mic.h"
#include "net.h"
#include "tls.h"
#include "tls_client.h"
#include "upload.h"
#include "web.h"

#define FIRST_PORT 18080
#define LAST_PORT  18099
#define STEP_US    5000
#define TIMEOUT_US 5000000

static char g_dir[256];
static int g_port;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct player_settings g_saved;
static int g_saves;
static struct web* g_web;

static void on_settings(const struct player_settings* s)
{
    pthread_mutex_lock(&g_lock);
    g_saved = *s;
    g_saves++;
    pthread_mutex_unlock(&g_lock);
}

static void roots(struct library_roots* r)
{
    memset(r, 0, sizeof(*r));
    snprintf(r->path[0], sizeof(r->path[0]), "%s", g_dir);
    r->list[0] = r->path[0];
    r->n = 1;
    r->usb_from = 1;
}

static void on_change(void* ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    web_push(g_web);
    pthread_mutex_unlock(&g_lock);
}

/* The certificate the server makes (made first here, in the same folder,
   for the same address: the server loads it), and that address. */
static const unsigned char* g_cert;
static size_t g_cert_len;
static char g_ip[16];

static struct tls_client* secure_connect(void)
{
    int err;
    struct tls_client* c = tls_client_open(g_port, g_cert, g_cert_len, g_ip, 0, &err);
    if(!c)
        printf("  TLS client error -0x%04x\n", (unsigned)-err);
    return c;
}

static int code_of(const char* answer);
static int request(const char* method, const char* target, const char* extra, char* out, size_t cap);

/* A request over TLS, naming the console by its address; the HTTP code. */
static int secure_request(const char* method, const char* target, const char* extra, char* out, size_t cap)
{
    out[0] = 0;
    struct tls_client* c = secure_connect();
    if(!c)
        return -1;
    char raw[1024];
    snprintf(raw, sizeof(raw), "%s %s HTTP/1.1\r\nHost: %s:%d\r\n%s\r\n", method, target, g_ip, g_port,
             extra ? extra : "");
    tls_client_write(c, raw, strlen(raw));
    tls_client_read_all(c, out, cap);
    tls_client_close(c);
    return code_of(out);
}

/* A WebSocket frame from a client: masked unless told otherwise. */
static size_t ws_frame(uint8_t* out, int opcode, const void* payload, size_t len, int masked)
{
    static const uint8_t kMask[4] = {0x37, 0xfa, 0x21, 0x3d};
    size_t n = 0;
    uint8_t m = masked ? 0x80 : 0;
    out[n++] = (uint8_t)(0x80 | opcode);
    if(len < 126)
        out[n++] = (uint8_t)(m | len);
    else if(len < 65536)
    {
        out[n++] = m | 126;
        out[n++] = (uint8_t)(len >> 8);
        out[n++] = (uint8_t)len;
    }
    else
    {
        out[n++] = m | 127;
        for(int i = 7; i >= 0; i--)
            out[n++] = (uint8_t)((uint64_t)len >> (8 * i));
    }
    if(masked)
    {
        memcpy(out + n, kMask, 4);
        n += 4;
    }
    for(size_t i = 0; i < len; i++)
        out[n + i] = ((const uint8_t*)payload)[i] ^ (masked ? kMask[i & 3] : 0);
    return n + len;
}

/* Opens the microphone's WebSocket over TLS: the client once the server
   answered 101 (its head in out), or NULL with the answer in out. */
static struct tls_client* ws_open(const char* extra, char* out, size_t cap)
{
    out[0] = 0;
    struct tls_client* c = secure_connect();
    if(!c)
        return NULL;
    char raw[1024];
    snprintf(raw, sizeof(raw),
             "GET /api/mic HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
             "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n%s\r\n",
             g_ip, g_port, extra);
    tls_client_write(c, raw, strlen(raw));
    size_t n = 0;
    int got;
    while(n + 1 < cap && !strstr(out, "\r\n\r\n") && (got = tls_client_read(c, out + n, 1)) > 0)
    {
        n += (size_t)got;
        out[n] = 0;
    }
    if(code_of(out) != 101)
    {
        tls_client_read_all(c, out + n, cap - n);
        tls_client_close(c);
        return NULL;
    }
    return c;
}

/* A frame from the server (never masked, at most 125 bytes here): its
   opcode, or -1 when the stream ended. */
static int ws_read(struct tls_client* c, uint8_t* payload, size_t* len)
{
    uint8_t h[2];
    size_t n = 0;
    int got;
    while(n < 2 && (got = tls_client_read(c, h + n, 2 - n)) > 0)
        n += (size_t)got;
    if(n < 2)
        return -1;
    *len = h[1] & 0x7f;
    for(n = 0; n < *len && (got = tls_client_read(c, payload + n, *len - n)) > 0;)
        n += (size_t)got;
    return n == *len ? h[0] & 0x0f : -1;
}

static int mic_live(struct mic* m, int want)
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        struct mic_state s;
        mic_get(m, &s);
        if(s.live == want)
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

/* The microphone: the page over HTTPS whatever its setting, the commands
   over HTTPS with their Origin, its WebSocket and what it refuses, its
   audio reaching the output, its commands, a second stream replacing the
   first. */
static void test_secure(struct player* p, struct web* w)
{
    static char out[65536];
    static int16_t pcm[2 * 3000];
    static uint8_t frame[16 + sizeof(pcm)];
    char tls_dir[300];
    snprintf(tls_dir, sizeof(tls_dir), "%s/tls", g_dir);
    mkdir(tls_dir, 0777);
    if(inet_local_address(g_ip, sizeof(g_ip)) != 0)
        snprintf(g_ip, sizeof(g_ip), "127.0.0.1");
    struct tls* cert;
    CHECK_EQ_INT(tls_open(&cert, tls_dir, g_ip), 0);
    g_cert = tls_certificate(cert, &g_cert_len);

    struct mic* m;
    CHECK_EQ_INT(mic_create(&m, 0, 100, on_change, NULL), 0);
    player_set_mic(p, m);
    web_set_tls(w, tls_dir);
    web_set_mic(w, m);
    /* The setting off: the page over HTTPS all the same. */
    CHECK_EQ_INT(secure_request("GET", "/api/status", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "\"mic_enabled\":0,") != NULL);
    mic_set_enabled(m, 1);

    /* The page and its status over HTTPS. */
    CHECK_EQ_INT(secure_request("GET", "/", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "<title>BackSound</title>") != NULL);
    CHECK_EQ_INT(secure_request("GET", "/api/status", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "\"mic_enabled\":1,\"mic_live\":0,\"mic_muted\":0,\"mic_volume\":100") != NULL);
    CHECK(strstr(out, "\"seek_back_s\":15,\"seek_forward_s\":90") != NULL); /* the page's jumps */
    /* Commands: the Origin names the console over https, not http. */
    char extra[256];
    snprintf(extra, sizeof(extra), "X-BackSound: 1\r\nOrigin: https://%s:%d\r\n", g_ip, g_port);
    CHECK_EQ_INT(secure_request("POST", "/api/mic_volume?v=80", extra, out, sizeof(out)), 204);
    snprintf(extra, sizeof(extra), "X-BackSound: 1\r\nOrigin: http://%s:%d\r\n", g_ip, g_port);
    CHECK_EQ_INT(secure_request("POST", "/api/mic_volume?v=60", extra, out, sizeof(out)), 403);
    CHECK_EQ_INT(secure_request("POST", "/api/mic_volume?v=101", "X-BackSound: 1\r\n", out, sizeof(out)), 400);
    CHECK_EQ_INT(secure_request("POST", "/api/mic_what?v=1", "X-BackSound: 1\r\n", out, sizeof(out)), 404);
    struct mic_state s;
    mic_get(m, &s);
    CHECK_EQ_INT(s.volume, 80);
    pthread_mutex_lock(&g_lock);
    int saves = g_saves;
    pthread_mutex_unlock(&g_lock);
    CHECK(saves >= 2);
    mic_set_volume(m, 100);

    /* The WebSocket: refused without the page's Origin, with another
       version, over plain HTTP; accepted with the RFC's answer. */
    char origin[128];
    snprintf(origin, sizeof(origin), "Sec-WebSocket-Version: 13\r\nOrigin: https://%s:%d\r\n", g_ip, g_port);
    CHECK(ws_open("Sec-WebSocket-Version: 13\r\n", out, sizeof(out)) == NULL);
    CHECK_EQ_INT(code_of(out), 403);
    snprintf(extra, sizeof(extra), "Sec-WebSocket-Version: 8\r\nOrigin: https://%s:%d\r\n", g_ip, g_port);
    CHECK(ws_open(extra, out, sizeof(out)) == NULL);
    CHECK_EQ_INT(code_of(out), 400);
    snprintf(extra, sizeof(extra),
             "Upgrade: websocket\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n%s", origin);
    CHECK_EQ_INT(request("GET", "/api/mic", extra, out, sizeof(out)), 403);
    struct tls_client* ws = ws_open(origin, out, sizeof(out));
    CHECK(ws != NULL);
    CHECK(strstr(out, "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n") != NULL);
    CHECK(mic_live(m, 1));

    /* Its audio reaches the output, alone while no file plays. */
    for(size_t i = 0; i < 2 * 3000; i++)
        pcm[i] = 8192;
    fake_output_reset();
    size_t n = ws_frame(frame, 0x2, pcm, sizeof(pcm), 1);
    CHECK_EQ_INT(tls_client_write(ws, frame, n), 0);
    static float heard[2 * 8192];
    size_t got = 0, first = 0;
    for(int t = 0; t < TIMEOUT_US && got < 4096; t += STEP_US)
    {
        usleep(STEP_US);
        got = fake_output_copy(heard, 8192);
    }
    while(first < got && heard[2 * first] == 0.0f)
        first++;
    CHECK(first < got && heard[2 * first] == 0.25f && heard[2 * first + 1] == 0.25f);
    struct bs_status st;
    player_status(p, &st);
    CHECK(st.mic_live == 1);
    /* Muted from the page. */
    snprintf(extra, sizeof(extra), "X-BackSound: 1\r\nOrigin: https://%s:%d\r\n", g_ip, g_port);
    CHECK_EQ_INT(secure_request("POST", "/api/mic_mute?m=1", extra, out, sizeof(out)), 204);
    mic_get(m, &s);
    CHECK(s.muted);
    mic_set_muted(m, 0);

    /* A ping gets its pong; a second stream replaces the first, which is
       closed; a close is answered. */
    uint8_t answer[128];
    size_t alen;
    n = ws_frame(frame, 0x9, "beat", 4, 1);
    CHECK_EQ_INT(tls_client_write(ws, frame, n), 0);
    CHECK_EQ_INT(ws_read(ws, answer, &alen), 0xA);
    CHECK(alen == 4 && !memcmp(answer, "beat", 4));
    struct tls_client* ws2 = ws_open(origin, out, sizeof(out));
    CHECK(ws2 != NULL);
    n = ws_frame(frame, 0x2, pcm, 400, 1);
    tls_client_write(ws, frame, n);
    CHECK_EQ_INT(ws_read(ws, answer, &alen), 0x8);
    tls_client_close(ws);
    CHECK(mic_live(m, 1));
    n = ws_frame(frame, 0x8, "\x03\xe8", 2, 1);
    CHECK_EQ_INT(tls_client_write(ws2, frame, n), 0);
    CHECK_EQ_INT(ws_read(ws2, answer, &alen), 0x8);
    tls_client_close(ws2);
    CHECK(mic_live(m, 0));

    /* Frames the server refuses: unmasked (1002), too large (1009). */
    ws = ws_open(origin, out, sizeof(out));
    n = ws_frame(frame, 0x2, pcm, 400, 0);
    tls_client_write(ws, frame, n);
    CHECK_EQ_INT(ws_read(ws, answer, &alen), 0x8);
    CHECK(alen == 2 && answer[0] == 0x03 && answer[1] == 0xea);
    tls_client_close(ws);
    ws = ws_open(origin, out, sizeof(out));
    uint8_t big[14];
    n = ws_frame(big, 0x2, "", 0, 1);
    big[1] = 0x80 | 127;
    memset(big + 2, 0, 8);
    big[7] = 0x01; /* 0x011100: 69888 bytes, over WS_MAX_PAYLOAD */
    big[8] = 0x11;
    tls_client_write(ws, big, 10);
    CHECK_EQ_INT(ws_read(ws, answer, &alen), 0x8);
    CHECK(alen == 2 && answer[0] == 0x03 && answer[1] == 0xf1);
    tls_client_close(ws);

    /* A stream that only pings, sending no audio, ends once the idle time
       has passed. */
    ws = ws_open(origin, out, sizeof(out));
    CHECK(ws != NULL);
    long long ping_from = clock_now_ms(), closed = 0;
    n = ws_frame(frame, 0x9, "beat", 4, 1);
    while(ws && !closed && clock_now_ms() - ping_from < 12000)
    {
        if(tls_client_write(ws, frame, n) != 0)
            closed = clock_now_ms();
        else
        {
            int op = ws_read(ws, answer, &alen);
            if(op != 0xA)
                closed = clock_now_ms();
            else
                usleep(1000000);
        }
    }
    CHECK(closed && closed - ping_from >= 4000 && closed - ping_from < 8000);
    tls_client_close(ws);
    CHECK(mic_live(m, 0));

    /* The setting turned off: a page opened over https:// keeps working,
       only its microphone is refused. */
    mic_set_enabled(m, 0);
    CHECK_EQ_INT(secure_request("GET", "/", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "<title>BackSound</title>") != NULL);
    CHECK(ws_open(origin, out, sizeof(out)) == NULL);
    CHECK_EQ_INT(code_of(out), 403);
    player_set_mic(p, NULL);
    web_set_mic(w, NULL);
    mic_destroy(m);
    tls_close(cert);
}

/* Sends raw and reads the whole answer (the server closes); its length. */
static size_t exchange(const char* raw, char* out, size_t cap)
{
    int fd = inet_connect_local(g_port);
    if(fd < 0)
        return 0;
    net_send_all(fd, raw, strlen(raw));
    size_t n = 0;
    ssize_t got;
    while(n + 1 < cap && (got = recv(fd, out + n, cap - 1 - n, 0)) > 0)
        n += (size_t)got;
    out[n] = 0;
    close(fd);
    return n;
}

/* ------------------------------------------------------------------ */
/* Files from the page                                                 */

static char g_upload_dir[300];

static int upload_dir(char* out, size_t len)
{
    snprintf(out, len, "%s", g_upload_dir);
    return 0;
}

/* POST /api/upload: the head and the body together (the body's start comes
   with the head) or apart; extra headers replace X-BackSound when given.
   The HTTP code; the answer in out. */
static int send_file(const char* query, const char* data, size_t len, size_t declared, const char* extra, int apart,
                     char* out, size_t cap)
{
    int fd = inet_connect_local(g_port);
    if(fd < 0)
        return -1;
    char head[1024];
    int n = snprintf(head, sizeof(head), "POST /api/upload?%s HTTP/1.1\r\nHost: 192.0.2.10:%d\r\n%s"
                     "Content-Length: %zu\r\n\r\n", query, g_port, extra ? extra : "X-BackSound: 1\r\n", declared);
    char* all = malloc((size_t)n + len);
    memcpy(all, head, (size_t)n);
    memcpy(all + n, data, len);
    if(apart)
    {
        net_send_all(fd, all, (size_t)n);
        usleep(20000);
        net_send_all(fd, all + n, len);
    }
    else
        net_send_all(fd, all, (size_t)n + len);
    free(all);
    size_t got = 0;
    ssize_t r;
    while(got + 1 < cap && (r = recv(fd, out + got, cap - 1 - got, 0)) > 0)
        got += (size_t)r;
    out[got] = 0;
    close(fd);
    return code_of(out);
}

static int check_file(const char* query, char* out, size_t cap)
{
    char raw[600];
    snprintf(raw, sizeof(raw), "POST /api/upload_check?%s HTTP/1.1\r\nHost: 192.0.2.10:%d\r\nX-BackSound: 1\r\n"
             "Content-Length: 0\r\n\r\n", query, g_port);
    exchange(raw, out, cap);
    return code_of(out);
}

/* The size of dir/name, -1 when absent. */
static long long file_size(const char* dir, const char* name)
{
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    struct stat st;
    return stat(path, &st) == 0 ? (long long)st.st_size : -1;
}

/* How many entries of dir start with a dot (hidden files, temporary ones). */
static int hidden_files(const char* dir)
{
    DIR* d = opendir(dir);
    int n = 0;
    struct dirent* de;
    while(d && (de = readdir(d)))
        n += de->d_name[0] == '.' && strcmp(de->d_name, ".") && strcmp(de->d_name, "..");
    if(d)
        closedir(d);
    return n;
}

/* Waits for dir to hold n hidden files: 1 when it does in time. */
static int wait_hidden(const char* dir, int n)
{
    for(int waited = 0; waited < TIMEOUT_US && hidden_files(dir) != n; waited += STEP_US)
        usleep(STEP_US);
    return hidden_files(dir) == n;
}

/* An upload of declared bytes whose first sent bytes are sent: its socket,
   left open. */
static int start_upload(const char* name, const char* data, size_t sent, long long declared)
{
    int fd = inet_connect_local(g_port);
    if(fd < 0)
        return -1;
    char head[256];
    int n = snprintf(head, sizeof(head), "POST /api/upload?name=%s HTTP/1.1\r\nHost: 192.0.2.10:%d\r\n"
                     "X-BackSound: 1\r\nContent-Length: %lld\r\n\r\n", name, g_port, declared);
    net_send_all(fd, head, (size_t)n);
    net_send_all(fd, data, sent);
    return fd;
}

/* The answer to an upload on fd, closed then: its HTTP code. */
static int upload_answer(int fd, char* out, size_t cap)
{
    size_t got = 0;
    ssize_t r;
    while(got + 1 < cap && (r = recv(fd, out + got, cap - 1 - got, 0)) > 0)
        got += (size_t)r;
    out[got] = 0;
    close(fd);
    return code_of(out);
}

static long long free_space(const char* dir)
{
    struct statvfs st;
    return statvfs(dir, &st) == 0 ? (long long)st.f_bavail * (long long)st.f_frsize : -1;
}

/* The space of an upload under way is not free for another until it ends. */
static void promised_space(struct web* w, const char* data, size_t len)
{
    static char out[4096];
    const long long size = 64LL << 20;
    long long free_now = free_space(g_upload_dir);
    CHECK(free_now > 4 * size);
    /* Room for one such file, not for two. */
    struct upload_limits lim = {.max_bytes = size, .reserve_bytes = free_now - size * 3 / 2};
    web_set_uploads(w, upload_dir, &lim);
    char query[64];
    snprintf(query, sizeof(query), "name=b.mp3&size=%lld", size);
    CHECK_EQ_INT(check_file(query, out, sizeof(out)), 204);
    int fd = start_upload("a.mp3", data, len, size);
    CHECK(wait_hidden(g_upload_dir, 1));
    CHECK_EQ_INT(check_file(query, out, sizeof(out)), 507);
    close(fd);
    int code = 0;
    for(int waited = 0; waited < TIMEOUT_US && (code = check_file(query, out, sizeof(out))) != 204; waited += STEP_US)
        usleep(STEP_US);
    CHECK_EQ_INT(code, 204);
    CHECK(wait_hidden(g_upload_dir, 0));
}

/* A page that trickles is given up at the end of a window, leaving
   nothing. */
static void slow_upload(struct web* w, const char* data, size_t len)
{
    static char out[4096];
    struct upload_limits lim = {.max_bytes = (long long)len, .rate_window_ms = 200, .rate_min_bytes = (long long)len};
    web_set_uploads(w, upload_dir, &lim);
    long long t0 = clock_now_ms();
    CHECK_EQ_INT(upload_answer(start_upload("slow.mp3", data, len / 4, (long long)len), out, sizeof(out)), 408);
    CHECK(clock_now_ms() - t0 < 3000);
    CHECK_EQ_INT(file_size(g_upload_dir, "slow.mp3"), -1);
    CHECK(wait_hidden(g_upload_dir, 0));
}

/* What a stopped service left is swept, and nothing else. */
static void swept(void)
{
    static const char* const names[] = {".backsound-upload-1-1.part", ".backsound-upload-2-7.part", ".keep",
                                        ".backsound-upload-3", "a.part"};
    char path[600];
    for(size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
    {
        snprintf(path, sizeof(path), "%s/%s", g_upload_dir, names[i]);
        FILE* f = fopen(path, "w");
        CHECK(f != NULL);
        if(f)
            fclose(f);
    }
    CHECK_EQ_INT(upload_sweep(g_upload_dir), 2);
    CHECK_EQ_INT(hidden_files(g_upload_dir), 2);
    CHECK_EQ_INT(file_size(g_upload_dir, "a.part"), 0);
    for(size_t i = 2; i < sizeof(names) / sizeof(names[0]); i++)
    {
        snprintf(path, sizeof(path), "%s/%s", g_upload_dir, names[i]);
        unlink(path);
    }
}

/* Names: an audio file's, without a path, a control character or a leading dot,
   valid UTF-8, 200 bytes at most. */
static void upload_names(void)
{
    char longest[UPLOAD_NAME_MAX + 2];
    memset(longest, 'a', sizeof(longest));
    memcpy(longest + UPLOAD_NAME_MAX - 4, ".mp3", 5);
    CHECK(upload_name_ok(longest));
    longest[UPLOAD_NAME_MAX - 4] = 'a';
    memcpy(longest + UPLOAD_NAME_MAX - 3, ".mp3", 5);
    CHECK(!upload_name_ok(longest));
    CHECK(upload_name_ok("a.mp3"));
    CHECK(upload_name_ok("a.FLAC") && upload_name_ok("b.m4a") && upload_name_ok("c.opus") && upload_name_ok("d.wav"));
    CHECK(!upload_name_ok("a.mp4") && !upload_name_ok("a.flac.txt"));
    CHECK(upload_name_ok("Pluie d\xc3\xa9j\xc3\xa0 (live).MP3"));
    CHECK(upload_name_ok("\xef\xbf\xbd.mp3"));
    CHECK(!upload_name_ok(".mp3"));
    CHECK(!upload_name_ok(".hidden.mp3"));
    CHECK(!upload_name_ok("a.txt"));
    CHECK(!upload_name_ok("a.mp3.part"));
    CHECK(!upload_name_ok("../a.mp3"));
    CHECK(!upload_name_ok("a/b.mp3"));
    CHECK(!upload_name_ok("a\\b.mp3"));
    CHECK(!upload_name_ok("a\nb.mp3"));
    CHECK(!upload_name_ok("a\x7f.mp3"));
    CHECK(!upload_name_ok("\xff\xfe.mp3"));
    CHECK(!upload_name_ok("\xc0\xaf.mp3")); /* an overlong slash */
}

/* Files sent from the page land in the folder whole, checked as MPEG
   audio, never over another file; everything else leaves nothing. */
static void uploads(struct web* w, const char* data_dir)
{
    static char out[8192];
    char path[512];
    snprintf(path, sizeof(path), "%s/cbr44.mp3", data_dir);
    FILE* f = fopen(path, "rb");
    CHECK(f != NULL);
    if(!f)
        return;
    static char mp3[1 << 20];
    size_t len = fread(mp3, 1, sizeof(mp3), f);
    fclose(f);
    CHECK(len > 1000 && len < sizeof(mp3));

    /* Off until the service gives a folder. */
    CHECK_EQ_INT(send_file("name=a.mp3", mp3, len, len, NULL, 0, out, sizeof(out)), 404);
    snprintf(g_upload_dir, sizeof(g_upload_dir), "%s/up", g_dir);
    mkdir(g_upload_dir, 0777);
    struct upload_limits lim = {.max_bytes = (long long)len};
    web_set_uploads(w, upload_dir, &lim);

    /* Before sending: the name, the size, the room. */
    CHECK_EQ_INT(check_file("name=x.mp3&size=100", out, sizeof(out)), 204);
    CHECK_EQ_INT(check_file("name=x.txt&size=100", out, sizeof(out)), 415);
    CHECK_EQ_INT(check_file("name=..%2Fx.mp3&size=100", out, sizeof(out)), 415);
    CHECK_EQ_INT(check_file("name=x.mp3&size=0", out, sizeof(out)), 400);
    snprintf(path, sizeof(path), "name=x.mp3&size=%zu", len + 1);
    CHECK_EQ_INT(check_file(path, out, sizeof(out)), 413);
    struct upload_limits full = {.max_bytes = (long long)len, .reserve_bytes = 1LL << 62};
    web_set_uploads(w, upload_dir, &full);
    CHECK_EQ_INT(check_file("name=x.mp3&size=100", out, sizeof(out)), 507);
    CHECK_EQ_INT(send_file("name=x.mp3", mp3, len, len, NULL, 0, out, sizeof(out)), 507);
    web_set_uploads(w, upload_dir, &lim);

    /* A file, head and body together, then apart: stored as sent; the
       same name again gets " (2)". */
    const char* name = "Pluie d\xc3\xa9j\xc3\xa0.mp3";
    CHECK_EQ_INT(send_file("name=Pluie%20d%C3%A9j%C3%A0.mp3", mp3, len, len, NULL, 0, out, sizeof(out)), 201);
    CHECK(strstr(out, "{\"name\":\"Pluie d\xc3\xa9j\xc3\xa0.mp3\"}") != NULL);
    CHECK_EQ_INT(file_size(g_upload_dir, name), (long long)len);
    CHECK_EQ_INT(send_file("name=Pluie%20d%C3%A9j%C3%A0.mp3", mp3, len, len, NULL, 1, out, sizeof(out)), 201);
    CHECK(strstr(out, "\"Pluie d\xc3\xa9j\xc3\xa0 (2).mp3\"") != NULL);
    CHECK_EQ_INT(file_size(g_upload_dir, "Pluie d\xc3\xa9j\xc3\xa0 (2).mp3"), (long long)len);
    CHECK_EQ_INT(hidden_files(g_upload_dir), 0);

    /* Refused, leaving nothing: not MPEG audio, a bad name, too large, no
       length, no X-BackSound header, a page of another site. */
    static char text[4096];
    memset(text, 'x', sizeof(text));
    CHECK_EQ_INT(send_file("name=t.mp3", text, sizeof(text), sizeof(text), NULL, 0, out, sizeof(out)), 415);
    CHECK_EQ_INT(file_size(g_upload_dir, "t.mp3"), -1);
    CHECK_EQ_INT(send_file("name=..%2F..%2Fescape.mp3", mp3, len, len, NULL, 0, out, sizeof(out)), 415);
    CHECK_EQ_INT(file_size(g_dir, "escape.mp3"), -1);
    CHECK_EQ_INT(send_file("name=.h.mp3", mp3, len, len, NULL, 0, out, sizeof(out)), 415);
    CHECK_EQ_INT(send_file("name=a%00.mp3", mp3, len, len, NULL, 0, out, sizeof(out)), 415);
    CHECK_EQ_INT(send_file("name=big.mp3", mp3, len, len + 1, NULL, 0, out, sizeof(out)), 413);
    CHECK_EQ_INT(send_file("name=n.mp3", mp3, len, len, "X-BackSound: 1\r\nTransfer-Encoding: chunked\r\n", 0, out,
                           sizeof(out)), 411);
    CHECK_EQ_INT(send_file("name=n.mp3", mp3, len, len, "X-Other: 1\r\n", 0, out, sizeof(out)), 403);
    CHECK_EQ_INT(send_file("name=n.mp3", mp3, len, len, "X-BackSound: 1\r\nOrigin: http://evil.example\r\n", 0, out,
                           sizeof(out)), 403);
    CHECK_EQ_INT(file_size(g_upload_dir, "big.mp3") + file_size(g_upload_dir, "n.mp3"), -2);
    CHECK_EQ_INT(hidden_files(g_upload_dir), 0);

    /* A page gone halfway: no file, no temporary one, and the next comes. */
    int fd = start_upload("cut.mp3", mp3, len / 2, (long long)len);
    CHECK(wait_hidden(g_upload_dir, 1));
    close(fd);
    CHECK(wait_hidden(g_upload_dir, 0));
    CHECK_EQ_INT(file_size(g_upload_dir, "cut.mp3"), -1);
    CHECK_EQ_INT(send_file("name=after.mp3", mp3, len, len, NULL, 0, out, sizeof(out)), 201);

    promised_space(w, mp3, len);
    slow_upload(w, mp3, len);
    swept();
}

static int code_of(const char* answer)
{
    int code = 0;
    sscanf(answer, "HTTP/1.1 %d", &code);
    return code;
}

static int request(const char* method, const char* target, const char* extra, char* out, size_t cap)
{
    char raw[1024];
    snprintf(raw, sizeof(raw), "%s %s HTTP/1.1\r\nHost: 192.0.2.10:%d\r\n%s\r\n", method, target, g_port,
             extra ? extra : "");
    exchange(raw, out, cap);
    return code_of(out);
}

/* The texts of key in lang, as the page's JSON has them. */
static void json_text(char* out, size_t len, int lang, const char* key)
{
    snprintf(out, len, "\"%s\":\"%s\"", key, i18n_text(lang, key));
}

/* The page comes with its texts in the language in use, every key of
   the page there; the status names that language, and /api/strings gives
   its texts again when it changes. */
static void page_language(void)
{
    static char out[65536];
    char want[256];
    int ar = find_language("ar");
    CHECK(ar > 0);
    CHECK_EQ_INT(request("GET", "/", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "BACKSOUND_TEXTS") == NULL);
    CHECK(strstr(out, "let strings = {\"lang\":\"en\",\"rtl\":0,\"texts\":{") != NULL);
    for(size_t k = 0; k < i18n_key_count; k++)
    {
        if(strncmp(i18n_keys[k], "page.", 5) != 0)
            continue;
        json_text(want, sizeof(want), 0, i18n_keys[k]);
        CHECK(strstr(out, want) != NULL);
    }
    CHECK_EQ_INT(request("GET", "/api/status", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "\"lang\":\"en\"") != NULL);

    i18n_use(ar);
    CHECK_EQ_INT(request("GET", "/api/status", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "\"lang\":\"ar\"") != NULL);
    CHECK_EQ_INT(request("GET", "/api/strings", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "Content-Type: application/json") != NULL);
    CHECK(strstr(out, "{\"lang\":\"ar\",\"rtl\":1,\"texts\":{") != NULL);
    json_text(want, sizeof(want), ar, "page.files");
    CHECK(strstr(out, want) != NULL);
    CHECK(strstr(out, "\"app.") == NULL); /* the page's texts only */
    CHECK_EQ_INT(request("GET", "/", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "let strings = {\"lang\":\"ar\",\"rtl\":1,") != NULL);
    i18n_use(0);
}

static int command(const char* target)
{
    char out[1024];
    return request("POST", target, "X-BackSound: 1\r\n", out, sizeof(out));
}

/* Waits until the player's status satisfies pred. */
static int wait_for(struct player* p, int (*pred)(const struct bs_status*))
{
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        struct bs_status st;
        player_status(p, &st);
        if(pred(&st))
            return 1;
        usleep(STEP_US);
    }
    return 0;
}

static int playing(const struct bs_status* st)
{
    return st->state == BS_STATE_PLAYING;
}

static int stopped(const struct bs_status* st)
{
    return st->state == BS_STATE_STOPPED;
}

/* Reads from the one listener until text arrives after the previous
   match (one read may carry several events); 1 when it did. */
static int wait_event(int fd, const char* text)
{
    static char buf[65536];
    static size_t n, from;
    for(int t = 0; t < TIMEOUT_US; t += STEP_US)
    {
        const char* hit = strstr(buf + from, text);
        if(hit)
        {
            from = (size_t)(hit - buf) + strlen(text);
            return 1;
        }
        if(n + 1 >= sizeof(buf))
            return 0;
        ssize_t got = recv(fd, buf + n, sizeof(buf) - 1 - n, MSG_DONTWAIT);
        if(got > 0)
        {
            n += (size_t)got;
            buf[n] = 0;
        }
        else
            usleep(STEP_US);
    }
    return 0;
}

int main(int argc, char** argv)
{
    const char* data = argc > 1 ? argv[1] : "tests/data";
    snprintf(g_dir, sizeof(g_dir), "/tmp/bs_web_%d", (int)getpid());
    mkdir(g_dir, 0777);
    char cmd[1024], src[512], dst[512];
    snprintf(src, sizeof(src), "%s/cbr44.mp3", data);
    snprintf(dst, sizeof(dst), "%s/a.mp3", g_dir);
    copy_file(src, dst);
    snprintf(src, sizeof(src), "%s/s48.mp3", data);
    snprintf(dst, sizeof(dst), "%s/b \"quoted\".mp3", g_dir);
    copy_file(src, dst);

    fake_decoder_set(0, 0, 0);
    fake_output_set(0, 20000); /* about real time */
    struct player_settings set = {70, BS_REPEAT_OFF, 15, 90};
    struct player* p;
    CHECK_EQ_INT(player_create(&p, &set, on_change, NULL), 0);
    struct web* w;
    CHECK_EQ_INT(web_start(&w, p, FIRST_PORT, LAST_PORT, on_settings, roots), 0);
    pthread_mutex_lock(&g_lock);
    g_web = w;
    pthread_mutex_unlock(&g_lock);
    g_port = web_port(w);
    CHECK(g_port >= FIRST_PORT && g_port <= LAST_PORT);

    static char out[65536];
    /* The page and the status. */
    CHECK_EQ_INT(request("GET", "/", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "Content-Type: text/html") != NULL);
    CHECK(strstr(out, "<title>BackSound</title>") != NULL);
    CHECK_EQ_INT(request("GET", "/api/status", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "\"state\":\"stopped\"") != NULL);
    CHECK(strstr(out, "\"volume\":70") != NULL);
    page_language();
    CHECK_EQ_INT(request("GET", "/nope", NULL, out, sizeof(out)), 404);
    CHECK_EQ_INT(request("DELETE", "/", NULL, out, sizeof(out)), 405);

    /* Pages reaching the console through a borrowed name are turned away. */
    exchange("GET /api/status HTTP/1.1\r\nHost: evil.example:18080\r\n\r\n", out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 403);
    exchange("GET /api/status HTTP/1.1\r\n\r\n", out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 403);
    exchange("GET /api/status HTTP/1.1\r\nHost: localhost:18080\r\n\r\n", out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 200);

    /* The library, with names escaped for JSON. */
    CHECK_EQ_INT(request("GET", "/api/library", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "\"version\":1") != NULL);
    CHECK(strstr(out, "/a.mp3\"") != NULL);
    CHECK(strstr(out, "b \\\"quoted\\\".mp3") != NULL);

    /* Commands need the header; bad values are refused. */
    CHECK_EQ_INT(request("POST", "/api/volume?v=40", NULL, out, sizeof(out)), 403);
    CHECK_EQ_INT(command("/api/volume?v=140"), 400);
    CHECK_EQ_INT(command("/api/volume?v=4x"), 400);
    CHECK_EQ_INT(command("/api/skip?d=3"), 400);
    CHECK_EQ_INT(command("/api/what"), 404);
    CHECK_EQ_INT(command("/api/volume?v=40"), 204);
    struct bs_status st;
    player_status(p, &st);
    CHECK_EQ_INT(st.volume, 40);
    pthread_mutex_lock(&g_lock);
    CHECK(g_saves >= 1);
    CHECK_EQ_INT(g_saved.volume, 40);
    pthread_mutex_unlock(&g_lock);

    /* The live status: at once, then at each change. */
    int listener = inet_connect_local(g_port);
    CHECK(listener >= 0);
    char raw[512];
    snprintf(raw, sizeof(raw), "GET /api/events HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n\r\n", g_port);
    net_send_all(listener, raw, strlen(raw));
    CHECK(wait_event(listener, "text/event-stream"));
    CHECK(wait_event(listener, "\"volume\":40"));
    CHECK_EQ_INT(command("/api/volume?v=45"), 204);
    CHECK(wait_event(listener, "\"volume\":45"));

    /* A play names a file of the library version the page lists. */
    CHECK_EQ_INT(command("/api/play?i=0&v=7"), 409);
    CHECK_EQ_INT(command("/api/play?i=9&v=1"), 409);
    CHECK_EQ_INT(command("/api/play?i=0&v=1"), 204);
    CHECK(wait_for(p, playing));
    CHECK(wait_event(listener, "\"state\":\"playing\""));
    player_status(p, &st);
    CHECK(strstr(st.path, "/a.mp3") != NULL);
    CHECK_EQ_INT(command("/api/toggle"), 204);
    CHECK(wait_event(listener, "\"state\":\"paused\""));
    CHECK_EQ_INT(command("/api/stop"), 204);
    CHECK(wait_for(p, stopped));

    /* A header in the body is not a header: a page of another site can
       send a text body to the console without a preflight. */
    snprintf(raw, sizeof(raw),
             "POST /api/volume?v=10 HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nContent-Type: text/plain\r\n"
             "Content-Length: 16\r\n\r\nX-BackSound: 1\r\n",
             g_port);
    exchange(raw, out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 403);
    /* A browser names the page's site in Origin: only the console's own. */
    CHECK_EQ_INT(request("POST", "/api/volume?v=50", "X-BackSound: 1\r\nOrigin: http://evil.example\r\n", out,
                         sizeof(out)),
                 403);
    char extra[256];
    snprintf(extra, sizeof(extra), "X-BackSound: 1\r\nOrigin: http://192.0.2.10:%d\r\n", g_port);
    CHECK_EQ_INT(request("POST", "/api/volume?v=50", extra, out, sizeof(out)), 204);
    player_status(p, &st);
    CHECK_EQ_INT(st.volume, 50);
    /* A host name too long to keep is refused, not cut to its digits. */
    char host[300] = "";
    for(int i = 0; i < 70; i++)
        strcat(host, "1.");
    strcat(host, "rebind.example");
    snprintf(raw, sizeof(raw), "GET /api/status HTTP/1.1\r\nHost: %s\r\n\r\n", host);
    exchange(raw, out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 403);
    /* The request line is one line, its target whole. */
    snprintf(raw, sizeof(raw), "POST\r\n/api/stop HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nX-BackSound: 1\r\n\r\n", g_port);
    exchange(raw, out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 400);
    char target[700] = "/";
    memset(target + 1, 'a', 600);
    target[601] = 0;
    CHECK_EQ_INT(request("GET", target, NULL, out, sizeof(out)), 414);
    /* No Content-Length on a 204. */
    CHECK_EQ_INT(request("POST", "/api/volume?v=45", "X-BackSound: 1\r\n", out, sizeof(out)), 204);
    CHECK(strstr(out, "Content-Length") == NULL);

    /* A client that sends its request a byte at a time is let go once the
       whole request took too long, not only when one read does. */
    int slow = inet_connect_local(g_port);
    CHECK(slow >= 0);
    net_send_all(slow, "GET / HTTP/1.1\r\n", 16);
    long long t0 = clock_now_ms(), closed_at = 0;
    while(!closed_at && clock_now_ms() - t0 < 15000)
    {
        usleep(400000);
        if(send(slow, "X: y\r\n", 6, MSG_NOSIGNAL) != 6)
            closed_at = clock_now_ms();
        else if(recv(slow, out, sizeof(out) - 1, MSG_DONTWAIT) >= 0)
            closed_at = clock_now_ms(); /* an answer, or the end of the stream */
    }
    CHECK(closed_at && closed_at - t0 >= 4000 && closed_at - t0 <= 7000);
    close(slow);

    /* Before web_set_tls(), a browser trying https:// on this port gets a
       TLS alert at once, so it can fall back to http://, and the connection
       ends. The hello is sent in two parts, as a large one arrives in two
       segments. */
    int tls = inet_connect_local(g_port);
    CHECK(tls >= 0);
    unsigned char hello[1800];
    memset(hello, 0x41, sizeof(hello));
    memcpy(hello, "\x16\x03\x01\x07\x03\x01\x00\x06\xff\x03\x03", 11);
    net_send_all(tls, hello, 1000);
    long long tls_from = clock_now_ms();
    unsigned char alert[16];
    ssize_t got = recv(tls, alert, sizeof(alert), 0);
    CHECK(clock_now_ms() - tls_from < 1000);
    CHECK_EQ_INT(got, 7);
    CHECK(!memcmp(alert, "\x15\x03\x01\x00\x02\x02\x28", 7));
    net_send_all(tls, hello + 1000, sizeof(hello) - 1000);
    CHECK_EQ_INT(recv(tls, alert, sizeof(alert), 0), 0);
    close(tls);

    /* A refused TLS client that keeps sending a byte at a time is let go
       once the drain's time is over, not at each byte's leisure. The
       server half-closes after the alert: only a failing write tells that
       it closed for good. */
    tls = inet_connect_local(g_port);
    net_send_all(tls, hello, 16);
    CHECK_EQ_INT(recv(tls, alert, sizeof(alert), 0), 7);
    long long drip_from = clock_now_ms(), ended = 0;
    while(!ended && clock_now_ms() - drip_from < 6000)
    {
        usleep(300000);
        if(send(tls, "A", 1, MSG_NOSIGNAL) != 1)
            ended = clock_now_ms();
    }
    CHECK(ended && ended - drip_from < 2500);
    close(tls);

    test_secure(p, w);

    /* Request headers past the limit. */
    char* big = malloc(12000);
    memset(big, 'a', 11999);
    big[11999] = 0;
    memcpy(big, "GET / HTTP/1.1\r\nX: ", 19);
    exchange(big, out, sizeof(out));
    CHECK_EQ_INT(code_of(out), 431);
    free(big);

    upload_names();
    uploads(w, data);
    /* The page's list shows the files added. */
    CHECK_EQ_INT(request("GET", "/api/library", NULL, out, sizeof(out)), 200);
    CHECK(strstr(out, "/up/Pluie d\xc3\xa9j\xc3\xa0 (2).mp3\"") != NULL);

    /* Stop with a page still listening and a request half sent: at once,
       and no push may reach the freed server. */
    int half = inet_connect_local(g_port);
    CHECK(half >= 0);
    net_send_all(half, "GET / HTTP/1.1\r\n", 16);
    usleep(100000); /* its thread is reading */
    pthread_mutex_lock(&g_lock);
    g_web = NULL;
    pthread_mutex_unlock(&g_lock);
    long long stop_from = clock_now_ms();
    web_stop(w);
    CHECK(clock_now_ms() - stop_from < 1000);
    close(half);
    CHECK(inet_connect_local(g_port) < 0);
    close(listener);
    player_destroy(p);

    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_dir);
    CHECK(system(cmd) == 0);
    return check_report("test_web");
}
