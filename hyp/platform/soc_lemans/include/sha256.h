// © 2026 Qualcomm Innovation Center, Inc. All rights reserved.
//
// SPDX-License-Identifier: BSD-3-Clause

#define SHA256_DIGEST_SIZE 32U
#define SHA256_BLOCK_SIZE  64U

typedef struct sha256_ctx {
	uint32_t h[8];
	uint64_t len;
	size_t	 fill;
	uint8_t	 buf[SHA256_BLOCK_SIZE];
} sha256_ctx_t;

void
sha256_init(sha256_ctx_t *ctx);

void
sha256_update(sha256_ctx_t *ctx, const uint8_t *data, size_t size);

void
sha256_final(sha256_ctx_t *ctx, uint8_t digest[SHA256_DIGEST_SIZE]);

void
sha256(uint8_t digest[SHA256_DIGEST_SIZE], const uint8_t *data, size_t size);
