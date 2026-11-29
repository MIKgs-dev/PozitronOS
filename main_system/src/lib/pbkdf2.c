#include "lib/pbkdf2.h"
#include "lib/sha256.h"
#include "lib/string.h"

static void pbkdf2_f(const uint8_t* password, size_t password_len,
                     const uint8_t* salt, size_t salt_len,
                     uint32_t iterations, uint32_t block_index,
                     uint8_t out[PBKDF2_SHA256_HASH_LEN]) {
    uint8_t u[PBKDF2_SHA256_HASH_LEN];
    uint8_t t[PBKDF2_SHA256_HASH_LEN];
    uint8_t msg[256];
    size_t msg_len = salt_len + 4;

    if (msg_len > sizeof(msg)) msg_len = sizeof(msg);
    memcpy(msg, salt, salt_len);
    msg[salt_len]     = (uint8_t)(block_index >> 24);
    msg[salt_len + 1] = (uint8_t)(block_index >> 16);
    msg[salt_len + 2] = (uint8_t)(block_index >> 8);
    msg[salt_len + 3] = (uint8_t)(block_index);

    hmac_sha256(password, password_len, msg, msg_len, u);
    memcpy(t, u, PBKDF2_SHA256_HASH_LEN);

    for (uint32_t i = 1; i < iterations; i++) {
        hmac_sha256(password, password_len, u, PBKDF2_SHA256_HASH_LEN, u);
        for (int j = 0; j < PBKDF2_SHA256_HASH_LEN; j++) {
            t[j] ^= u[j];
        }
    }

    memcpy(out, t, PBKDF2_SHA256_HASH_LEN);
}

int pbkdf2_hmac_sha256(const uint8_t* password, size_t password_len,
                       const uint8_t* salt, size_t salt_len,
                       uint32_t iterations,
                       uint8_t* out, size_t out_len) {
    if (!password || !salt || !out) return -1;
    if (iterations == 0) return -1;
    if (out_len == 0) return -1;

    uint8_t block[PBKDF2_SHA256_HASH_LEN];
    uint32_t block_index = 1;
    size_t generated = 0;

    while (generated < out_len) {
        pbkdf2_f(password, password_len, salt, salt_len, iterations, block_index, block);
        size_t copy = out_len - generated;
        if (copy > PBKDF2_SHA256_HASH_LEN) copy = PBKDF2_SHA256_HASH_LEN;
        memcpy(out + generated, block, copy);
        generated += copy;
        block_index++;
    }

    return 0;
}