#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

void aes_encrypt_block(const uint8_t *key, int key_len, const uint8_t in[16], uint8_t out[16]);
void aes_decrypt_block(const uint8_t *key, int key_len, const uint8_t in[16], uint8_t out[16]);
void aes_ccm_seal(const uint8_t key[32], const uint8_t nonce[13], const uint8_t *in, uint8_t *out, size_t n, uint8_t tag[8]);
bool aes_ccm_open(const uint8_t key[32], const uint8_t nonce[13], const uint8_t *in, uint8_t *out, size_t n, const uint8_t tag[8]);
void aes_ctr(const uint8_t *key, int key_len, const uint8_t nonce[16], uint8_t *data, size_t n);
