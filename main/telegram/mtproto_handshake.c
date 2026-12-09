#include "telegram/mtproto_handshake.h"

#include <stdio.h>
#include <inttypes.h>
#include <string.h>
#include <time.h>
#include "esp_random.h"
#include "esp_log.h"
#include "mbedtls/bignum.h"
#include "telegram/mtproto_crypto.h"
#include "telegram/tl_codec.h"

#define REQ_PQ_MULTI 0xbe7e8ef1
#define RES_PQ 0x05162463
#define P_Q_INNER_DATA_DC 0xa9f55f95
#define REQ_DH_PARAMS 0xd712e4be
#define SERVER_DH_PARAMS_OK 0xd0e8075c
#define SERVER_DH_INNER_DATA 0xb5890dba
#define SET_CLIENT_DH_PARAMS 0xf5045f1f
#define CLIENT_DH_INNER_DATA 0x6643b654
#define DH_GEN_OK 0x3bcbf734
#define DH_GEN_RETRY 0x46dc1fb9
#define DH_GEN_FAIL 0xa69dae02
#define TELEGRAM_RSA_FINGERPRINT UINT64_C(0xd09d1d85de64fd85)

static const char *TAG = "TG_HANDSHAKE";

static void set_error(char *error, size_t capacity, const char *text)
{ if (capacity) snprintf(error, capacity, "%s", text); }

static void sha1_two(const void *a, size_t a_length, const void *b, size_t b_length,
                     uint8_t out[20])
{
    uint8_t buffer[64];
    if (a_length + b_length <= sizeof(buffer)) {
        memcpy(buffer, a, a_length); memcpy(buffer + a_length, b, b_length);
        mtproto_sha1(buffer, a_length + b_length, out);
    }
}

static void temporary_aes(const uint8_t new_nonce[32], const uint8_t server_nonce[16],
                          uint8_t key[32], uint8_t iv[32])
{
    uint8_t first[20], second[20], third[20];
    sha1_two(new_nonce, 32, server_nonce, 16, first);
    sha1_two(server_nonce, 16, new_nonce, 32, second);
    sha1_two(new_nonce, 32, new_nonce, 32, third);
    memcpy(key, first, 20); memcpy(key + 20, second, 12);
    memcpy(iv, second + 12, 8); memcpy(iv + 8, third, 20); memcpy(iv + 28, new_nonce, 4);
}

static int mpi_random(void *context, unsigned char *output, size_t length)
{
    (void)context;
    return mtproto_random(output, length) ? 0 : -1;
}

static bool valid_dh_prime(const uint8_t *prime, size_t length, uint32_t generator)
{
    if (length != 256 || generator < 2 || generator > 7) return false;
    mbedtls_mpi p, q; mbedtls_mpi_init(&p); mbedtls_mpi_init(&q);
    int result = mbedtls_mpi_read_binary(&p, prime, length);
    if (!result && mbedtls_mpi_bitlen(&p) != 2048) result = -1;
    mbedtls_mpi_uint remainder = 0;
    if (!result && generator == 2) {
        result = mbedtls_mpi_mod_int(&remainder, &p, 8);
        if (!result && remainder != 7) result = -1;
    } else if (!result && generator == 3) {
        result = mbedtls_mpi_mod_int(&remainder, &p, 3);
        if (!result && remainder != 2) result = -1;
    } else if (!result && generator == 5) {
        result = mbedtls_mpi_mod_int(&remainder, &p, 5);
        if (!result && remainder != 1 && remainder != 4) result = -1;
    } else if (!result && generator == 6) {
        result = mbedtls_mpi_mod_int(&remainder, &p, 24);
        if (!result && remainder != 19 && remainder != 23) result = -1;
    } else if (!result && generator == 7) {
        result = mbedtls_mpi_mod_int(&remainder, &p, 7);
        if (!result && remainder != 3 && remainder != 5 && remainder != 6) result = -1;
    }
    if (!result) result = mbedtls_mpi_is_prime_ext(&p, 20, mpi_random, NULL);
    if (!result) result = mbedtls_mpi_sub_int(&q, &p, 1);
    if (!result) result = mbedtls_mpi_shift_r(&q, 1);
    if (!result) result = mbedtls_mpi_is_prime_ext(&q, 20, mpi_random, NULL);
    mbedtls_mpi_free(&p); mbedtls_mpi_free(&q); return result == 0;
}

static bool valid_dh_public_value(const uint8_t *prime, size_t prime_length,
                                  const uint8_t *value, size_t value_length)
{
    mbedtls_mpi p, public_value, lower, distance;
    mbedtls_mpi_init(&p); mbedtls_mpi_init(&public_value);
    mbedtls_mpi_init(&lower); mbedtls_mpi_init(&distance);
    int result = mbedtls_mpi_read_binary(&p, prime, prime_length);
    if (!result) result = mbedtls_mpi_read_binary(&public_value, value, value_length);
    if (!result) result = mbedtls_mpi_lset(&lower, 1);
    if (!result) result = mbedtls_mpi_shift_l(&lower, 1984);
    if (!result && mbedtls_mpi_cmp_mpi(&public_value, &lower) <= 0) result = -1;
    if (!result) result = mbedtls_mpi_sub_mpi(&distance, &p, &public_value);
    if (!result && mbedtls_mpi_cmp_mpi(&distance, &lower) <= 0) result = -1;
    mbedtls_mpi_free(&p); mbedtls_mpi_free(&public_value);
    mbedtls_mpi_free(&lower); mbedtls_mpi_free(&distance);
    return result == 0;
}

static size_t unsigned_bytes(uint64_t value, uint8_t out[8])
{
    size_t start = 0; for (int i = 7; i >= 0; --i) out[7 - i] = value >> (i * 8);
    while (start < 7 && out[start] == 0) start++;
    size_t length = 8 - start; memmove(out, out + start, length); return length;
}

static bool request_pq(mtproto_transport_t *transport, uint8_t nonce[16],
                       uint8_t server_nonce[16], uint8_t new_nonce[32],
                       uint64_t *pq, char *error, size_t error_capacity)
{
    uint8_t request[20], response[512]; size_t response_length; uint64_t message_id;
    ESP_LOGI(TAG, "stage req_pq_multi");
    tl_writer_t w; tl_writer_init(&w, request, sizeof(request)); tl_put_u32(&w, REQ_PQ_MULTI);
    mtproto_random(nonce, 16); tl_put_raw(&w, nonce, 16);
    if (!mtproto_send_plain(transport, request, w.length) ||
        !mtproto_receive_plain(transport, response, sizeof(response), &response_length, &message_id)) {
        set_error(error, error_capacity, "PQ transport failed"); return false;
    }
    tl_reader_t r; tl_reader_init(&r, response, response_length);
    if (tl_get_u32(&r) != RES_PQ) { set_error(error, error_capacity, "Invalid resPQ"); return false; }
    ESP_LOGI(TAG, "stage resPQ");
    uint8_t echoed[16]; tl_get_raw(&r, echoed, 16); tl_get_raw(&r, server_nonce, 16);
    const uint8_t *pq_bytes; size_t pq_length;
    if (memcmp(echoed, nonce, 16) || !tl_get_bytes(&r, &pq_bytes, &pq_length) || pq_length > 8) {
        set_error(error, error_capacity, "Invalid PQ nonce"); return false;
    }
    *pq = 0; for (size_t i = 0; i < pq_length; ++i) *pq = (*pq << 8) | pq_bytes[i];
    if (tl_get_u32(&r) != 0x1cb5c415) { set_error(error, error_capacity, "No RSA keys"); return false; }
    uint32_t count = tl_get_u32(&r); bool found = false;
    for (uint32_t i = 0; i < count && !r.failed; ++i)
        if (tl_get_u64(&r) == TELEGRAM_RSA_FINGERPRINT) found = true;
    mtproto_random(new_nonce, 32);
    if (!found) set_error(error, error_capacity, "Telegram RSA key mismatch");
    if (found) ESP_LOGI(TAG, "stage RSA key selected");
    return found;
}

static bool request_server_dh(mtproto_transport_t *transport, int dc_id, uint64_t pq,
                              const uint8_t nonce[16], const uint8_t server_nonce[16],
                              const uint8_t new_nonce[32], uint8_t *prime,
                              size_t *prime_length, uint8_t *g_a, size_t *g_a_length,
                              uint32_t *generator, int32_t *server_time,
                              char *error, size_t error_capacity)
{
    uint32_t p, q; if (!mtproto_factor_pq(pq, &p, &q)) {
        set_error(error, error_capacity, "PQ factorization failed"); return false;
    }
    uint8_t pq_bytes[8], p_bytes[8], q_bytes[8], inner[160], encrypted[256], request[340];
    size_t pq_len = unsigned_bytes(pq, pq_bytes), p_len = unsigned_bytes(p, p_bytes);
    size_t q_len = unsigned_bytes(q, q_bytes); tl_writer_t w;
    tl_writer_init(&w, inner, sizeof(inner)); tl_put_u32(&w, P_Q_INNER_DATA_DC);
    tl_put_bytes(&w, pq_bytes, pq_len); tl_put_bytes(&w, p_bytes, p_len); tl_put_bytes(&w, q_bytes, q_len);
    tl_put_raw(&w, nonce, 16); tl_put_raw(&w, server_nonce, 16); tl_put_raw(&w, new_nonce, 32);
    tl_put_u32(&w, dc_id);
    if (w.failed || !mtproto_rsa_pad_encrypt(inner, w.length, encrypted)) {
        set_error(error, error_capacity, "RSA encryption failed"); return false;
    }
    ESP_LOGI(TAG, "stage RSA_PAD complete");
    tl_writer_init(&w, request, sizeof(request)); tl_put_u32(&w, REQ_DH_PARAMS);
    tl_put_raw(&w, nonce, 16); tl_put_raw(&w, server_nonce, 16);
    tl_put_bytes(&w, p_bytes, p_len); tl_put_bytes(&w, q_bytes, q_len);
    tl_put_u64(&w, TELEGRAM_RSA_FINGERPRINT); tl_put_bytes(&w, encrypted, sizeof(encrypted));
    uint8_t response[1024]; size_t response_length; uint64_t message_id;
    if (!mtproto_send_plain(transport, request, w.length) ||
        !mtproto_receive_plain(transport, response, sizeof(response), &response_length, &message_id)) {
        set_error(error, error_capacity, "DH transport failed"); return false;
    }
    ESP_LOGI(TAG, "stage server_DH_params");
    tl_reader_t r; tl_reader_init(&r, response, response_length);
    if (tl_get_u32(&r) != SERVER_DH_PARAMS_OK) { set_error(error, error_capacity, "DH rejected"); return false; }
    uint8_t echoed[16], echoed_server[16]; tl_get_raw(&r, echoed, 16); tl_get_raw(&r, echoed_server, 16);
    const uint8_t *encrypted_answer; size_t encrypted_length;
    if (memcmp(echoed, nonce, 16) || memcmp(echoed_server, server_nonce, 16) ||
        !tl_get_bytes(&r, &encrypted_answer, &encrypted_length) || (encrypted_length & 15)) {
        set_error(error, error_capacity, "Invalid DH response"); return false;
    }
    uint8_t decrypted[768], key[32], iv[32];
    if (encrypted_length > sizeof(decrypted)) return false;
    memcpy(decrypted, encrypted_answer, encrypted_length); temporary_aes(new_nonce, server_nonce, key, iv);
    if (!mtproto_aes_ige(decrypted, encrypted_length, key, iv, false)) return false;
    tl_reader_init(&r, decrypted + 20, encrypted_length - 20);
    if (tl_get_u32(&r) != SERVER_DH_INNER_DATA) { set_error(error, error_capacity, "Invalid DH inner"); return false; }
    tl_get_raw(&r, echoed, 16); tl_get_raw(&r, echoed_server, 16); *generator = tl_get_u32(&r);
    const uint8_t *source_prime, *source_g_a;
    if (!tl_get_bytes(&r, &source_prime, prime_length) || *prime_length > 256 ||
        !tl_get_bytes(&r, &source_g_a, g_a_length) || *g_a_length > 256) return false;
    memcpy(prime, source_prime, *prime_length); memcpy(g_a, source_g_a, *g_a_length);
    *server_time = tl_get_u32(&r); uint8_t digest[20]; mtproto_sha1(decrypted + 20, r.offset, digest);
    if (r.failed || memcmp(echoed, nonce, 16) || memcmp(echoed_server, server_nonce, 16) ||
        memcmp(digest, decrypted, 20) || !valid_dh_prime(prime, *prime_length, *generator) ||
        !valid_dh_public_value(prime, *prime_length, g_a, *g_a_length)) {
        set_error(error, error_capacity, "Unsafe DH parameters"); return false;
    }
    ESP_LOGI(TAG, "stage decrypt/validate DH complete");
    return true;
}

static bool set_client_dh(mtproto_transport_t *transport, const uint8_t nonce[16],
                          const uint8_t server_nonce[16], const uint8_t new_nonce[32],
                          const uint8_t *prime, size_t prime_length,
                          const uint8_t *g_a, size_t g_a_length, uint32_t generator,
                          char *error, size_t error_capacity)
{
    uint8_t exponent[256], g_b[256]; mtproto_random(exponent, sizeof(exponent));
    if (!mtproto_dh_public(prime, prime_length, generator, exponent, g_b) ||
        !valid_dh_public_value(prime, prime_length, g_b, sizeof(g_b)) ||
        !mtproto_dh_auth_key(prime, prime_length, g_a, g_a_length, exponent,
                             transport->session->auth_key)) {
        set_error(error, error_capacity, "DH calculation failed"); return false;
    }
    /* 304 bytes of TL data + SHA1 + up to 15 padding bytes. The old 320-byte
       buffer truncated the 256-byte g_b field and caused the server to close. */
    uint8_t inner[352], encrypted[352], request[400], digest[20], key[32], iv[32]; tl_writer_t w;
    tl_writer_init(&w, inner + 20, sizeof(inner) - 20); tl_put_u32(&w, CLIENT_DH_INNER_DATA);
    tl_put_raw(&w, nonce, 16); tl_put_raw(&w, server_nonce, 16); tl_put_u64(&w, 0);
    size_t start = 0; while (start < 255 && g_b[start] == 0) start++;
    tl_put_bytes(&w, g_b + start, 256 - start);
    if (w.failed) { set_error(error, error_capacity, "Client DH serialization overflow"); return false; }
    mtproto_sha1(inner + 20, w.length, inner);
    size_t encrypted_length = 20 + w.length;
    while (encrypted_length & 15) inner[encrypted_length++] = (uint8_t)esp_random();
    memcpy(encrypted, inner, encrypted_length); temporary_aes(new_nonce, server_nonce, key, iv);
    mtproto_aes_ige(encrypted, encrypted_length, key, iv, true);
    tl_writer_init(&w, request, sizeof(request)); tl_put_u32(&w, SET_CLIENT_DH_PARAMS);
    tl_put_raw(&w, nonce, 16); tl_put_raw(&w, server_nonce, 16);
    tl_put_bytes(&w, encrypted, encrypted_length);
    if (w.failed) { set_error(error, error_capacity, "Client DH request overflow"); return false; }
    ESP_LOGI(TAG, "stage set_client_DH_params");
    uint8_t response[128]; size_t response_length; uint64_t message_id;
    if (!mtproto_send_plain(transport, request, w.length) ||
        !mtproto_receive_plain(transport, response, sizeof(response), &response_length, &message_id)) {
        set_error(error, error_capacity, "Client DH transport failed"); return false;
    }
    tl_reader_t r; tl_reader_init(&r, response, response_length);
    uint32_t constructor = tl_get_u32(&r); uint8_t echoed[16], echoed_server[16], received_hash[16];
    tl_get_raw(&r, echoed, 16); tl_get_raw(&r, echoed_server, 16); tl_get_raw(&r, received_hash, 16);
    mtproto_sha1(transport->session->auth_key, 256, digest);
    memcpy(transport->session->auth_key_id, digest + 12, 8);
    uint8_t check[41]; memcpy(check, new_nonce, 32); check[32] = 1; memcpy(check + 33, digest, 8);
    mtproto_sha1(check, sizeof(check), digest);
    if (constructor == DH_GEN_OK) ESP_LOGI(TAG, "stage dh_gen_ok");
    else if (constructor == DH_GEN_RETRY) ESP_LOGW(TAG, "stage dh_gen_retry");
    else if (constructor == DH_GEN_FAIL) ESP_LOGE(TAG, "stage dh_gen_fail");
    else ESP_LOGE(TAG, "stage dh_gen unknown response 0x%08" PRIx32, constructor);
    if (constructor != DH_GEN_OK || memcmp(echoed, nonce, 16) ||
        memcmp(echoed_server, server_nonce, 16) || memcmp(received_hash, digest + 4, 16)) {
        set_error(error, error_capacity, "DH confirmation failed"); return false;
    }
    for (int i = 0; i < 8; ++i) transport->session->server_salt[i] = new_nonce[i] ^ server_nonce[i];
    return true;
}

static bool create_auth_key(mtproto_transport_t *transport, int dc_id,
                            char *error, size_t error_capacity, bool persist)
{
    uint8_t nonce[16], server_nonce[16], new_nonce[32], prime[256], g_a[256];
    uint64_t pq; size_t prime_length, g_a_length; uint32_t generator; int32_t server_time;
    if (!request_pq(transport, nonce, server_nonce, new_nonce, &pq, error, error_capacity) ||
        !request_server_dh(transport, dc_id, pq, nonce, server_nonce, new_nonce, prime,
                           &prime_length, g_a, &g_a_length, &generator, &server_time,
                           error, error_capacity) ||
        !set_client_dh(transport, nonce, server_nonce, new_nonce, prime, prime_length,
                       g_a, g_a_length, generator, error, error_capacity)) return false;
    transport->session->dc_id = dc_id;
    transport->session->time_offset = server_time - (int32_t)time(NULL);
    transport->session->authorized = 0;
    return !persist || telegram_session_save(transport->session) == ESP_OK;
}

bool mtproto_create_auth_key(mtproto_transport_t *transport, int dc_id,
                             char *error, size_t error_capacity)
{
    return create_auth_key(transport, dc_id, error, error_capacity, true);
}

bool mtproto_create_auth_key_transient(mtproto_transport_t *transport, int dc_id,
                                       char *error, size_t error_capacity)
{
    return create_auth_key(transport, dc_id, error, error_capacity, false);
}
