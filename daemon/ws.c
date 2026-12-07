#include "ws.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clock.h"
#include "inet.h"
#include "tls.h"

/* RFC 6455, 1.3: appended to the client's key before hashing. */
#define WS_GUID "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
/* A key is 16 random bytes in base64. */
#define WS_KEY_LEN 24

#define OP_CONTINUATION 0x0
#define OP_TEXT         0x1
#define OP_BINARY       0x2
#define OP_CLOSE        0x8
#define OP_PING         0x9
#define OP_PONG         0xA
/* Control frames carry at most 125 bytes (5.5). */
#define CONTROL_MAX 125
/* Close codes (7.4.1). */
#define CLOSE_NORMAL     1000
#define CLOSE_PROTOCOL   1002
#define CLOSE_TOO_BIG    1009

int ws_accept(struct io* io, const char* key)
{
    if(strlen(key) != WS_KEY_LEN)
        return -1;
    char joined[WS_KEY_LEN + sizeof(WS_GUID)];
    snprintf(joined, sizeof(joined), "%s%s", key, WS_GUID);
    unsigned char sha[20];
    char accept[32];
    if(tls_sha1(joined, strlen(joined), sha) != 0 || tls_base64(sha, sizeof(sha), accept, sizeof(accept)) != 0)
        return -1;
    char head[256];
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.1 101 Switching Protocols\r\n"
                     "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Accept: %s\r\n\r\n",
                     accept);
    return n > 0 && n < (int)sizeof(head) ? io_write(io, head, (size_t)n) : -1;
}

/* A frame from the server, unmasked, at most CONTROL_MAX bytes. */
static int send_frame(struct io* io, int opcode, const void* payload, size_t len)
{
    uint8_t frame[2 + CONTROL_MAX];
    if(len > CONTROL_MAX)
        return -1;
    frame[0] = (uint8_t)(0x80 | opcode);
    frame[1] = (uint8_t)len;
    memcpy(frame + 2, payload, len);
    return io_write(io, frame, 2 + len);
}

static void send_close(struct io* io, int code)
{
    uint8_t c[2] = {(uint8_t)(code >> 8), (uint8_t)code};
    send_frame(io, OP_CLOSE, c, sizeof(c));
}

/* The header of the next frame: its opcode, length and mask. 0, or -1
   with *close_code the reason to give (0 when the stream just ended). */
static int read_header(struct io* io, int idle_ms, int* opcode, uint64_t* len, uint8_t mask[4], int* close_code)
{
    uint8_t h[8];
    *close_code = 0;
    if(io_read_all(io, h, 2, idle_ms) != 0)
        return -1;
    uint8_t first = h[0]; /* h is read again for a long length */
    *opcode = first & 0x0f;
    int masked = h[1] & 0x80;
    *len = h[1] & 0x7f;
    if(*len == 126 || *len == 127)
    {
        size_t ext = *len == 126 ? 2 : 8;
        if(io_read_all(io, h, ext, idle_ms) != 0)
            return -1;
        *len = 0;
        for(size_t i = 0; i < ext; i++)
            *len = (*len << 8) | h[i];
    }
    int control = *opcode & 0x8;
    if(!masked || (first & 0x70) || (control && (!(first & 0x80) || *len > CONTROL_MAX)))
    {
        /* Unmasked, reserved bits set, or a fragmented or long control
           frame: the client breaks the protocol. */
        *close_code = CLOSE_PROTOCOL;
        return -1;
    }
    if(*len > WS_MAX_PAYLOAD)
    {
        *close_code = CLOSE_TOO_BIG;
        return -1;
    }
    return io_read_all(io, mask, 4, idle_ms) == 0 ? 0 : -1;
}

void ws_run(struct io* io, int idle_ms, ws_data_fn on_data, void* ctx)
{
    uint8_t* payload = malloc(WS_MAX_PAYLOAD);
    if(!payload)
        return;
    int binary = 0; /* the message being continued is binary */
    /* Only data counts as activity: a client that sends nothing but pings,
       or one replaced by another stream, ends idle_ms after its last data. */
    long long last_data = clock_now_ms();
    for(;;)
    {
        int opcode, close_code;
        uint64_t len;
        uint8_t mask[4];
        long long left = last_data + idle_ms - clock_now_ms();
        if(left <= 0)
        {
            send_close(io, CLOSE_NORMAL);
            break;
        }
        if(read_header(io, (int)left, &opcode, &len, mask, &close_code) != 0)
        {
            if(close_code)
                send_close(io, close_code);
            break;
        }
        if(len && io_read_all(io, payload, (size_t)len, idle_ms) != 0)
            break;
        for(size_t i = 0; i < len; i++)
            payload[i] ^= mask[i & 3];
        if(opcode == OP_CLOSE)
        {
            send_close(io, CLOSE_NORMAL);
            break;
        }
        if(opcode == OP_PING)
        {
            if(send_frame(io, OP_PONG, payload, (size_t)len) != 0)
                break;
            continue;
        }
        if(opcode == OP_BINARY || opcode == OP_TEXT)
            binary = opcode == OP_BINARY;
        else if(opcode != OP_CONTINUATION)
            continue; /* a pong, or an opcode of a later extension */
        if(binary && len)
        {
            if(on_data(ctx, payload, (size_t)len) != 0)
            {
                send_close(io, CLOSE_NORMAL);
                break;
            }
            last_data = clock_now_ms();
        }
    }
    free(payload);
}
