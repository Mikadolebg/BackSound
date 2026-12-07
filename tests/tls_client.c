#include "tls_client.h"

#include <errno.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include "inet.h"

#define READ_TIMEOUT_MS 5000

struct tls_client
{
    int fd;
    mbedtls_x509_crt ca;
    mbedtls_ssl_config conf;
    mbedtls_ssl_context ssl;
};

static int bio_send(void* ctx, const unsigned char* buf, size_t len)
{
    ssize_t n = send(*(int*)ctx, buf, len, MSG_NOSIGNAL);
    return n >= 0 ? (int)n : MBEDTLS_ERR_NET_SEND_FAILED;
}

static int bio_recv(void* ctx, unsigned char* buf, size_t len)
{
    ssize_t n = recv(*(int*)ctx, buf, len, 0);
    if(n >= 0)
        return (int)n;
    return errno == EAGAIN ? MBEDTLS_ERR_SSL_TIMEOUT : MBEDTLS_ERR_NET_RECV_FAILED;
}

struct tls_client* tls_client_open(int port, const unsigned char* cert, size_t cert_len, const char* host,
                                   int tls12_only, int* err)
{
    *err = 0;
    if(psa_crypto_init() != PSA_SUCCESS)
        return NULL;
    struct tls_client* c = calloc(1, sizeof(*c));
    if(!c)
        return NULL;
    mbedtls_x509_crt_init(&c->ca);
    mbedtls_ssl_config_init(&c->conf);
    mbedtls_ssl_init(&c->ssl);
    c->fd = inet_connect_local(port);
    int rc = -1;
    if(c->fd >= 0)
    {
        inet_recv_timeout(c->fd, READ_TIMEOUT_MS);
        if((rc = mbedtls_x509_crt_parse_der(&c->ca, cert, cert_len)) == 0 &&
           (rc = mbedtls_ssl_config_defaults(&c->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                             MBEDTLS_SSL_PRESET_DEFAULT)) == 0)
        {
            mbedtls_ssl_conf_authmode(&c->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
            mbedtls_ssl_conf_ca_chain(&c->conf, &c->ca, NULL);
            if(tls12_only)
                mbedtls_ssl_conf_max_tls_version(&c->conf, MBEDTLS_SSL_VERSION_TLS1_2);
            if((rc = mbedtls_ssl_setup(&c->ssl, &c->conf)) == 0 && (rc = mbedtls_ssl_set_hostname(&c->ssl, host)) == 0)
            {
                mbedtls_ssl_set_bio(&c->ssl, &c->fd, bio_send, bio_recv, NULL);
                rc = mbedtls_ssl_handshake(&c->ssl);
            }
        }
    }
    if(rc != 0)
    {
        *err = rc;
        tls_client_close(c);
        return NULL;
    }
    return c;
}

const char* tls_client_version(struct tls_client* c)
{
    return mbedtls_ssl_get_version(&c->ssl);
}

int tls_client_write(struct tls_client* c, const void* buf, size_t len)
{
    const unsigned char* p = buf;
    while(len)
    {
        int rc = mbedtls_ssl_write(&c->ssl, p, len);
        if(rc <= 0)
            return -1;
        p += rc;
        len -= (size_t)rc;
    }
    return 0;
}

int tls_client_read(struct tls_client* c, void* buf, size_t len)
{
    for(;;)
    {
        int rc = mbedtls_ssl_read(&c->ssl, buf, len);
        if(rc > 0)
            return rc;
        if(rc == 0 || rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || rc == MBEDTLS_ERR_SSL_CONN_EOF)
            return 0;
        /* TLS 1.3 tickets and other records without data. */
        if(rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
            return -1;
    }
}

size_t tls_client_read_all(struct tls_client* c, char* out, size_t cap)
{
    size_t n = 0;
    int got;
    while(n + 1 < cap && (got = tls_client_read(c, out + n, cap - 1 - n)) > 0)
        n += (size_t)got;
    out[n] = 0;
    return n;
}

void tls_client_close(struct tls_client* c)
{
    if(!c)
        return;
    if(c->fd >= 0)
    {
        mbedtls_ssl_close_notify(&c->ssl);
        close(c->fd);
    }
    mbedtls_ssl_free(&c->ssl);
    mbedtls_ssl_config_free(&c->conf);
    mbedtls_x509_crt_free(&c->ca);
    free(c);
}
