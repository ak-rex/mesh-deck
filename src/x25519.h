#pragma once

#include <stdbool.h>
#include <stdint.h>

void x25519_public(uint8_t pub[32], uint8_t priv[32]);
bool x25519_edwards(uint8_t out[32], const uint8_t priv[32], const uint8_t pub[32]);
bool x25519(uint8_t out[32], const uint8_t priv[32], const uint8_t pub[32]);
