#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t salt1[64];
    size_t salt1_length;
    uint8_t salt2[64];
    size_t salt2_length;
    uint8_t prime[256];
    uint8_t server_b[256];
    uint32_t generator;
    uint64_t srp_id;
} telegram_srp_params_t;

bool telegram_srp_proof(const telegram_srp_params_t *params,
                        const char *password, uint8_t a_out[256],
                        uint8_t m1_out[32]);

