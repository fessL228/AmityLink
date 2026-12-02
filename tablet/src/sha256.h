#ifndef AMITY_SHA256_H
#define AMITY_SHA256_H

/* SHA-256 for the AmityLink tablet (Visual C++ 6.0, Windows 95, ANSI only).
 *
 * Provenance: the algorithm core is the public-domain implementation by
 * Brad Conte, "crypto-algorithms" repository:
 *     https://github.com/B-Con/crypto-algorithms (sha256.c, sha256.h)
 * Released by the author into the public domain. No cryptographic invention
 * is used here: the FIPS 180-2 SHA-256 round logic is kept exactly as in
 * that reference implementation.
 *
 * Adaptations for Visual C++ 6.0 / Windows 95:
 *   - types: BYTE -> unsigned char, WORD -> unsigned long,
 *     bitlen -> unsigned __int64 (VC6 has no stdint.h / unsigned long long);
 *   - names prefixed with amity_ to avoid clashes in the app;
 *   - no dynamic memory, no global state (ctx is caller-owned);
 *   - extra helpers: hex output, streaming whole-file hash.
 *
 * Verified against the FIPS 180-2 test vectors in the tablet transfer tests
 * (empty string, "abc", the two-block string, 1,000,000 x 'a').
 */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    unsigned char  data[64];      /* pending 64-byte block */
    unsigned long  datalen;       /* bytes used in data[] */
    unsigned __int64 bitlen;      /* total message length in bits */
    unsigned long  state[8];      /* working state */
} AmitySha256Ctx;

void amity_sha256_init(AmitySha256Ctx *ctx);
void amity_sha256_update(AmitySha256Ctx *ctx, const unsigned char *data,
                         unsigned long len);
void amity_sha256_final(AmitySha256Ctx *ctx, unsigned char hash[32]);

/* Digest as 64 lowercase hex characters + NUL (out must hold 65 bytes). */
void amity_sha256_hex(const unsigned char hash[32], char *hexOut65);

/* Streaming hash of a whole file with a fixed buffer.
 * Returns 1 on success and fills hexOut65 (64 hex + NUL) and *lenOut;
 * returns 0 if the file cannot be opened/read. */
int amity_sha256_file(const char *path, char *hexOut65, unsigned long *lenOut);

#ifdef __cplusplus
}
#endif

#endif /* AMITY_SHA256_H */
