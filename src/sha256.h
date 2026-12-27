#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
	uint32_t h[8];
	uint8_t buf[64];
	uint64_t len;
} sha256_t;

void sha256_begin(sha256_t *s);
void sha256_add(sha256_t *s, const void *data, size_t n);
void sha256_end(sha256_t *s, uint8_t out[32]);
void sha256(const void *data, size_t n, uint8_t out[32]);
void sha256_hmac(const uint8_t *key, size_t key_len, const void *data, size_t n, uint8_t out[32]);
