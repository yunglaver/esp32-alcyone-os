#include "telegram/mtproto_crypto.h"

#include <string.h>
#include "esp_random.h"
#include "mbedtls/aes.h"
#include "mbedtls/bignum.h"
#include "mbedtls/pk.h"
#include "mbedtls/rsa.h"
#include "mbedtls/sha1.h"
#include "mbedtls/sha256.h"

static const char telegram_rsa_key[] =
    "-----BEGIN RSA PUBLIC KEY-----\n"
    "MIIBCgKCAQEA6LszBcC1LGzyr992NzE0ieY+BSaOW622Aa9Bd4ZHLl+TuFQ4lo4g\n"
    "5nKaMBwK/BIb9xUfg0Q29/2mgIR6Zr9krM7HjuIcCzFvDtr+L0GQjae9H0pRB2OO\n"
    "62cECs5HKhT5DZ98K33vmWiLowc621dQuwKWSQKjWf50XYFw42h21P2KXUGyp2y/\n"
    "+aEyZ+uVgLLQbRA1dEjSDZ2iGRy12Mk5gpYc397aYp438fsJoHIgJ2lgMv5h7WY9\n"
    "t6N/byY9Nw9p21Og3AoXSL2q/2IJ1WRUhebgAdGVMlV1fkuOQoEzR7EdpqtQD9Cs\n"
    "5+bfo3Nhmcyvk5ftB0WkJ9z6bNZ7yxrP8wIDAQAB\n"
    "-----END RSA PUBLIC KEY-----\n";

bool mtproto_random(void *data, size_t length)
{
    esp_fill_random(data, length); return true;
}

void mtproto_sha1(const void *data, size_t length, uint8_t out[20])
{ mbedtls_sha1((const uint8_t *)data, length, out); }

void mtproto_sha256_parts(const void *a, size_t a_len, const void *b, size_t b_len,
                          uint8_t out[32])
{
    mbedtls_sha256_context ctx; mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0); mbedtls_sha256_update(&ctx, a, a_len);
    mbedtls_sha256_update(&ctx, b, b_len); mbedtls_sha256_finish(&ctx, out);
    mbedtls_sha256_free(&ctx);
}

bool mtproto_aes_ige(uint8_t *data, size_t length, const uint8_t key[32],
                     const uint8_t iv[32], bool encrypt)
{
    if ((length & 15) != 0) return false;
    mbedtls_aes_context aes; mbedtls_aes_init(&aes);
    int result = encrypt ? mbedtls_aes_setkey_enc(&aes, key, 256) :
                           mbedtls_aes_setkey_dec(&aes, key, 256);
    uint8_t previous_cipher[16], previous_plain[16], input[16], output[16], saved[16];
    memcpy(previous_cipher, iv, 16); memcpy(previous_plain, iv + 16, 16);
    for (size_t offset = 0; result == 0 && offset < length; offset += 16) {
        memcpy(saved, data + offset, 16);
        if (encrypt) {
            for (int i = 0; i < 16; ++i) input[i] = saved[i] ^ previous_cipher[i];
            result = mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT, input, output);
            for (int i = 0; i < 16; ++i) data[offset + i] = output[i] ^ previous_plain[i];
            memcpy(previous_plain, saved, 16); memcpy(previous_cipher, data + offset, 16);
        } else {
            for (int i = 0; i < 16; ++i) input[i] = saved[i] ^ previous_plain[i];
            result = mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_DECRYPT, input, output);
            for (int i = 0; i < 16; ++i) data[offset + i] = output[i] ^ previous_cipher[i];
            memcpy(previous_cipher, saved, 16); memcpy(previous_plain, data + offset, 16);
        }
    }
    mbedtls_aes_free(&aes); return result == 0;
}

void mtproto_message_key(const uint8_t auth_key[256], const uint8_t *plain,
                         size_t length, bool outgoing, uint8_t key[32],
                         uint8_t iv[32], uint8_t message_key[16])
{
    size_t x = outgoing ? 0 : 8; uint8_t a[32], b[32];
    mtproto_sha256_parts(auth_key + 88 + x, 32, plain, length, a);
    memcpy(message_key, a + 8, 16);
    mtproto_sha256_parts(message_key, 16, auth_key + x, 36, a);
    mtproto_sha256_parts(auth_key + 40 + x, 36, message_key, 16, b);
    memcpy(key, a, 8); memcpy(key + 8, b + 8, 16); memcpy(key + 24, a + 24, 8);
    memcpy(iv, b, 8); memcpy(iv + 8, a + 8, 16); memcpy(iv + 24, b + 24, 8);
}

static uint64_t gcd64(uint64_t a, uint64_t b)
{ while (b) { uint64_t t = a % b; a = b; b = t; } return a; }

static uint64_t mulmod(uint64_t a, uint64_t b, uint64_t mod)
{
    uint64_t result = 0;
    a %= mod;
    while (b) {
        if (b & 1) result = result >= mod - a ? result - (mod - a) : result + a;
        b >>= 1;
        if (b) a = a >= mod - a ? a - (mod - a) : a + a;
    }
    return result;
}

bool mtproto_factor_pq(uint64_t pq, uint32_t *p, uint32_t *q)
{
    if ((pq & 1) == 0) { *p = 2; *q = pq / 2; return true; }
    for (uint32_t attempt = 1; attempt < 64; ++attempt) {
        uint64_t x = 2 + esp_random() % (pq - 3), y = x;
        uint64_t c = 1 + esp_random() % (pq - 1), divisor = 1;
        for (uint32_t i = 0; i < 200000 && divisor == 1; ++i) {
            x = (mulmod(x, x, pq) + c) % pq;
            y = (mulmod(y, y, pq) + c) % pq; y = (mulmod(y, y, pq) + c) % pq;
            divisor = gcd64(x > y ? x - y : y - x, pq);
        }
        if (divisor > 1 && divisor < pq && divisor <= UINT32_MAX && pq / divisor <= UINT32_MAX) {
            uint32_t a = divisor, b = pq / divisor; *p = a < b ? a : b; *q = a < b ? b : a;
            return true;
        }
    }
    return false;
}

bool mtproto_rsa_pad_encrypt(const uint8_t *inner, size_t inner_length,
                             uint8_t encrypted[256])
{
    if (inner_length > 144) return false;
    uint8_t padded[192], data[224], temp_key[32], hash[32], zero_iv[32] = {0};
    memcpy(padded, inner, inner_length);
    mtproto_random(padded + inner_length, sizeof(padded) - inner_length);
    for (int attempt = 0; attempt < 8; ++attempt) {
        mtproto_random(temp_key, 32);
        for (int i = 0; i < 192; ++i) data[i] = padded[191 - i];
        mtproto_sha256_parts(temp_key, 32, padded, sizeof(padded), hash);
        memcpy(data + 192, hash, 32);
        if (!mtproto_aes_ige(data, sizeof(data), temp_key, zero_iv, true)) return false;
        mbedtls_sha256(data, sizeof(data), hash, 0);
        for (int i = 0; i < 32; ++i) encrypted[i] = temp_key[i] ^ hash[i];
        memcpy(encrypted + 32, data, sizeof(data));
        if ((encrypted[0] & 0x80) == 0) break;
    }
    mbedtls_pk_context pk; mbedtls_pk_init(&pk);
    int error = mbedtls_pk_parse_public_key(&pk, (const uint8_t *)telegram_rsa_key,
                                             sizeof(telegram_rsa_key));
    uint8_t result[256];
    if (!error) error = mbedtls_rsa_public(mbedtls_pk_rsa(pk), encrypted, result);
    if (!error) memcpy(encrypted, result, sizeof(result));
    mbedtls_pk_free(&pk); return error == 0;
}

static bool dh_power(const uint8_t *prime, size_t prime_length,
                     const uint8_t *base, size_t base_length,
                     const uint8_t exponent[256], uint8_t result[256])
{
    mbedtls_mpi p, b, e, r; mbedtls_mpi_init(&p); mbedtls_mpi_init(&b);
    mbedtls_mpi_init(&e); mbedtls_mpi_init(&r);
    int error = mbedtls_mpi_read_binary(&p, prime, prime_length);
    if (!error) error = mbedtls_mpi_read_binary(&b, base, base_length);
    if (!error) error = mbedtls_mpi_read_binary(&e, exponent, 256);
    if (!error) error = mbedtls_mpi_exp_mod(&r, &b, &e, &p, NULL);
    if (!error) error = mbedtls_mpi_write_binary(&r, result, 256);
    mbedtls_mpi_free(&p); mbedtls_mpi_free(&b); mbedtls_mpi_free(&e); mbedtls_mpi_free(&r);
    return error == 0;
}

bool mtproto_dh_public(const uint8_t *prime, size_t prime_length, uint32_t generator,
                       const uint8_t exponent[256], uint8_t result[256])
{
    uint8_t g[4] = {generator >> 24, generator >> 16, generator >> 8, generator};
    return dh_power(prime, prime_length, g, sizeof(g), exponent, result);
}

bool mtproto_dh_auth_key(const uint8_t *prime, size_t prime_length,
                         const uint8_t *g_a, size_t g_a_length,
                         const uint8_t exponent[256], uint8_t auth_key[256])
{ return dh_power(prime, prime_length, g_a, g_a_length, exponent, auth_key); }
