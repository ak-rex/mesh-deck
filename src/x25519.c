#include <string.h>
#include "../ed25519/fe.h"
#include "x25519.h"

bool x25519(uint8_t out[32], const uint8_t priv[32], const uint8_t pub[32])
{
	uint8_t e[32], any = 0;
	fe x1, x2, z2, x3, z3, a, b;
	unsigned int swap = 0;
	memcpy(e, priv, 32);
	e[0] &= 248;
	e[31] = (uint8_t)((e[31] & 127) | 64);
	fe_frombytes(x1, pub);
	fe_1(x2);
	fe_0(z2);
	fe_copy(x3, x1);
	fe_1(z3);
	for (int i = 254; i >= 0; i--) {
		unsigned int bit = e[i / 8] >> (i & 7) & 1;
		swap ^= bit;
		fe_cswap(x2, x3, swap);
		fe_cswap(z2, z3, swap);
		swap = bit;
		fe_sub(a, x3, z3);
		fe_sub(b, x2, z2);
		fe_add(x2, x2, z2);
		fe_add(z2, x3, z3);
		fe_mul(z3, a, x2);
		fe_mul(z2, z2, b);
		fe_sq(a, b);
		fe_sq(b, x2);
		fe_add(x3, z3, z2);
		fe_sub(z2, z3, z2);
		fe_mul(x2, b, a);
		fe_sub(b, b, a);
		fe_sq(z2, z2);
		fe_mul121666(z3, b);
		fe_sq(x3, x3);
		fe_add(a, a, z3);
		fe_mul(z3, x1, z2);
		fe_mul(z2, b, a);
	}
	fe_cswap(x2, x3, swap);
	fe_cswap(z2, z3, swap);
	fe_invert(z2, z2);
	fe_mul(x2, x2, z2);
	fe_tobytes(out, x2);
	for (int i = 0; i < 32; i++)
		any |= out[i];
	return any != 0;
}

void x25519_public(uint8_t pub[32], uint8_t priv[32])
{
	static const uint8_t base[32] = {9};
	priv[0] &= 248;
	priv[31] = (uint8_t)((priv[31] & 127) | 64);
	x25519(pub, priv, base);
}

bool x25519_edwards(uint8_t out[32], const uint8_t priv[32], const uint8_t pub[32])
{
	uint8_t u[32];
	fe one, y, a, b;
	fe_frombytes(y, pub);
	fe_1(one);
	fe_add(a, one, y);
	fe_sub(b, one, y);
	fe_invert(b, b);
	fe_mul(a, a, b);
	fe_tobytes(u, a);
	return x25519(out, priv, u);
}
