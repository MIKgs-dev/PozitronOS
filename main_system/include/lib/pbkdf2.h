#ifndef LIB_PBKDF2_H
#define LIB_PBKDF2_H

#include <stdint.h>
#include <stddef.h>

#define PBKDF2_SHA256_HASH_LEN 32

int pbkdf2_hmac_sha256(const uint8_t* password, size_t password_len,
                       const uint8_t* salt, size_t salt_len,
                       uint32_t iterations,
                       uint8_t* out, size_t out_len);

#endif