// © 2026 Qualcomm Innovation Center, Inc. All rights reserved.
//
// SPDX-License-Identifier: BSD-3-Clause

// SHA-256 (FIPS 180-4), for the DRTM measurement of the HLOS

#include <assert.h>
#include <hyptypes.h>
#include <string.h>

#include <util.h>

#include "sha256.h"

static const uint32_t sha256_k[64] = {
	0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU,
	0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U, 0xd807aa98U, 0x12835b01U,
	0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U,
	0xc19bf174U, 0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
	0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU, 0x983e5152U,
	0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U,
	0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU,
	0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
	0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U,
	0xd6990624U, 0xf40e3585U, 0x106aa070U, 0x19a4c116U, 0x1e376c08U,
	0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU,
	0x682e6ff3U, 0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
	0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};

static inline uint32_t
ror32(uint32_t x, unsigned int n)
{
	return (x >> n) | (x << (32U - n));
}

static void
sha256_block(sha256_ctx_t *ctx, const uint8_t *p)
{
	uint32_t w[64];
	uint32_t a = ctx->h[0], b = ctx->h[1], c = ctx->h[2], d = ctx->h[3];
	uint32_t e = ctx->h[4], f = ctx->h[5], g = ctx->h[6], h = ctx->h[7];

	for (index_t i = 0U; i < 16U; i++) {
		w[i] = ((uint32_t)p[4U * i] << 24) |
		       ((uint32_t)p[(4U * i) + 1U] << 16) |
		       ((uint32_t)p[(4U * i) + 2U] << 8) |
		       (uint32_t)p[(4U * i) + 3U];
	}
	for (index_t i = 16U; i < 64U; i++) {
		uint32_t s0 = ror32(w[i - 15U], 7U) ^ ror32(w[i - 15U], 18U) ^
			      (w[i - 15U] >> 3);
		uint32_t s1 = ror32(w[i - 2U], 17U) ^ ror32(w[i - 2U], 19U) ^
			      (w[i - 2U] >> 10);
		w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
	}

	for (index_t i = 0U; i < 64U; i++) {
		uint32_t s1 = ror32(e, 6U) ^ ror32(e, 11U) ^ ror32(e, 25U);
		uint32_t ch = (e & f) ^ (~e & g);
		uint32_t t1 = h + s1 + ch + sha256_k[i] + w[i];
		uint32_t s0 = ror32(a, 2U) ^ ror32(a, 13U) ^ ror32(a, 22U);
		uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
		uint32_t t2 = s0 + mj;

		h = g;
		g = f;
		f = e;
		e = d + t1;
		d = c;
		c = b;
		b = a;
		a = t1 + t2;
	}

	ctx->h[0] += a;
	ctx->h[1] += b;
	ctx->h[2] += c;
	ctx->h[3] += d;
	ctx->h[4] += e;
	ctx->h[5] += f;
	ctx->h[6] += g;
	ctx->h[7] += h;
}

void
sha256_init(sha256_ctx_t *ctx)
{
	static const uint32_t iv[8] = {
		0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
		0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
	};

	(void)memcpy(ctx->h, iv, sizeof(iv));
	ctx->len  = 0U;
	ctx->fill = 0U;
}

void
sha256_update(sha256_ctx_t *ctx, const uint8_t *data, size_t size)
{
	ctx->len += size;

	if (ctx->fill != 0U) {
		size_t n = util_min(size, SHA256_BLOCK_SIZE - ctx->fill);
		(void)memcpy(&ctx->buf[ctx->fill], data, n);
		ctx->fill += n;
		data += n;
		size -= n;
		if (ctx->fill < SHA256_BLOCK_SIZE) {
			goto out;
		}
		sha256_block(ctx, ctx->buf);
		ctx->fill = 0U;
	}

	while (size >= SHA256_BLOCK_SIZE) {
		sha256_block(ctx, data);
		data += SHA256_BLOCK_SIZE;
		size -= SHA256_BLOCK_SIZE;
	}

	if (size != 0U) {
		(void)memcpy(ctx->buf, data, size);
		ctx->fill = size;
	}
out:
	return;
}

void
sha256_final(sha256_ctx_t *ctx, uint8_t digest[SHA256_DIGEST_SIZE])
{
	uint64_t bits = ctx->len * 8U;
	uint8_t	 pad  = 0x80U;
	uint8_t	 lenbe[8];

	sha256_update(ctx, &pad, 1U);
	pad = 0U;
	while (ctx->fill != (SHA256_BLOCK_SIZE - 8U)) {
		sha256_update(ctx, &pad, 1U);
	}
	for (index_t i = 0U; i < 8U; i++) {
		lenbe[i] = (uint8_t)(bits >> (56U - (8U * i)));
	}
	sha256_update(ctx, lenbe, sizeof(lenbe));
	assert(ctx->fill == 0U);

	for (index_t i = 0U; i < 8U; i++) {
		digest[4U * i]	      = (uint8_t)(ctx->h[i] >> 24);
		digest[(4U * i) + 1U] = (uint8_t)(ctx->h[i] >> 16);
		digest[(4U * i) + 2U] = (uint8_t)(ctx->h[i] >> 8);
		digest[(4U * i) + 3U] = (uint8_t)ctx->h[i];
	}
}

void
sha256(uint8_t digest[SHA256_DIGEST_SIZE], const uint8_t *data, size_t size)
{
	sha256_ctx_t ctx;

	sha256_init(&ctx);
	sha256_update(&ctx, data, size);
	sha256_final(&ctx, digest);
}
