/* The TLS of the remote control page: the key kept, the certificate made
   for the console's address and kept while it stays, handshakes in TLS
   1.3 and 1.2 checked by a client trusting only that certificate, a
   client that never speaks, and the WebSocket helpers.

   usage: test_tls */
#define _GNU_SOURCE /* memmem */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "check.h"
#include "clock.h"
#include "inet.h"
#include "tls.h"
#include "tls_client.h"

#define FIRST_PORT 18110
#define LAST_PORT  18119
#define HANDSHAKE_MS 5000

static char g_dir[256];
static struct tls* g_tls;
static int g_listen;

static size_t file_bytes(const char* name, unsigned char* out, size_t cap)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", g_dir, name);
    FILE* f = fopen(path, "rb");
    if(!f)
        return 0;
    size_t n = fread(out, 1, cap, f);
    fclose(f);
    return n;
}

/* One connection: the handshake, "ping" read, "pong" written. */
static void* serve_one(void* arg)
{
    int* result = arg;
    int fd = accept(g_listen, NULL, NULL);
    struct tls_conn* c = fd >= 0 ? tls_accept(g_tls, fd, HANDSHAKE_MS) : NULL;
    char buf[16] = "";
    *result = c && tls_read(c, buf, sizeof(buf) - 1, HANDSHAKE_MS) == 4 && !memcmp(buf, "ping", 4) &&
              tls_write(c, "pong", 4) == 0;
    tls_end(c);
    if(fd >= 0)
        close(fd);
    return NULL;
}

static void exchange(int port, const unsigned char* cert, size_t cert_len, int tls12_only, const char* version)
{
    int served = 0, err = 0;
    pthread_t th;
    pthread_create(&th, NULL, serve_one, &served);
    struct tls_client* c = tls_client_open(port, cert, cert_len, "127.0.0.1", tls12_only, &err);
    CHECK(c != NULL);
    if(!c)
        printf("  client error -0x%04x\n", (unsigned)-err);
    char buf[8] = "";
    if(c)
    {
        CHECK(!strcmp(tls_client_version(c), version));
        CHECK_EQ_INT(tls_client_write(c, "ping", 4), 0);
        CHECK_EQ_INT(tls_client_read(c, buf, sizeof(buf) - 1), 4);
        CHECK(!memcmp(buf, "pong", 4));
        tls_client_close(c);
    }
    pthread_join(th, NULL);
    CHECK(served);
}

int main(void)
{
    snprintf(g_dir, sizeof(g_dir), "/tmp/bs_tls_%d", (int)getpid());
    mkdir(g_dir, 0777);

    /* A key and a certificate naming the address, both kept. */
    struct tls* t;
    CHECK_EQ_INT(tls_open(&t, g_dir, "127.0.0.1"), 0);
    unsigned char key[64], key2[64], cert[1024], cert2[1024];
    CHECK_EQ_INT(file_bytes("key.bin", key, sizeof(key)), 32);
    char path[512];
    snprintf(path, sizeof(path), "%s/key.bin", g_dir);
    struct stat st;
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
    size_t cert_len = file_bytes("cert.der", cert, sizeof(cert));
    size_t len;
    const unsigned char* der = tls_certificate(t, &len);
    CHECK(cert_len > 0 && len == cert_len && !memcmp(der, cert, len));
    /* iPAddress [7], 4 bytes: 127.0.0.1 */
    static const unsigned char kSan[] = {0x87, 0x04, 0x7f, 0x00, 0x00, 0x01};
    CHECK(memmem(cert, cert_len, kSan, sizeof(kSan)) != NULL);
    tls_close(t);

    /* The same address: the same certificate, so a browser accepts it
       once. Another address: a new certificate, the same key. */
    CHECK_EQ_INT(tls_open(&t, g_dir, "127.0.0.1"), 0);
    der = tls_certificate(t, &len);
    CHECK(len == cert_len && !memcmp(der, cert, len));
    tls_close(t);
    CHECK_EQ_INT(tls_open(&t, g_dir, "10.0.0.7"), 0);
    size_t cert2_len = file_bytes("cert.der", cert2, sizeof(cert2));
    CHECK(cert2_len > 0 && (cert2_len != cert_len || memcmp(cert, cert2, cert_len) != 0));
    CHECK_EQ_INT(file_bytes("key.bin", key2, sizeof(key2)), 32);
    CHECK(!memcmp(key, key2, 32));
    tls_close(t);
    CHECK(tls_open(&t, g_dir, "not an address") != 0);

    /* A key lost (never saved, or removed): the next start makes a new one,
       and a certificate for it even at the same address; the handshakes
       below check that they match. */
    CHECK_EQ_INT(tls_open(&t, g_dir, "127.0.0.1"), 0);
    tls_close(t);
    snprintf(path, sizeof(path), "%s/key.bin", g_dir);
    unlink(path);

    /* Handshakes, the certificate checked against the address. */
    CHECK_EQ_INT(tls_open(&g_tls, g_dir, "127.0.0.1"), 0);
    der = tls_certificate(g_tls, &len);
    int port = 0;
    for(int p = FIRST_PORT; p <= LAST_PORT && port == 0; p++)
        if((g_listen = inet_listen(p, 4)) >= 0)
            port = p;
    CHECK(port != 0);
    exchange(port, der, len, 0, "TLSv1.3");
    exchange(port, der, len, 1, "TLSv1.2");

    /* A client that connects and never speaks is let go in time. */
    int mute = inet_connect_local(port);
    int fd = accept(g_listen, NULL, NULL);
    long long from = clock_now_ms();
    CHECK(tls_accept(g_tls, fd, 300) == NULL);
    long long took = clock_now_ms() - from;
    CHECK(took >= 250 && took < 2000);
    close(fd);
    close(mute);
    close(g_listen);
    tls_close(g_tls);

    /* The WebSocket handshake of RFC 6455, section 1.3. */
    static const char kKey[] = "dGhlIHNhbXBsZSBub25jZQ==258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    unsigned char sha[20];
    char accept_key[32];
    CHECK_EQ_INT(tls_sha1(kKey, strlen(kKey), sha), 0);
    CHECK_EQ_INT(tls_base64(sha, sizeof(sha), accept_key, sizeof(accept_key)), 0);
    CHECK(!strcmp(accept_key, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="));
    CHECK(tls_base64(sha, sizeof(sha), accept_key, 8) != 0);

    char cmd[300];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", g_dir);
    CHECK(system(cmd) == 0);
    return check_report("test_tls");
}
