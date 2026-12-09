#include "telegram/telegram_srp.h"

#include <string.h>

#include "esp_random.h"
#include "mbedtls/bignum.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"

static void sha256_parts3(const void *a, size_t al, const void *b, size_t bl,
                          const void *c, size_t cl, uint8_t output[32])
{
    mbedtls_sha256_context context;
    mbedtls_sha256_init(&context);
    mbedtls_sha256_starts(&context, 0);
    mbedtls_sha256_update(&context, a, al);
    mbedtls_sha256_update(&context, b, bl);
    mbedtls_sha256_update(&context, c, cl);
    mbedtls_sha256_finish(&context, output);
    mbedtls_sha256_free(&context);
}

static void salted_hash(const void *data, size_t length,
                        const uint8_t *salt, size_t salt_length,
                        uint8_t output[32])
{
    sha256_parts3(salt, salt_length, data, length, salt, salt_length, output);
}

static int random_bytes(void *context, unsigned char *output, size_t length)
{
    (void)context;
    esp_fill_random(output, length);
    return 0;
}

static bool validate_group(const telegram_srp_params_t *params, mbedtls_mpi *p,
                           mbedtls_mpi *g, mbedtls_mpi *b)
{
    mbedtls_mpi q, one, limit;
    mbedtls_mpi_init(&q); mbedtls_mpi_init(&one); mbedtls_mpi_init(&limit);
    int error = mbedtls_mpi_read_binary(p, params->prime, sizeof(params->prime));
    if (!error) error = mbedtls_mpi_lset(g, params->generator);
    if (!error) error = mbedtls_mpi_read_binary(b, params->server_b, sizeof(params->server_b));
    if (!error) error = mbedtls_mpi_lset(&one, 1);
    if (!error && mbedtls_mpi_bitlen(p) != 2048) error = -1;
    mbedtls_mpi_uint remainder = 0;
    if (!error && params->generator == 2) {
        error = mbedtls_mpi_mod_int(&remainder, p, 8);
        if (!error && remainder != 7) error = -1;
    } else if (!error && params->generator == 3) {
        error = mbedtls_mpi_mod_int(&remainder, p, 3);
        if (!error && remainder != 2) error = -1;
    } else if (!error && params->generator == 5) {
        error = mbedtls_mpi_mod_int(&remainder, p, 5);
        if (!error && remainder != 1 && remainder != 4) error = -1;
    } else if (!error && params->generator == 6) {
        error = mbedtls_mpi_mod_int(&remainder, p, 24);
        if (!error && remainder != 19 && remainder != 23) error = -1;
    } else if (!error && params->generator == 7) {
        error = mbedtls_mpi_mod_int(&remainder, p, 7);
        if (!error && remainder != 3 && remainder != 5 && remainder != 6) error = -1;
    } else if (!error && (params->generator < 2 || params->generator > 7)) {
        error = -1;
    }
    if (!error) error = mbedtls_mpi_is_prime_ext(p, 20, random_bytes, NULL);
    if (!error) error = mbedtls_mpi_sub_mpi(&q, p, &one);
    if (!error) error = mbedtls_mpi_shift_r(&q, 1);
    if (!error) error = mbedtls_mpi_is_prime_ext(&q, 20, random_bytes, NULL);
    if (!error && (mbedtls_mpi_cmp_int(b, 1) <= 0 || mbedtls_mpi_cmp_mpi(b, p) >= 0)) error = -1;
    if (!error) {
        mbedtls_mpi_lset(&limit, 1);
        mbedtls_mpi_shift_l(&limit, 1984);
        if (mbedtls_mpi_cmp_mpi(b, &limit) <= 0) error = -1;
        else {
            mbedtls_mpi_sub_mpi(&q, p, b);
            if (mbedtls_mpi_cmp_mpi(&q, &limit) <= 0) error = -1;
        }
    }
    mbedtls_mpi_free(&q); mbedtls_mpi_free(&one); mbedtls_mpi_free(&limit);
    return error == 0;
}

bool telegram_srp_proof(const telegram_srp_params_t *params,
                        const char *password, uint8_t a_out[256],
                        uint8_t m1_out[32])
{
    bool ok = false;
    uint8_t ph1[32], pbkdf[64], x_bytes[32], random_a[256];
    uint8_t p_hash[32], g_hash[32], salt1_hash[32], salt2_hash[32];
    uint8_t u_bytes[32], k_bytes[32], s_bytes[256], key[32], xor_hash[32];
    uint8_t g_padded[256] = {0};
    mbedtls_mpi p, g, b, a, A, x, v, k, u, kv, t, ux, exponent, S;
    mbedtls_mpi_init(&p); mbedtls_mpi_init(&g); mbedtls_mpi_init(&b);
    mbedtls_mpi_init(&a); mbedtls_mpi_init(&A); mbedtls_mpi_init(&x);
    mbedtls_mpi_init(&v); mbedtls_mpi_init(&k); mbedtls_mpi_init(&u);
    mbedtls_mpi_init(&kv); mbedtls_mpi_init(&t); mbedtls_mpi_init(&ux);
    mbedtls_mpi_init(&exponent); mbedtls_mpi_init(&S);

    if (!validate_group(params, &p, &g, &b)) goto cleanup;
    salted_hash(password, strlen(password), params->salt1, params->salt1_length, ph1);
    salted_hash(ph1, sizeof(ph1), params->salt2, params->salt2_length, ph1);
    if (mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA512, ph1, sizeof(ph1),
            params->salt1, params->salt1_length, 100000, sizeof(pbkdf), pbkdf) != 0) goto cleanup;
    salted_hash(pbkdf, sizeof(pbkdf), params->salt2, params->salt2_length, x_bytes);

    esp_fill_random(random_a, sizeof(random_a));
    if (mbedtls_mpi_read_binary(&a, random_a, sizeof(random_a)) ||
        mbedtls_mpi_exp_mod(&A, &g, &a, &p, NULL) ||
        mbedtls_mpi_write_binary(&A, a_out, 256)) goto cleanup;
    mbedtls_sha256(params->prime, 256, p_hash, 0);
    g_padded[255] = (uint8_t)params->generator;
    mbedtls_sha256(g_padded, 256, g_hash, 0);
    sha256_parts3(params->prime, 256, g_padded, 256, NULL, 0, k_bytes);
    sha256_parts3(a_out, 256, params->server_b, 256, NULL, 0, u_bytes);
    if (mbedtls_mpi_read_binary(&x, x_bytes, 32) || mbedtls_mpi_read_binary(&k, k_bytes, 32) ||
        mbedtls_mpi_read_binary(&u, u_bytes, 32) ||
        mbedtls_mpi_exp_mod(&v, &g, &x, &p, NULL) ||
        mbedtls_mpi_mul_mpi(&kv, &k, &v) || mbedtls_mpi_mod_mpi(&kv, &kv, &p) ||
        mbedtls_mpi_sub_mpi(&t, &b, &kv)) goto cleanup;
    if (mbedtls_mpi_cmp_int(&t, 0) < 0 && mbedtls_mpi_add_mpi(&t, &t, &p)) goto cleanup;
    if (mbedtls_mpi_mul_mpi(&ux, &u, &x) || mbedtls_mpi_add_mpi(&exponent, &a, &ux) ||
        mbedtls_mpi_exp_mod(&S, &t, &exponent, &p, NULL) ||
        mbedtls_mpi_write_binary(&S, s_bytes, 256)) goto cleanup;
    mbedtls_sha256(s_bytes, 256, key, 0);
    for (size_t i = 0; i < 32; ++i) xor_hash[i] = p_hash[i] ^ g_hash[i];
    mbedtls_sha256(params->salt1, params->salt1_length, salt1_hash, 0);
    mbedtls_sha256(params->salt2, params->salt2_length, salt2_hash, 0);
    mbedtls_sha256_context hash;
    mbedtls_sha256_init(&hash); mbedtls_sha256_starts(&hash, 0);
    mbedtls_sha256_update(&hash, xor_hash, 32); mbedtls_sha256_update(&hash, salt1_hash, 32);
    mbedtls_sha256_update(&hash, salt2_hash, 32); mbedtls_sha256_update(&hash, a_out, 256);
    mbedtls_sha256_update(&hash, params->server_b, 256); mbedtls_sha256_update(&hash, key, 32);
    mbedtls_sha256_finish(&hash, m1_out); mbedtls_sha256_free(&hash);
    ok = true;
cleanup:
    mbedtls_platform_zeroize(ph1, sizeof(ph1)); mbedtls_platform_zeroize(pbkdf, sizeof(pbkdf));
    mbedtls_platform_zeroize(x_bytes, sizeof(x_bytes)); mbedtls_platform_zeroize(random_a, sizeof(random_a));
    mbedtls_platform_zeroize(s_bytes, sizeof(s_bytes)); mbedtls_platform_zeroize(key, sizeof(key));
    mbedtls_mpi_free(&p); mbedtls_mpi_free(&g); mbedtls_mpi_free(&b); mbedtls_mpi_free(&a);
    mbedtls_mpi_free(&A); mbedtls_mpi_free(&x); mbedtls_mpi_free(&v); mbedtls_mpi_free(&k);
    mbedtls_mpi_free(&u); mbedtls_mpi_free(&kv); mbedtls_mpi_free(&t); mbedtls_mpi_free(&ux);
    mbedtls_mpi_free(&exponent); mbedtls_mpi_free(&S);
    return ok;
}
