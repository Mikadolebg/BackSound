#include "tls.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <mbedtls/base64.h>
#include <mbedtls/md.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/pk.h>
#include <mbedtls/platform.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include "clock.h"
#include "file.h"
#include "inet.h"
#include "net.h"
#include "trace.h"

#define KEY_FILE     "key.bin"
#define CERT_FILE    "cert.der"
#define CERT_IP_FILE "cert.ip"
#define KEY_BITS     256
#define KEY_BYTES    (KEY_BITS / 8)
#define CERT_MAX     1024
#define SERIAL_BYTES 16
#define CERT_SUBJECT "CN=BackSound"
/* A self-signed certificate is accepted by hand: its dates only have to
   cover the console's clock. UTCTime ends with 2049. */
#define CERT_NOT_BEFORE "20240101000000"
#define CERT_NOT_AFTER  "20491231235959"
/* Handshakes slower than this are traced, with the first one. */
#define SLOW_HANDSHAKE_MS 100

struct tls
{
    mbedtls_svc_key_id_t key;
    mbedtls_pk_context pk;
    mbedtls_x509_crt crt;
    mbedtls_ssl_config conf;
    unsigned char cert[CERT_MAX];
    size_t cert_len;
    int handshakes;
};

struct tls_conn
{
    mbedtls_ssl_context ssl;
    int fd;
    long long deadline; /* of the read under way, clock_now_ms() */
    int now;            /* writes do not wait */
};

/* ------------------------------------------------------------------ */
/* Random bytes                                                        */

#ifdef BS_PS4
/* FreeBSD's kern.arandom, in the console's kernels (10.50 to 14.02):
   at most 256 bytes a call. OpenOrbis declares no sysctl(). */
#define SYSCTL_CTL_KERN  1
#define SYSCTL_KERN_ARND 37
#define ARND_MAX         256
int sysctl(const int* name, unsigned int namelen, void* oldp, size_t* oldlenp, const void* newp, size_t newlen);

static int kernel_random(unsigned char* out, size_t len)
{
    while(len)
    {
        int mib[2] = {SYSCTL_CTL_KERN, SYSCTL_KERN_ARND};
        size_t n = len < ARND_MAX ? len : ARND_MAX;
        if(sysctl(mib, 2, out, &n, NULL, 0) != 0 || n == 0)
            return -1;
        out += n;
        len -= n;
    }
    return 0;
}
#else
#include <sys/random.h>

static int kernel_random(unsigned char* out, size_t len)
{
    while(len)
    {
        ssize_t n = getrandom(out, len, 0);
        if(n < 0 && errno == EINTR)
            continue;
        if(n <= 0)
            return -1;
        out += n;
        len -= (size_t)n;
    }
    return 0;
}
#endif

/* The entropy source of Mbed TLS (MBEDTLS_PSA_DRIVER_GET_ENTROPY). */
int mbedtls_platform_get_entropy(psa_driver_get_entropy_flags_t flags, size_t* estimate_bits, unsigned char* output,
                                 size_t output_size)
{
    (void)flags;
    if(kernel_random(output, output_size) != 0)
    {
        trace("tls: no random bytes from the kernel (errno %d)", errno);
        return PSA_ERROR_INSUFFICIENT_ENTROPY;
    }
    *estimate_bits = 8 * output_size;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Files                                                               */

/* The whole file into buf: 0, or -1 when missing, empty or not smaller
   than cap. */
static int read_file(const char* dir, const char* name, void* buf, size_t cap, size_t* len)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    int fd = open(path, O_RDONLY);
    if(fd < 0)
        return -1;
    size_t n = 0;
    ssize_t got;
    while(n < cap && (got = read(fd, (char*)buf + n, cap - n)) > 0)
        n += (size_t)got;
    close(fd);
    if(n == 0 || n == cap)
        return -1;
    *len = n;
    return 0;
}

/* dir/name replaced by buf (file_replace). 0 or -1. */
static int write_file(const char* dir, const char* name, const void* buf, size_t len, int mode)
{
    char path[512];
    if((size_t)snprintf(path, sizeof(path), "%s/%s", dir, name) >= sizeof(path))
        return -1;
    return file_replace(path, buf, len, mode);
}

/* ------------------------------------------------------------------ */
/* Key and certificate                                                 */

/* The saved key, or a new one (*made set): 0 or -1. */
static int load_or_make_key(struct tls* t, const char* dir, int* made)
{
    *made = 0;
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a, KEY_BITS);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_EXPORT);
    psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    unsigned char raw[KEY_BYTES + 1];
    size_t len = 0;
    int rc = 0;
    if(read_file(dir, KEY_FILE, raw, sizeof(raw), &len) == 0 && len == KEY_BYTES &&
       psa_import_key(&a, raw, len, &t->key) == PSA_SUCCESS)
        goto done;
    psa_status_t st = psa_generate_key(&a, &t->key);
    if(st != PSA_SUCCESS)
    {
        trace("tls: key not made (%d)", (int)st);
        rc = -1;
        goto done;
    }
    trace("tls: new key");
    *made = 1;
    if(psa_export_key(t->key, raw, sizeof(raw), &len) != PSA_SUCCESS || write_file(dir, KEY_FILE, raw, len, 0600) != 0)
        trace("tls: key not saved (errno %d): a new one at the next start", errno);
done:
    mbedtls_platform_zeroize(raw, sizeof(raw));
    return rc;
}

/* The certificate of ip, self-signed, into t->cert. 0 or -1. */
static int make_certificate(struct tls* t, const char* ip)
{
    unsigned a, b, c, d;
    if(sscanf(ip, "%u.%u.%u.%u", &a, &b, &c, &d) != 4 || a > 255 || b > 255 || c > 255 || d > 255)
        return -1;
    unsigned char addr[4] = {(unsigned char)a, (unsigned char)b, (unsigned char)c, (unsigned char)d};
    unsigned char serial[SERIAL_BYTES];
    if(psa_generate_random(serial, sizeof(serial)) != PSA_SUCCESS)
        return -1;
    serial[0] = (unsigned char)((serial[0] & 0x7f) | 0x40); /* positive, of full length */
    mbedtls_x509_san_list san;
    memset(&san, 0, sizeof(san));
    san.node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
    san.node.san.unstructured_name.p = addr;
    san.node.san.unstructured_name.len = sizeof(addr);

    mbedtls_x509write_cert w;
    mbedtls_x509write_crt_init(&w);
    mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&w, &t->pk);
    mbedtls_x509write_crt_set_issuer_key(&w, &t->pk);
    unsigned char der[CERT_MAX];
    int n = -1;
    if(mbedtls_x509write_crt_set_serial_raw(&w, serial, sizeof(serial)) == 0 &&
       mbedtls_x509write_crt_set_validity(&w, CERT_NOT_BEFORE, CERT_NOT_AFTER) == 0 &&
       mbedtls_x509write_crt_set_subject_name(&w, CERT_SUBJECT) == 0 &&
       mbedtls_x509write_crt_set_issuer_name(&w, CERT_SUBJECT) == 0 &&
       mbedtls_x509write_crt_set_subject_alternative_name(&w, &san) == 0 &&
       mbedtls_x509write_crt_set_key_usage(&w, MBEDTLS_X509_KU_DIGITAL_SIGNATURE) == 0)
        n = mbedtls_x509write_crt_der(&w, der, sizeof(der));
    mbedtls_x509write_crt_free(&w);
    if(n <= 0)
    {
        trace("tls: certificate not made (-0x%04x)", (unsigned)-n);
        return -1;
    }
    /* Mbed TLS writes DER from the end of the buffer. */
    memcpy(t->cert, der + sizeof(der) - (size_t)n, (size_t)n);
    t->cert_len = (size_t)n;
    return 0;
}

/* The saved certificate when it names ip and the key is the one it was made
   for, else a new one, saved. */
static int load_or_make_certificate(struct tls* t, const char* dir, const char* ip, int new_key)
{
    char saved_ip[32];
    size_t len;
    if(!new_key && read_file(dir, CERT_IP_FILE, saved_ip, sizeof(saved_ip) - 1, &len) == 0)
    {
        saved_ip[len] = 0;
        if(!strcmp(saved_ip, ip) && read_file(dir, CERT_FILE, t->cert, sizeof(t->cert), &t->cert_len) == 0)
            return 0;
    }
    if(make_certificate(t, ip) != 0)
        return -1;
    trace("tls: new certificate for %s", ip);
    if(write_file(dir, CERT_FILE, t->cert, t->cert_len, 0644) != 0 ||
       write_file(dir, CERT_IP_FILE, ip, strlen(ip), 0644) != 0)
        trace("tls: certificate not saved (errno %d)", errno);
    return 0;
}

int tls_open(struct tls** out, const char* dir, const char* ip)
{
    psa_status_t st = psa_crypto_init();
    if(st != PSA_SUCCESS)
    {
        trace("tls: crypto not started (%d)", (int)st);
        return -1;
    }
    struct tls* t = calloc(1, sizeof(*t));
    if(!t)
        return -1;
    mbedtls_pk_init(&t->pk);
    mbedtls_x509_crt_init(&t->crt);
    mbedtls_ssl_config_init(&t->conf);
    int rc, new_key;
    if(load_or_make_key(t, dir, &new_key) != 0)
        goto fail;
    if((rc = mbedtls_pk_wrap_psa(&t->pk, t->key)) != 0)
    {
        trace("tls: key not usable (-0x%04x)", (unsigned)-rc);
        goto fail;
    }
    if(load_or_make_certificate(t, dir, ip, new_key) != 0)
        goto fail;
    if((rc = mbedtls_x509_crt_parse_der(&t->crt, t->cert, t->cert_len)) != 0 ||
       (rc = mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT)) != 0 ||
       (rc = mbedtls_ssl_conf_own_cert(&t->conf, &t->crt, &t->pk)) != 0)
    {
        trace("tls: not ready (-0x%04x)", (unsigned)-rc);
        goto fail;
    }
    *out = t;
    return 0;
fail:
    tls_close(t);
    return -1;
}

void tls_close(struct tls* t)
{
    if(!t)
        return;
    mbedtls_ssl_config_free(&t->conf);
    mbedtls_x509_crt_free(&t->crt);
    mbedtls_pk_free(&t->pk);
    psa_destroy_key(t->key);
    free(t);
}

const unsigned char* tls_certificate(const struct tls* t, size_t* len)
{
    *len = t->cert_len;
    return t->cert;
}

/* ------------------------------------------------------------------ */
/* Connections                                                         */

static int bio_send(void* ctx, const unsigned char* buf, size_t len)
{
    struct tls_conn* c = ctx;
    for(;;)
    {
        ssize_t n = send(c->fd, buf, len, NET_MSG_NOSIGNAL | (c->now ? NET_MSG_DONTWAIT : 0));
        if(n >= 0)
            return (int)n;
        if(errno == EINTR)
            continue;
        /* Full while not waiting, or the send timeout passed. */
        return errno == EAGAIN ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_NET_SEND_FAILED;
    }
}

static int bio_recv(void* ctx, unsigned char* buf, size_t len)
{
    struct tls_conn* c = ctx;
    for(;;)
    {
        long long left = c->deadline - clock_now_ms();
        if(left <= 0)
            return MBEDTLS_ERR_SSL_TIMEOUT;
        inet_recv_timeout(c->fd, (int)left);
        ssize_t n = recv(c->fd, buf, len, 0);
        if(n >= 0)
            return (int)n;
        if(errno == EINTR)
            continue;
        return errno == EAGAIN ? MBEDTLS_ERR_SSL_TIMEOUT : MBEDTLS_ERR_NET_RECV_FAILED;
    }
}

static void free_conn(struct tls_conn* c)
{
    mbedtls_ssl_free(&c->ssl);
    free(c);
}

struct tls_conn* tls_accept(struct tls* t, int fd, int timeout_ms)
{
    struct tls_conn* c = calloc(1, sizeof(*c));
    if(!c)
        return NULL;
    c->fd = fd;
    mbedtls_ssl_init(&c->ssl);
    long long from = clock_now_ms();
    c->deadline = from + timeout_ms;
    int rc = mbedtls_ssl_setup(&c->ssl, &t->conf);
    if(rc == 0)
    {
        mbedtls_ssl_set_bio(&c->ssl, c, bio_send, bio_recv, NULL);
        rc = mbedtls_ssl_handshake(&c->ssl);
    }
    if(rc != 0)
    {
        trace("tls: handshake failed (-0x%04x)", (unsigned)-rc);
        free_conn(c);
        return NULL;
    }
    long long took = clock_now_ms() - from;
    /* Connections are accepted by several threads at once. */
    if(__atomic_fetch_add(&t->handshakes, 1, __ATOMIC_RELAXED) == 0 || took > SLOW_HANDSHAKE_MS)
        trace("tls: %s handshake in %lld ms", mbedtls_ssl_get_version(&c->ssl), took);
    return c;
}

int tls_read(struct tls_conn* c, void* buf, size_t len, int timeout_ms)
{
    c->deadline = clock_now_ms() + timeout_ms;
    for(;;)
    {
        int rc = mbedtls_ssl_read(&c->ssl, buf, len);
        if(rc > 0)
            return rc;
        if(rc == 0 || rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || rc == MBEDTLS_ERR_SSL_CONN_EOF)
            return 0;
        if(rc == MBEDTLS_ERR_SSL_TIMEOUT)
            return TLS_TIMEOUT;
        /* A record without data for the caller (a TLS 1.3 post-handshake
           message): read on. */
        if(rc != MBEDTLS_ERR_SSL_WANT_READ)
            return -1;
    }
}

static int write_all(struct tls_conn* c, const unsigned char* p, size_t len, int now)
{
    c->now = now;
    while(len)
    {
        int rc = mbedtls_ssl_write(&c->ssl, p, len);
        if(rc <= 0)
        {
            c->now = 0;
            return -1;
        }
        p += rc;
        len -= (size_t)rc;
    }
    c->now = 0;
    return 0;
}

int tls_write(struct tls_conn* c, const void* buf, size_t len)
{
    return write_all(c, buf, len, 0);
}

int tls_write_now(struct tls_conn* c, const void* buf, size_t len)
{
    return write_all(c, buf, len, 1);
}

void tls_end(struct tls_conn* c)
{
    if(!c)
        return;
    c->now = 1;
    mbedtls_ssl_close_notify(&c->ssl);
    free_conn(c);
}

/* ------------------------------------------------------------------ */
/* Helpers                                                             */

int tls_sha1(const void* data, size_t len, unsigned char out[20])
{
    size_t n;
    return psa_crypto_init() == PSA_SUCCESS &&
                   psa_hash_compute(PSA_ALG_SHA_1, data, len, out, 20, &n) == PSA_SUCCESS && n == 20
               ? 0
               : -1;
}

int tls_base64(const void* data, size_t len, char* out, size_t out_len)
{
    size_t n;
    return mbedtls_base64_encode((unsigned char*)out, out_len, &n, data, len) == 0 ? 0 : -1;
}
