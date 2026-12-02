/*
 * AmityLink launcher -- SHA-256 known-answer self test (console).
 *
 * Runs the three standard test vectors used by the upstream sha256_test.c:
 *   SHA-256("abc")                       = ba7816bf...
 *   SHA-256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")
 *                                        = 248d6a61...
 *   SHA-256(100000 x "a")                = cdc76e5c...
 * Exits 0 on success, 1 on failure.
 */
#include <stdio.h>
#include <string.h>
#include "amy_sha256.h"

static int check_one(const unsigned char *text, size_t len,
                     const unsigned char expected[AMY_SHA256_BLOCK_SIZE])
{
    AMY_SHA256_CTX ctx;
    unsigned char hash[AMY_SHA256_BLOCK_SIZE];
    amy_sha256_init(&ctx);
    amy_sha256_update(&ctx, text, len);
    amy_sha256_final(&ctx, hash);
    return memcmp(hash, expected, AMY_SHA256_BLOCK_SIZE) == 0;
}

int main(void)
{
    static const unsigned char text1[] = "abc";
    static const unsigned char text2[] =
        "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    static const unsigned char text3[] = "aaaaaaaaaa";
    static const unsigned char hash1[AMY_SHA256_BLOCK_SIZE] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    static const unsigned char hash2[AMY_SHA256_BLOCK_SIZE] = {
        0x24,0x8d,0x6a,0x61,0xd2,0x06,0x38,0xb8,0xe5,0xc0,0x26,0x93,0x0c,0x3e,0x60,0x39,
        0xa3,0x3c,0xe4,0x59,0x64,0xff,0x21,0x67,0xf6,0xec,0xed,0xd4,0x19,0xdb,0x06,0xc1
    };
    static const unsigned char hash3[AMY_SHA256_BLOCK_SIZE] = {
        0xcd,0xc7,0x6e,0x5c,0x99,0x14,0xfb,0x92,0x81,0xa1,0xc7,0xe2,0x84,0xd7,0x3e,0x67,
        0xf1,0x80,0x9a,0x48,0xa4,0x97,0x20,0x0e,0x04,0x6d,0x39,0xcc,0xc7,0x11,0x2c,0xd0
    };
    int pass = 1;
    int idx;
    AMY_SHA256_CTX ctx;
    unsigned char hash[AMY_SHA256_BLOCK_SIZE];

    pass = pass && check_one(text1, strlen((const char *)text1), hash1);
    pass = pass && check_one(text2, strlen((const char *)text2), hash2);

    amy_sha256_init(&ctx);
    for (idx = 0; idx < 100000; ++idx)
        amy_sha256_update(&ctx, text3, strlen((const char *)text3));
    amy_sha256_final(&ctx, hash);
    pass = pass && (memcmp(hash, hash3, AMY_SHA256_BLOCK_SIZE) == 0);

    printf("SHA-256 self test: %s\n", pass ? "SUCCEEDED" : "FAILED");
    return pass ? 0 : 1;
}
