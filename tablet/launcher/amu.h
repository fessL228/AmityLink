/*
 * AmityLink launcher -- .AMU update package validation.
 * Target: Windows 95 / AMD Am5x86, ANSI C (Visual C++ 6.0), ASCII.
 *
 * .AMU layout (see docs/file-transfer.md and tools/update_package.py):
 *   bytes 0..55   56-byte header: "AMITYUP\0", u32 format=1, u32 version,
 *                  u32 exe length, u32 platform=1, 32-byte SHA-256 of the EXE
 *   bytes 56..119 64-byte Ed25519 signature over the whole header
 *   bytes 120..   the EXE payload, exactly `exe length` bytes
 * Whole file <= 16 MiB.
 */
#ifndef AMITY_AMU_H
#define AMITY_AMU_H

#include "launcher.h"

typedef struct {
    long version;                 /* client version from the header */
    long exe_length;              /* payload length from the header */
    unsigned char exe_sha256[32]; /* expected SHA-256 of the payload */
    unsigned char header[L_AMU_HEADER_SIZE];
    unsigned char signature[L_AMU_SIG_SIZE];
} AmuInfo;

/* Validates UPDATE.PKG in `dir`: size, magic, format/platform, version range,
   exact payload length and the Ed25519 signature (pinned public key).
   Returns 1 and fills `info` on success, 0 on any failure. */
int amu_parse(const char *dir, AmuInfo *info);

/* Copies the verified payload of UPDATE.PKG into the inactive slot's temp
   file (<slot>.NEW), streaming SHA-256 and checking byte count, digest and
   the Win95/PE sanity check. On success `temp_out` receives the temp path.
   Returns 1 on success; 0 on failure (temp file removed). */
int amu_extract(const char *dir, const AmuInfo *info, char slot,
                char *temp_out, size_t outlen);

#endif /* AMITY_AMU_H */
