/*
 * AmityLink launcher -- .AMU update package validation.
 * See amu.h for the exact binary layout.
 */
#include "amu.h"
#include "amy_sha256.h"
#include "ed25519.h"
#include "amity_update_public_key.h"

int amu_parse(const char *dir, AmuInfo *info)
{
    char path[MAX_PATH];
    unsigned char buf[L_AMU_PREFIX];
    FILE *f;
    long sz;
    unsigned long fmt, ver, plen, plat;

    make_path(path, sizeof(path), dir, L_FILE_PACKAGE);
    f = fopen(path, "rb");
    if (!f) return 0;

    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    sz = ftell(f);
    if (sz < L_AMU_PREFIX + 1 || sz > L_MAX_PACKAGE_BYTES) { fclose(f); return 0; }

    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return 0; }
    if (fread(buf, 1, L_AMU_PREFIX, f) != L_AMU_PREFIX) { fclose(f); return 0; }
    fclose(f);

    if (memcmp(buf, L_AMU_MAGIC, 8) != 0) return 0;

    fmt = load_u32le(buf + 8);     /* format */
    ver = load_u32le(buf + 12);    /* client version */
    plen = load_u32le(buf + 16);   /* EXE length */
    plat = load_u32le(buf + 20);   /* platform */

    if (fmt != L_AMU_FORMAT_VERSION) return 0;
    if (plat != L_AMU_PLATFORM_WIN95_X86) return 0;
    if (ver < 1 || ver > 0x7FFFFFFFL) return 0;
    if (plen != (unsigned long)(sz - L_AMU_PREFIX)) return 0; /* strict, fixed length */

    /* Ed25519 signature over the entire 56-byte header */
    if (!ed25519_verify(buf + L_AMU_HEADER_SIZE, buf, L_AMU_HEADER_SIZE,
                        amity_update_public_key)) {
        return 0;
    }

    info->version = (long)ver;
    info->exe_length = (long)plen;
    memcpy(info->exe_sha256, buf + 24, 32);
    memcpy(info->header, buf, L_AMU_HEADER_SIZE);
    memcpy(info->signature, buf + L_AMU_HEADER_SIZE, L_AMU_SIG_SIZE);
    return 1;
}

int amu_extract(const char *dir, const AmuInfo *info, char slot,
                char *temp_out, size_t outlen)
{
    char pkg[MAX_PATH], tmp[MAX_PATH];
    unsigned char buf[65536];
    unsigned char digest[32];
    FILE *fpkg = NULL, *ftmp = NULL;
    long remaining;
    long count = 0;
    AMY_SHA256_CTX ctx;

    make_path(pkg, sizeof(pkg), dir, L_FILE_PACKAGE);
    make_path(tmp, sizeof(tmp), dir, slot_new_file(slot));
    remove_path(tmp); /* residue from an interrupted attempt */

    fpkg = fopen(pkg, "rb");
    if (!fpkg) return 0;
    if (fseek(fpkg, L_AMU_PREFIX, SEEK_SET) != 0) { fclose(fpkg); return 0; }

    ftmp = fopen(tmp, "wb");
    if (!ftmp) { fclose(fpkg); return 0; }

    amy_sha256_init(&ctx);
    remaining = info->exe_length;
    while (remaining > 0) {
        size_t chunk = remaining > (long)sizeof(buf) ? sizeof(buf) : (size_t)remaining;
        if (fread(buf, 1, chunk, fpkg) != chunk) goto fail;
        if (fwrite(buf, 1, chunk, ftmp) != chunk) goto fail;
        amy_sha256_update(&ctx, buf, chunk);
        remaining -= (long)chunk;
        count += (long)chunk;
    }
    if (count != info->exe_length) goto fail;

    amy_sha256_final(&ctx, digest);
    if (memcmp(digest, info->exe_sha256, 32) != 0) goto fail;

    if (fclose(ftmp) != 0) { ftmp = NULL; goto fail; }
    ftmp = NULL;
    fclose(fpkg);
    fpkg = NULL;

    if (!pe_check_win95_file(tmp)) goto fail_clean;

    if (temp_out && outlen > 0) l_snprintf(temp_out, outlen, "%s", tmp);
    return 1;

fail:
    if (ftmp) fclose(ftmp);
    if (fpkg) fclose(fpkg);
fail_clean:
    remove_path(tmp);
    return 0;
}
