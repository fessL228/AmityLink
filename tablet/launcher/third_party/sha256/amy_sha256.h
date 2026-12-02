/*
 * amy_sha256.h -- SHA-256 for the AmityLink launcher.
 *
 * Derived from sha256.c / sha256.h by Brad Conte (public domain; see
 * third_party/sha256/README.md for the pinned upstream commit and license).
 * Adaptations for Visual C++ 6.0 / Windows 95:
 *   - renamed types and functions with the amy_ prefix so BYTE/WORD/... do not
 *     collide with windows.h in the same translation unit;
 *   - "unsigned long long" -> "unsigned __int64" (VC6 has no long long).
 * The algorithm itself is unchanged.
 */
#ifndef AMY_SHA256_H
#define AMY_SHA256_H

#include <stddef.h>

#define AMY_SHA256_BLOCK_SIZE 32 /* digest bytes */

typedef struct {
    unsigned char data[64];
    unsigned long datalen;
    unsigned __int64 bitlen;
    unsigned long state[8];
} AMY_SHA256_CTX;

void amy_sha256_init(AMY_SHA256_CTX *ctx);
void amy_sha256_update(AMY_SHA256_CTX *ctx, const unsigned char data[], size_t len);
void amy_sha256_final(AMY_SHA256_CTX *ctx, unsigned char hash[AMY_SHA256_BLOCK_SIZE]);

#endif /* AMY_SHA256_H */
