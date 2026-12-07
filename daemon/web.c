#include "web.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "http.h"
#include "i18n.h"
#include "inet.h"
#include "io.h"
#include "json.h"
#include "mic.h"
#include "net.h"
#include "protocol.h"
#include "tls.h"
#include "trace.h"
#include "upload.h"
#include "ws.h"

/* web/index.html, embedded by tools/embed_web.py (a 0 follows it). */
extern const unsigned char web_page[];
extern const size_t web_page_size;
/* Where the page takes its texts. */
#define TEXTS_MARK "/*BACKSOUND_TEXTS*/null"

#define LISTEN_BACKLOG  8
#define MAX_CONNECTIONS 8    /* requests handled at once */
#define MAX_LISTENERS   8    /* pages receiving the live status */
#define SEND_TIMEOUT_MS 5000 /* per send: a page that stops reading is let go */
/* web_stop() wakes accept() with a connection; tried again while
   descriptors run short (requests ending free theirs). */
#define WAKE_TRIES      50
#define WAKE_RETRY_US   20000
/* A scan from a request takes about 8 KB (4 folder levels of 1 KB paths,
   a file's tags); TLS as much at most (a key and a certificate made, a
   TLS 1.3 handshake, a read and a write: 8.2 KB measured on the host). */
#define CONN_STACK      (64 * 1024)
/* A seek moves by less than a day. */
#define MAX_SEEK_MS     (24 * 3600 * 1000L)
/* A page sends its microphone without a break (silence included): one
   quiet for this long is gone. */
#define MIC_IDLE_MS     5000
/* Files received at once. */
#define MAX_UPLOADS     2

struct web
{
    int fd;
    int port;
    pthread_t thread;
    struct player* player;
    player_settings_fn on_settings;
    web_roots_fn roots;

    pthread_mutex_t lock; /* the fields up to lib_lock */
    pthread_cond_t idle;  /* connections reached 0 */
    int connections;
    /* The requests' sockets (-1: free), shut down by web_stop(); a number
       leaves the table before its socket is closed. */
    int conn_fd[MAX_CONNECTIONS];
    int quitting;
    struct io* listener[MAX_LISTENERS]; /* oldest first */
    int nlisteners;
    /* The microphone (web_set_mic): it comes over WebSocket from a secure
       page only. */
    struct mic* mic;
    /* The folder of the TLS key and certificate (web_set_tls): empty, no
       TLS. */
    char tls_dir[256];
    /* Files from the page (web_set_uploads): NULL, none taken. */
    web_upload_dir_fn upload_dir;
    struct upload_limits upload_limits;
    int uploads; /* under way */

    pthread_mutex_t tls_lock; /* making tls */
    struct tls* tls;          /* made at the first secure connection */

    /* Held during a scan, never by web_push(): the audio thread must not
       wait for a disk. */
    pthread_mutex_t lib_lock;
    struct library lib;
    uint64_t lib_signature;
    unsigned lib_version; /* a play names a file by its index in one version */
    int lib_scanned;
};

struct conn
{
    struct web* w;
    int fd;
    int slot;   /* in conn_fd */
    char ip[16]; /* the client's address, for the trace */
};

/* ------------------------------------------------------------------ */
/* JSON                                                                */

static void status_json(struct web* w, struct jbuf* b)
{
    struct bs_status st;
    player_status(w->player, &st);
    static const char* const kState[] = {"stopped", "playing", "paused"};
    jb_fmt(b, "{\"state\":\"%s\",\"path\":", st.state < 3 ? kState[st.state] : "stopped");
    jb_str(b, st.path);
    jb_fmt(b, ",\"position_ms\":%lld,\"duration_ms\":%lld,\"volume\":%u,\"repeat\":%u,\"error\":%d,\"error_site\":%u",
           (long long)st.position_ms, (long long)st.duration_ms, st.volume, st.repeat, st.error, st.error_site);
    jb_fmt(b, ",\"mic_enabled\":%u,\"mic_live\":%u,\"mic_muted\":%u,\"mic_volume\":%u", st.mic_enabled, st.mic_live,
           st.mic_muted, st.mic_volume);
    jb_fmt(b, ",\"seek_back_s\":%u,\"seek_forward_s\":%u", st.seek_back_s, st.seek_forward_s);
    jb_fmt(b, ",\"lang\":\"%s\"}", i18n_langs[i18n_in_use()].code);
}

/* The page's texts (keys "page.*") in the language in use, English where
   it lacks one. */
static void strings_json(struct jbuf* b)
{
    int lang = i18n_in_use();
    jb_fmt(b, "{\"lang\":\"%s\",\"rtl\":%d,\"texts\":{", i18n_langs[lang].code, i18n_langs[lang].rtl);
    const char* sep = "";
    for(size_t i = 0; i < i18n_key_count; i++)
    {
        if(strncmp(i18n_keys[i], "page.", 5) != 0)
            continue;
        jb_raw(b, sep);
        jb_str(b, i18n_keys[i]);
        jb_raw(b, ":");
        jb_str(b, i18n_text(lang, i18n_keys[i]));
        sep = ",";
    }
    jb_raw(b, "}}");
}

/* The page, its texts in the language in use in place of TEXTS_MARK: it
   shows in that language from the start. */
static void page_html(struct jbuf* b)
{
    const char* page = (const char*)web_page;
    const char* mark = strstr(page, TEXTS_MARK);
    if(!mark)
    {
        jb_put(b, page, web_page_size);
        return;
    }
    jb_put(b, page, (size_t)(mark - page));
    strings_json(b);
    const char* rest = mark + strlen(TEXTS_MARK);
    jb_put(b, rest, web_page_size - (size_t)(rest - page));
}

/* The library as the page lists it; scanned again when its files changed
   since the last scan. Called with lib_lock held. */
static void library_json(struct web* w, struct jbuf* b)
{
    struct library_roots r;
    w->roots(&r);
    uint64_t sig = library_signature(r.list, r.n);
    if(!w->lib_scanned || sig != w->lib_signature)
    {
        library_scan(&w->lib, r.list, r.n, r.usb_from);
        w->lib_signature = sig;
        w->lib_version++;
        w->lib_scanned = 1;
        trace("web: %zu files listed", w->lib.count);
    }
    jb_fmt(b, "{\"version\":%u,\"tracks\":[", w->lib_version);
    for(size_t i = 0; i < w->lib.count; i++)
    {
        const struct track* t = &w->lib.items[i];
        jb_raw(b, i ? ",{\"p\":" : "{\"p\":");
        jb_str(b, t->path);
        jb_raw(b, ",\"t\":");
        jb_str(b, t->title);
        jb_raw(b, ",\"s\":");
        jb_str(b, t->subtitle);
        jb_fmt(b, ",\"d\":%u,\"u\":%u}", t->duration_ms, t->on_usb);
    }
    jb_raw(b, "]}");
}

/* ------------------------------------------------------------------ */
/* Live status                                                         */

static void drop_listener(struct web* w, int i)
{
    struct io* io = w->listener[i];
    io_end(io);
    close(io->fd);
    free(io);
    memmove(&w->listener[i], &w->listener[i + 1], sizeof(w->listener[0]) * (size_t)(w->nlisteners - i - 1));
    w->nlisteners--;
}

/* Sends one event to every page listening; called with lock held. */
static void send_event_locked(struct web* w, const char* data, size_t len)
{
    for(int i = 0; i < w->nlisteners;)
    {
        if(io_write_now(w->listener[i], data, len) == 0)
            i++;
        else
            drop_listener(w, i); /* gone, or behind: it reconnects */
    }
}

static int status_event(struct web* w, struct jbuf* b)
{
    jb_raw(b, "data: ");
    status_json(w, b);
    jb_raw(b, "\n\n");
    return b->failed ? -1 : 0;
}

void web_push(struct web* w)
{
    if(!w)
        return;
    struct jbuf b = {0};
    if(status_event(w, &b) == 0)
    {
        pthread_mutex_lock(&w->lock);
        send_event_locked(w, b.p, b.n);
        pthread_mutex_unlock(&w->lock);
    }
    free(b.p);
}

/* GET /api/events: the stream stays open; the connection's thread ends
   and the connection is kept as a listener, its socket leaving conn_fd
   (slot) as it joins the listeners, which may close it. Returns 1 when
   kept. */
static int start_listener(struct web* w, struct io* io, int slot)
{
    static const char kHead[] = "HTTP/1.1 200 OK\r\n"
                                "Content-Type: text/event-stream\r\n"
                                "Cache-Control: no-store\r\n"
                                "X-Content-Type-Options: nosniff\r\n"
                                "Connection: keep-alive\r\n\r\n"
                                "retry: 2000\n\n";
    struct jbuf b = {0};
    jb_put(&b, kHead, sizeof(kHead) - 1);
    int kept = 0;
    if(status_event(w, &b) == 0 && io_write(io, b.p, b.n) == 0)
    {
        pthread_mutex_lock(&w->lock);
        if(!w->quitting)
        {
            if(w->nlisteners == MAX_LISTENERS)
                drop_listener(w, 0); /* the oldest page */
            w->listener[w->nlisteners++] = io;
            w->conn_fd[slot] = -1;
            kept = 1;
        }
        pthread_mutex_unlock(&w->lock);
    }
    free(b.p);
    return kept;
}

/* ------------------------------------------------------------------ */
/* Requests                                                            */

static void save_settings(struct web* w)
{
    struct player_settings set;
    player_get_settings(w->player, &set);
    if(w->on_settings)
        w->on_settings(&set);
}

static struct mic* web_mic(struct web* w)
{
    pthread_mutex_lock(&w->lock);
    struct mic* m = w->mic;
    pthread_mutex_unlock(&w->lock);
    return m;
}

/* POST /api/mic_mute?m=0|1, /api/mic_volume?v=0..100: the HTTP code. */
static int mic_command(struct web* w, const char* name, const char* query)
{
    struct mic* m = web_mic(w);
    long v;
    if(!m)
        return 404;
    if(!strcmp(name, "mic_mute"))
    {
        if(http_query_long(query, "m", &v) != 0 || (v != 0 && v != 1))
            return 400;
        mic_set_muted(m, (int)v);
        return 204;
    }
    if(strcmp(name, "mic_volume") != 0)
        return 404;
    if(http_query_long(query, "v", &v) != 0 || v < 0 || v > 100)
        return 400;
    mic_set_volume(m, (uint32_t)v);
    save_settings(w);
    return 204;
}

/* POST /api/<name>?<query>: the HTTP code. */
static int command(struct web* w, const char* name, const char* query)
{
    long v;
    if(!strcmp(name, "toggle"))
        player_request(w->player, BS_CMD_TOGGLE_PAUSE, 0, NULL);
    else if(!strcmp(name, "stop"))
        player_request(w->player, BS_CMD_STOP, 0, NULL);
    else if(!strcmp(name, "skip"))
    {
        if(http_query_long(query, "d", &v) != 0 || (v != 1 && v != -1))
            return 400;
        player_request(w->player, BS_CMD_SKIP, (int32_t)v, NULL);
    }
    else if(!strcmp(name, "seek"))
    {
        if(http_query_long(query, "ms", &v) != 0 || v < -MAX_SEEK_MS || v > MAX_SEEK_MS)
            return 400;
        player_request(w->player, BS_CMD_SEEK, (int32_t)v, NULL);
    }
    else if(!strcmp(name, "volume"))
    {
        if(http_query_long(query, "v", &v) != 0 || v < 0 || v > 100)
            return 400;
        player_request(w->player, BS_CMD_VOLUME, (int32_t)v, NULL);
        save_settings(w);
    }
    else if(!strcmp(name, "repeat"))
    {
        if(http_query_long(query, "r", &v) != 0 || v < BS_REPEAT_OFF || v > BS_REPEAT_FOLDER)
            return 400;
        player_request(w->player, BS_CMD_REPEAT, (int32_t)v, NULL);
        save_settings(w);
    }
    else if(!strcmp(name, "play"))
    {
        long i, version;
        if(http_query_long(query, "i", &i) != 0 || http_query_long(query, "v", &version) != 0)
            return 400;
        char path[BS_PATH_MAX];
        pthread_mutex_lock(&w->lib_lock);
        int stale = !w->lib_scanned || (unsigned long)version != w->lib_version || i < 0 || (size_t)i >= w->lib.count;
        if(!stale)
            snprintf(path, sizeof(path), "%s", w->lib.items[i].path);
        pthread_mutex_unlock(&w->lib_lock);
        if(stale)
            return 409; /* the page lists an older library */
        player_request(w->player, BS_CMD_PLAY, 0, path);
    }
    else if(!strncmp(name, "mic_", 4))
        return mic_command(w, name, query);
    else
        return 404;
    return 204;
}

/* The address the certificate names: the console's on its network. */
static void cert_address(char* out, size_t len)
{
    if(inet_local_address(out, len) != 0)
        snprintf(out, len, "127.0.0.1");
}

/* TLS once its folder is set, whatever the microphone's setting: a page
   opened over https:// keeps working when the microphone is turned off.
   Made at the first secure connection; NULL without the folder, or when
   it cannot be made. */
static struct tls* secure_ready(struct web* w)
{
    pthread_mutex_lock(&w->lock);
    char dir[sizeof(w->tls_dir)];
    memcpy(dir, w->tls_dir, sizeof(dir));
    pthread_mutex_unlock(&w->lock);
    if(!dir[0])
        return NULL;
    pthread_mutex_lock(&w->tls_lock);
    if(!w->tls)
    {
        char ip[16];
        cert_address(ip, sizeof(ip));
        if(tls_open(&w->tls, dir, ip) != 0)
            w->tls = NULL;
    }
    struct tls* t = w->tls;
    pthread_mutex_unlock(&w->tls_lock);
    return t;
}

struct mic_feed
{
    struct mic* m;
    unsigned id;
};

static int feed(void* ctx, const void* data, size_t len)
{
    struct mic_feed* f = ctx;
    return mic_push(f->m, f->id, data, len);
}

/* GET /api/mic: a WebSocket carrying the microphone of the page's
   computer, from the console's own secure page while the setting is on. */
static void mic_stream(struct web* w, struct io* io, const char* ip, const char* head, const char* host)
{
    char upgrade[16], key[32], version[8];
    if(!io->tls)
    {
        http_refuse(io, 403, ip, "microphone over plain HTTP");
        return;
    }
    if(http_header(head, "Upgrade", upgrade, sizeof(upgrade)) != 0 || strcasecmp(upgrade, "websocket") != 0 ||
       http_header(head, "Sec-WebSocket-Key", key, sizeof(key)) != 0 ||
       http_header(head, "Sec-WebSocket-Version", version, sizeof(version)) != 0 || strcmp(version, "13") != 0)
    {
        http_refuse(io, 400, ip, "not a WebSocket upgrade");
        return;
    }
    if(!http_origin_allowed(head, host, 1, 1))
    {
        http_refuse(io, 403, ip, "microphone from the page of another site");
        return;
    }
    struct mic_feed f = {web_mic(w), 0};
    f.id = f.m ? mic_begin(f.m) : 0;
    if(!f.id)
    {
        http_refuse(io, 403, ip, "microphone setting off");
        return;
    }
    trace("web: microphone from %s", ip);
    if(ws_accept(io, key) == 0)
        ws_run(io, MIC_IDLE_MS, feed, &f);
    mic_end(f.m, f.id);
}

/* Returns 1 when the connection became a listener. */
static int get(struct web* w, struct io* io, int slot, const char* ip, const char* head, const char* target,
               const char* host)
{
    struct jbuf b = {0};
    if(!strcmp(target, "/"))
    {
        char agent[256];
        int rc = http_header(head, "User-Agent", agent, sizeof(agent));
        trace("web: page sent to %s over %s (%s)", ip, io->tls ? "https" : "http",
              rc == 0 ? agent : rc == -1 ? "no user agent" : "long user agent");
        page_html(&b);
        http_respond_jbuf(io, 200, "text/html; charset=utf-8", &b);
    }
    else if(!strcmp(target, "/api/status"))
    {
        status_json(w, &b);
        http_respond_jbuf(io, 200, "application/json", &b);
    }
    else if(!strcmp(target, "/api/strings"))
    {
        strings_json(&b);
        http_respond_jbuf(io, 200, "application/json", &b);
    }
    else if(!strcmp(target, "/api/library"))
    {
        pthread_mutex_lock(&w->lib_lock);
        library_json(w, &b);
        pthread_mutex_unlock(&w->lib_lock);
        http_respond_jbuf(io, 200, "application/json", &b);
    }
    else if(!strcmp(target, "/api/events"))
        return start_listener(w, io, slot);
    else if(!strcmp(target, "/api/mic"))
        mic_stream(w, io, ip, head, host);
    else
        http_respond_code(io, 404);
    return 0;
}

/* The page's files, MAX_UPLOADS at once: each holds a connection while it
   comes. */
static void upload(struct web* w, struct io* io, const char* ip, const char* head, const char* query, int check,
                   const char* body, size_t have)
{
    pthread_mutex_lock(&w->lock);
    web_upload_dir_fn dir_fn = w->upload_dir;
    struct upload_limits lim = w->upload_limits;
    int busy = !check && w->uploads >= MAX_UPLOADS;
    if(dir_fn && !check && !busy)
        w->uploads++;
    pthread_mutex_unlock(&w->lock);
    if(!dir_fn)
    {
        http_respond_code(io, 404);
        return;
    }
    upload_request(io, ip, head, query, check, busy, dir_fn, &lim, body, have);
    if(!check && !busy)
    {
        pthread_mutex_lock(&w->lock);
        w->uploads--;
        pthread_mutex_unlock(&w->lock);
    }
}

static void post(struct web* w, struct io* io, const char* ip, const char* head, const char* host,
                 const char* target, const char* query, const char* body, size_t have)
{
    char mark[8];
    if(strncmp(target, "/api/", 5) != 0)
        http_respond_code(io, 404);
    else if(http_header(head, "X-BackSound", mark, sizeof(mark)) != 0 || strcmp(mark, "1") != 0)
        http_refuse(io, 403, ip, "command without the X-BackSound header");
    else if(!http_origin_allowed(head, host, io->tls != NULL, 0))
        http_refuse(io, 403, ip, "command from the page of another site");
    else if(!strcmp(target, "/api/upload") || !strcmp(target, "/api/upload_check"))
        upload(w, io, ip, head, query, target[11] != 0, body, have);
    else
        http_respond_code(io, command(w, target + 5, query));
}

/* TLS when the client starts with it (browsers open the microphone only on
   a secure page), refused at once when it cannot be offered. 0 when the
   request can be read, -1 when the connection is over. */
static int start_connection(struct web* w, struct io* io, const char* ip)
{
    int first = http_peek_first(io->fd);
    if(first == HTTP_HEAD_LATE)
        http_refuse(io, 408, ip, "request not received in time");
    if(first < 0)
        return -1;
    if(first != HTTP_TLS_HANDSHAKE)
        return 0;
    struct tls* t = secure_ready(w);
    if(!t)
    {
        http_refuse_tls(io->fd, ip);
        return -1;
    }
    io->tls = tls_accept(t, io->fd, HTTP_HEAD_TIMEOUT_MS);
    return io->tls ? 0 : -1;
}

/* Handles one request; returns 1 when the connection became a listener. */
static int serve(struct web* w, struct io* io, int slot, const char* ip)
{
    if(start_connection(w, io, ip) != 0)
        return 0;
    char* head = malloc(HTTP_MAX_REQUEST);
    if(!head)
        return 0;
    int kept = 0;
    size_t got = 0;
    int n = http_read_head(io, head, HTTP_MAX_REQUEST, &got);
    if(n == HTTP_HEAD_TOO_BIG)
        http_refuse(io, 431, ip, "headers too long");
    else if(n == HTTP_HEAD_LATE)
        http_refuse(io, 408, ip, "request not received in time");
    if(n <= 0)
        goto done;
    char method[HTTP_MAX_METHOD], target[HTTP_MAX_TARGET], host[128];
    int bad = http_request_line(head, method, sizeof(method), target, sizeof(target));
    if(bad)
    {
        http_refuse(io, bad, ip, "malformed request line");
        goto done;
    }
    int rc = http_header(head, "Host", host, sizeof(host));
    if(rc != 0 || !http_host_allowed(host))
    {
        http_refuse(io, 403, ip, rc == -1 ? "no Host" : rc == -2 ? "Host too long" : "Host is a name, not an address");
        goto done;
    }
    char* query = strchr(target, '?');
    if(query)
        *query++ = 0;
    if(!strcmp(method, "GET"))
        kept = get(w, io, slot, ip, head, target, host);
    else if(!strcmp(method, "POST"))
        post(w, io, ip, head, host, target, query ? query : "", head + n + 2, got - (size_t)n - 2);
    else
        http_refuse(io, 405, ip, "method other than GET and POST");
done:
    free(head);
    return kept;
}

static void* conn_main(void* arg)
{
    struct conn c = *(struct conn*)arg;
    free(arg);
    struct io* io = calloc(1, sizeof(*io));
    int kept = 0;
    if(io)
    {
        io->fd = c.fd;
        kept = serve(c.w, io, c.slot, c.ip);
    }
    if(!kept && io)
        io_end(io);
    pthread_mutex_lock(&c.w->lock);
    /* A kept connection left conn_fd already: its slot may hold another
       connection's socket by now. */
    if(!kept)
    {
        c.w->conn_fd[c.slot] = -1;
        free(io);
        close(c.fd);
    }
    if(--c.w->connections == 0)
        pthread_cond_broadcast(&c.w->idle);
    pthread_mutex_unlock(&c.w->lock);
    return NULL;
}

/* A free slot of conn_fd, under w->lock; -1 when every one is taken. */
static int free_slot(const struct web* w)
{
    for(int i = 0; i < MAX_CONNECTIONS; i++)
        if(w->conn_fd[i] < 0)
            return i;
    return -1;
}

static void* accept_main(void* arg)
{
    struct web* w = arg;
    for(;;)
    {
        struct inet_addr4 peer;
        socklen_t peer_len = sizeof(peer);
        int fd = accept(w->fd, (struct sockaddr*)&peer, &peer_len);
        char ip[16] = "?";
        if(fd >= 0)
            inet_ip_text(inet_order32(peer.sin_addr), ip, sizeof(ip));
        pthread_mutex_lock(&w->lock);
        int quitting = w->quitting;
        int slot = free_slot(w);
        int busy = slot < 0;
        if(fd >= 0 && !quitting && !busy)
        {
            w->conn_fd[slot] = fd;
            w->connections++;
        }
        pthread_mutex_unlock(&w->lock);
        if(quitting)
        {
            if(fd >= 0)
                close(fd);
            break;
        }
        if(fd < 0)
        {
            if(errno != EINTR && errno != ECONNABORTED)
                usleep(100000); /* a lasting error must not spin */
            continue;
        }
        if(busy)
        {
            trace("web: %d requests under way, connection from %s closed", MAX_CONNECTIONS, ip);
            close(fd);
            continue;
        }
        inet_send_timeout(fd, SEND_TIMEOUT_MS);
        struct conn* c = malloc(sizeof(*c));
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&attr, CONN_STACK);
        if(c)
        {
            c->w = w;
            c->fd = fd;
            c->slot = slot;
            memcpy(c->ip, ip, sizeof(c->ip));
        }
        if(!c || pthread_create(&th, &attr, conn_main, c) != 0)
        {
            free(c);
            pthread_mutex_lock(&w->lock);
            w->conn_fd[slot] = -1;
            close(fd);
            if(--w->connections == 0)
                pthread_cond_broadcast(&w->idle);
            pthread_mutex_unlock(&w->lock);
        }
        pthread_attr_destroy(&attr);
    }
    return NULL;
}

int web_start(struct web** out, struct player* p, int first_port, int last_port, player_settings_fn on_settings,
              web_roots_fn roots)
{
    struct web* w = calloc(1, sizeof(*w));
    if(!w)
        return -1;
    w->fd = -1;
    for(int i = 0; i < MAX_CONNECTIONS; i++)
        w->conn_fd[i] = -1;
    for(int port = first_port; port <= last_port && w->fd < 0; port++)
    {
        w->fd = inet_listen(port, LISTEN_BACKLOG);
        w->port = port;
    }
    if(w->fd < 0)
    {
        trace("web: no free port from %d to %d (errno %d)", first_port, last_port, errno);
        free(w);
        return -1;
    }
    w->player = p;
    w->on_settings = on_settings;
    w->roots = roots;
    pthread_mutex_init(&w->lock, NULL);
    pthread_cond_init(&w->idle, NULL);
    pthread_mutex_init(&w->lib_lock, NULL);
    pthread_mutex_init(&w->tls_lock, NULL);
    if(pthread_create(&w->thread, NULL, accept_main, w) != 0)
    {
        close(w->fd);
        pthread_mutex_destroy(&w->tls_lock);
        pthread_mutex_destroy(&w->lib_lock);
        pthread_cond_destroy(&w->idle);
        pthread_mutex_destroy(&w->lock);
        free(w);
        return -1;
    }
    trace("web: listening on port %d", w->port);
    *out = w;
    return 0;
}

int web_port(const struct web* w)
{
    return w ? w->port : 0;
}

void web_set_mic(struct web* w, struct mic* m)
{
    pthread_mutex_lock(&w->lock);
    w->mic = m;
    pthread_mutex_unlock(&w->lock);
}

void web_set_tls(struct web* w, const char* dir)
{
    pthread_mutex_lock(&w->lock);
    snprintf(w->tls_dir, sizeof(w->tls_dir), "%s", dir);
    pthread_mutex_unlock(&w->lock);
}

void web_set_uploads(struct web* w, web_upload_dir_fn dir, const struct upload_limits* limits)
{
    pthread_mutex_lock(&w->lock);
    w->upload_dir = dir;
    w->upload_limits = *limits;
    pthread_mutex_unlock(&w->lock);
}

void web_stop(struct web* w)
{
    if(!w)
        return;
    /* The requests under way see the end of their streams and end now,
       whatever they wait for. */
    pthread_mutex_lock(&w->lock);
    w->quitting = 1;
    for(int i = 0; i < MAX_CONNECTIONS; i++)
        if(w->conn_fd[i] >= 0)
            shutdown(w->conn_fd[i], SHUT_RDWR);
    pthread_mutex_unlock(&w->lock);
    /* accept() returns on this connection, and sees quitting. */
    int fd = inet_connect_local(w->port);
    for(int i = 1; fd < 0 && i < WAKE_TRIES; i++)
    {
        usleep(WAKE_RETRY_US);
        fd = inet_connect_local(w->port);
    }
    if(fd < 0)
        trace("web: cannot wake the listener (errno %d)", errno);
    pthread_join(w->thread, NULL);
    if(fd >= 0)
        close(fd);
    close(w->fd);
    pthread_mutex_lock(&w->lock);
    while(w->connections > 0)
        pthread_cond_wait(&w->idle, &w->lock);
    while(w->nlisteners)
        drop_listener(w, 0);
    pthread_mutex_unlock(&w->lock);
    library_free(&w->lib);
    tls_close(w->tls);
    pthread_mutex_destroy(&w->tls_lock);
    pthread_mutex_destroy(&w->lib_lock);
    pthread_cond_destroy(&w->idle);
    pthread_mutex_destroy(&w->lock);
    trace("web: stopped");
    free(w);
}
