#include "telegram/mtproto_transport.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lwip/inet.h"
#include "telegram/mtproto_crypto.h"

/* Dialog pages can be substantially larger than small login replies. */
#define MAX_PACKET 65536
static const char *TAG = "TG_TRANSPORT";

static const char *dc_address(int dc_id)
{
    static const char *addresses[] = {NULL, "149.154.175.53", "149.154.167.50",
        "149.154.175.100", "149.154.167.91", "91.108.56.130"};
    return dc_id >= 1 && dc_id <= 5 ? addresses[dc_id] : addresses[2];
}

static bool write_all(int socket, const void *data, size_t length)
{
    const uint8_t *bytes = data;
    while (length) {
        int sent = send(socket, bytes, length, 0); if (sent <= 0) return false;
        bytes += sent; length -= sent;
    }
    return true;
}

static bool read_all(int socket, void *data, size_t length)
{
    uint8_t *bytes = data;
    while (length) {
        int received = recv(socket, bytes, length, 0); if (received <= 0) return false;
        bytes += received; length -= received;
    }
    return true;
}

static bool abridged_send(int socket, const uint8_t *data, size_t length)
{
    if ((length & 3) != 0) return false;
    uint32_t words = length / 4;
    uint8_t header[4];
    size_t header_length;
    if (words < 127) { header[0] = words; header_length = 1; }
    else { header[0] = 127; header[1] = words; header[2] = words >> 8; header[3] = words >> 16; header_length = 4; }
    return write_all(socket, header, header_length) && write_all(socket, data, length);
}

static bool abridged_receive(int socket, uint8_t *data, size_t capacity, size_t *length)
{
    uint8_t header[4]; if (!read_all(socket, header, 1)) return false;
    uint32_t words = header[0];
    if (words == 127) {
        if (!read_all(socket, header + 1, 3)) return false;
        words = header[1] | ((uint32_t)header[2] << 8) | ((uint32_t)header[3] << 16);
    }
    size_t bytes = (size_t)words * 4; if (bytes > capacity) return false;
    if (!read_all(socket, data, bytes)) return false;
    *length = bytes;
    return true;
}

static uint64_t next_message_id(mtproto_transport_t *transport)
{
    struct timeval now; gettimeofday(&now, NULL);
    uint64_t seconds = (uint64_t)((int64_t)now.tv_sec + transport->session->time_offset);
    uint64_t id = (seconds << 32) | ((uint64_t)now.tv_usec << 12);
    id &= ~UINT64_C(3); if (id <= transport->last_message_id) id = transport->last_message_id + 4;
    transport->last_message_id = id; return id;
}

void mtproto_transport_init(mtproto_transport_t *transport, telegram_session_t *session)
{
    *transport = (mtproto_transport_t){.socket = -1, .session = session};
    mtproto_random(&transport->session_id, sizeof(transport->session_id));
}

bool mtproto_transport_connect(mtproto_transport_t *transport, int dc_id)
{
    mtproto_transport_close(transport); transport->socket = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (transport->socket < 0) return false;
    struct timeval timeout = {.tv_sec = 15};
    setsockopt(transport->socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(transport->socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    struct sockaddr_in destination = {.sin_family = AF_INET, .sin_port = htons(443)};
    inet_pton(AF_INET, dc_address(dc_id), &destination.sin_addr);
    if (connect(transport->socket, (struct sockaddr *)&destination, sizeof(destination)) != 0 ||
        !write_all(transport->socket, "\xef", 1)) {
        ESP_LOGE(TAG, "DC%d connect failed: errno=%d", dc_id, errno);
        mtproto_transport_close(transport); return false;
    }
    /* sequence and session_id belong to the logical MTProto session and must
       survive TCP reconnects. They are reset only by transport_init(). */
    return true;
}

void mtproto_transport_close(mtproto_transport_t *transport)
{
    if (transport->socket >= 0) { shutdown(transport->socket, SHUT_RDWR); close(transport->socket); }
    transport->socket = -1;
}

bool mtproto_send_plain(mtproto_transport_t *transport, const uint8_t *body, size_t length)
{
    if ((length & 3) != 0 || length > MAX_PACKET - 20) return false;
    uint8_t *packet = heap_caps_malloc(length + 20, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!packet) return false;
    memset(packet, 0, 8);
    uint64_t id = next_message_id(transport);
    memcpy(packet + 8, &id, 8); uint32_t size = length; memcpy(packet + 16, &size, 4);
    memcpy(packet + 20, body, length); bool ok = abridged_send(transport->socket, packet, length + 20);
    free(packet); return ok;
}

bool mtproto_receive_plain(mtproto_transport_t *transport, uint8_t *body, size_t capacity,
                           size_t *length, uint64_t *message_id)
{
    uint8_t *packet = heap_caps_malloc(MAX_PACKET, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!packet) return false;
    size_t packet_length = 0;
    bool ok = abridged_receive(transport->socket, packet, MAX_PACKET, &packet_length);
    uint32_t body_length = 0;
    if (ok && packet_length >= 20) { memcpy(message_id, packet + 8, 8); memcpy(&body_length, packet + 16, 4); }
    ok = ok && body_length <= capacity && body_length + 20 <= packet_length;
    if (ok) { memcpy(body, packet + 20, body_length); *length = body_length; }
    free(packet); return ok;
}

bool mtproto_send_encrypted(mtproto_transport_t *transport, const uint8_t *body,
                            size_t length, bool content, uint64_t *message_id)
{
    size_t plain_length = 32 + length; size_t padding = 12;
    while ((plain_length + padding) & 15) padding++;
    size_t packet_length = 24 + plain_length + padding;
    if (packet_length > MAX_PACKET) return false;
    uint8_t *packet = heap_caps_malloc(packet_length, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!packet) return false;
    uint8_t *plain = packet + 24;
    memcpy(packet, transport->session->auth_key_id, 8);
    memcpy(plain, transport->session->server_salt, 8); memcpy(plain + 8, &transport->session_id, 8);
    *message_id = next_message_id(transport); memcpy(plain + 16, message_id, 8);
    uint32_t sequence = content ? transport->sequence++ * 2 + 1 : transport->sequence * 2;
    memcpy(plain + 24, &sequence, 4); uint32_t size = length; memcpy(plain + 28, &size, 4);
    memcpy(plain + 32, body, length); mtproto_random(plain + 32 + length, padding);
    uint8_t key[32], iv[32]; mtproto_message_key(transport->session->auth_key, plain,
        plain_length + padding, true, key, iv, packet + 8);
    bool ok = mtproto_aes_ige(plain, plain_length + padding, key, iv, true) &&
              abridged_send(transport->socket, packet, packet_length);
    free(packet); return ok;
}

bool mtproto_receive_encrypted(mtproto_transport_t *transport, uint8_t *body, size_t capacity,
                               size_t *length, uint64_t *message_id)
{
    uint8_t *packet = heap_caps_malloc(MAX_PACKET, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!packet) return false;
    size_t packet_length = 0;
    bool ok = abridged_receive(transport->socket, packet, MAX_PACKET, &packet_length);
    if (!ok || packet_length < 24 || ((packet_length - 24) & 15) ||
        memcmp(packet, transport->session->auth_key_id, 8)) { free(packet); return false; }
    uint8_t key[32], iv[32], expected[16]; uint8_t *plain = packet + 24; size_t encrypted = packet_length - 24;
    /* The receive KDF uses the ciphertext-independent message key already in the packet. */
    size_t x = 8; uint8_t a[32], b[32];
    mtproto_sha256_parts(packet + 8, 16, transport->session->auth_key + x, 36, a);
    mtproto_sha256_parts(transport->session->auth_key + 40 + x, 36, packet + 8, 16, b);
    memcpy(key, a, 8); memcpy(key + 8, b + 8, 16); memcpy(key + 24, a + 24, 8);
    memcpy(iv, b, 8); memcpy(iv + 8, a + 8, 16); memcpy(iv + 24, b + 24, 8);
    ok = mtproto_aes_ige(plain, encrypted, key, iv, false);
    uint32_t body_length = 0; if (ok) { memcpy(message_id, plain + 16, 8); memcpy(&body_length, plain + 28, 4); }
    ok = ok && body_length <= capacity && body_length + 32 <= encrypted;
    if (ok) {
        mtproto_message_key(transport->session->auth_key, plain, encrypted, false, key, iv, expected);
        ok = memcmp(expected, packet + 8, 16) == 0;
    }
    if (ok) { memcpy(body, plain + 32, body_length); *length = body_length; }
    free(packet); return ok;
}
