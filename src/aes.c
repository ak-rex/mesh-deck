#include <string.h>
#include "aes.h"

typedef struct {
	uint8_t rk[240];
	int rounds;
} aes_key_t;

static uint8_t s_box[256];

static uint8_t rotl8(uint8_t v, int n)
{
	return (uint8_t)((v << n) | (v >> (8 - n)));
}

static uint8_t xtime(uint8_t v)
{
	return (uint8_t)((v << 1) ^ ((v & 0x80) ? 0x1b : 0));
}

static void make_box(void)
{
	uint8_t p = 1, q = 1;
	if (s_box[0])
		return;
	do {
		p = (uint8_t)(p ^ xtime(p));
		q ^= (uint8_t)(q << 1);
		q ^= (uint8_t)(q << 2);
		q ^= (uint8_t)(q << 4);
		if (q & 0x80)
			q ^= 0x09;
		s_box[p] = (uint8_t)(q ^ rotl8(q, 1) ^ rotl8(q, 2) ^ rotl8(q, 3) ^ rotl8(q, 4) ^ 0x63);
	} while (p != 1);
	s_box[0] = 0x63;
}

static void expand(aes_key_t *k, const uint8_t *key, int key_len)
{
	int nk = key_len / 4;
	uint8_t rcon = 1;
	make_box();
	k->rounds = nk + 6;
	memcpy(k->rk, key, (size_t)key_len);
	for (int i = nk; i < 4 * (k->rounds + 1); i++) {
		uint8_t t[4];
		memcpy(t, k->rk + 4 * (i - 1), 4);
		if (i % nk == 0) {
			uint8_t f = t[0];
			t[0] = (uint8_t)(s_box[t[1]] ^ rcon);
			t[1] = s_box[t[2]];
			t[2] = s_box[t[3]];
			t[3] = s_box[f];
			rcon = xtime(rcon);
		} else if (nk > 6 && i % nk == 4) {
			for (int j = 0; j < 4; j++)
				t[j] = s_box[t[j]];
		}
		for (int j = 0; j < 4; j++)
			k->rk[4 * i + j] = k->rk[4 * (i - nk) + j] ^ t[j];
	}
}

static void add_key(uint8_t *s, const uint8_t *rk)
{
	for (int i = 0; i < 16; i++)
		s[i] ^= rk[i];
}

static void block(const aes_key_t *k, const uint8_t in[16], uint8_t out[16])
{
	uint8_t s[16], t[16];
	memcpy(s, in, 16);
	add_key(s, k->rk);
	for (int r = 1; r <= k->rounds; r++) {
		for (int c = 0; c < 4; c++)
			for (int j = 0; j < 4; j++)
				t[4 * c + j] = s_box[s[4 * ((c + j) & 3) + j]];
		if (r < k->rounds) {
			for (int c = 0; c < 4; c++) {
				uint8_t *a = t + 4 * c;
				uint8_t all = a[0] ^ a[1] ^ a[2] ^ a[3], first = a[0];
				a[0] ^= all ^ xtime(a[0] ^ a[1]);
				a[1] ^= all ^ xtime(a[1] ^ a[2]);
				a[2] ^= all ^ xtime(a[2] ^ a[3]);
				a[3] ^= all ^ xtime(a[3] ^ first);
			}
		}
		memcpy(s, t, 16);
		add_key(s, k->rk + 16 * r);
	}
	memcpy(out, s, 16);
}

void aes_encrypt_block(const uint8_t *key, int key_len, const uint8_t in[16], uint8_t out[16])
{
	aes_key_t k;
	expand(&k, key, key_len);
	block(&k, in, out);
}

void aes_ctr(const uint8_t *key, int key_len, const uint8_t nonce[16], uint8_t *data, size_t n)
{
	aes_key_t k;
	uint8_t ctr[16], pad[16];
	expand(&k, key, key_len);
	memcpy(ctr, nonce, 16);
	for (size_t i = 0; i < n; i++) {
		if (i % 16 == 0) {
			block(&k, ctr, pad);
			for (int j = 15; j >= 12; j--)
				if (++ctr[j])
					break;
		}
		data[i] ^= pad[i % 16];
	}
}

static uint8_t times(uint8_t v, int by)
{
	uint8_t two = xtime(v), four = xtime(two), eight = xtime(four);
	return (uint8_t)((by & 1 ? v : 0) ^ (by & 2 ? two : 0) ^ (by & 4 ? four : 0) ^ (by & 8 ? eight : 0));
}

void aes_decrypt_block(const uint8_t *key, int key_len, const uint8_t in[16], uint8_t out[16])
{
	aes_key_t k;
	uint8_t s[16], t[16], back[256];
	expand(&k, key, key_len);
	for (int i = 0; i < 256; i++)
		back[s_box[i]] = (uint8_t)i;
	memcpy(s, in, 16);
	add_key(s, k.rk + 16 * k.rounds);
	for (int r = k.rounds - 1; r >= 0; r--) {
		for (int c = 0; c < 4; c++)
			for (int j = 0; j < 4; j++)
				t[4 * ((c + j) & 3) + j] = back[s[4 * c + j]];
		add_key(t, k.rk + 16 * r);
		for (int c = 0; c < 4 && r; c++) {
			uint8_t a[4];
			memcpy(a, t + 4 * c, 4);
			for (int j = 0; j < 4; j++)
				t[4 * c + j] = times(a[j], 14) ^ times(a[(j + 1) & 3], 11) ^ times(a[(j + 2) & 3], 13) ^ times(a[(j + 3) & 3], 9);
		}
		memcpy(s, t, 16);
	}
	memcpy(out, s, 16);
}

static void ccm(const aes_key_t *k, const uint8_t nonce[13], const uint8_t *in, uint8_t *out, size_t n, bool seal, uint8_t tag[8])
{
	uint8_t x[16] = {0x19}, a[16] = {0x01}, pad[16];
	memcpy(x + 1, nonce, 13);
	memcpy(a + 1, nonce, 13);
	x[14] = (uint8_t)(n >> 8);
	x[15] = (uint8_t)n;
	block(k, x, x);
	for (size_t i = 0; i < n; i++) {
		if (i % 16 == 0) {
			a[14] = (uint8_t)((i / 16 + 1) >> 8);
			a[15] = (uint8_t)(i / 16 + 1);
			block(k, a, pad);
		}
		uint8_t c = in[i];
		out[i] = c ^ pad[i % 16];
		x[i % 16] ^= seal ? c : out[i];
		if (i % 16 == 15 || i + 1 == n)
			block(k, x, x);
	}
	a[14] = a[15] = 0;
	block(k, a, pad);
	for (int i = 0; i < 8; i++)
		tag[i] = x[i] ^ pad[i];
}

void aes_ccm_seal(const uint8_t key[32], const uint8_t nonce[13], const uint8_t *in, uint8_t *out, size_t n, uint8_t tag[8])
{
	aes_key_t k;
	expand(&k, key, 32);
	ccm(&k, nonce, in, out, n, true, tag);
}

bool aes_ccm_open(const uint8_t key[32], const uint8_t nonce[13], const uint8_t *in, uint8_t *out, size_t n, const uint8_t tag[8])
{
	aes_key_t k;
	uint8_t t[8], bad = 0;
	expand(&k, key, 32);
	ccm(&k, nonce, in, out, n, false, t);
	for (int i = 0; i < 8; i++)
		bad |= t[i] ^ tag[i];
	return bad == 0;
}
