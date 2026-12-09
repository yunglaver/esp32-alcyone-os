#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool mtproto_random(void *data, size_t length);
void mtproto_sha1(const void *data, size_t length, uint8_t out[20]);
void mtproto_sha256_parts(const void *a, size_t a_len, const void *b, size_t b_len,
                          uint8_t out[32]);
bool mtproto_aes_ige(uint8_t *data, size_t length, const uint8_t key[32],
                     const uint8_t iv[32], bool encrypt);
void mtproto_message_key(const uint8_t auth_key[256], const uint8_t *plain,
                         size_t length, bool outgoing, uint8_t key[32],
                         uint8_t iv[32], uint8_t message_key[16]);
bool mtproto_factor_pq(uint64_t pq, uint32_t *p, uint32_t *q);
bool mtproto_rsa_pad_encrypt(const uint8_t *inner, size_t inner_length,
                             uint8_t encrypted[256]);
bool mtproto_dh_public(const uint8_t *prime, size_t prime_length, uint32_t generator,
                       const uint8_t exponent[256], uint8_t result[256]);
bool mtproto_dh_auth_key(const uint8_t *prime, size_t prime_length,
                         const uint8_t *g_a, size_t g_a_length,
                         const uint8_t exponent[256], uint8_t auth_key[256]);
