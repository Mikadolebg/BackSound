/* Mbed TLS for the remote control page: a TLS 1.2 and 1.3 server with an
   ECDSA P-256 certificate the service makes itself. Browsers open the
   microphone only on a secure page, which is what TLS is for here.
   The cryptography is configured in tls_crypto_config.h. */
#ifndef BACKSOUND_TLS_CONFIG_H
#define BACKSOUND_TLS_CONFIG_H

#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_SSL_SRV_C
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_PROTO_TLS1_3
#define MBEDTLS_SSL_TLS1_3_COMPATIBILITY_MODE
#define MBEDTLS_SSL_TLS1_3_KEY_EXCHANGE_MODE_EPHEMERAL_ENABLED
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED
#define MBEDTLS_SSL_EXTENDED_MASTER_SECRET
/* Required by TLS 1.3 (mbedtls_check_config.h). */
#define MBEDTLS_SSL_KEEP_PEER_CERTIFICATE

#define MBEDTLS_X509_USE_C
#define MBEDTLS_X509_CRT_PARSE_C
#define MBEDTLS_X509_CREATE_C
#define MBEDTLS_X509_CRT_WRITE_C

/* A browser may send records of the full size; the server's own are
   small (pages of a few KB, statuses, WebSocket control frames). */
#define MBEDTLS_SSL_IN_CONTENT_LEN  16384
#define MBEDTLS_SSL_OUT_CONTENT_LEN 4096

#endif
