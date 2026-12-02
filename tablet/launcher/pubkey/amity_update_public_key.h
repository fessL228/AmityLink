/*
 * AmityLink launcher -- Ed25519 public key for UPDATE.PKG verification.
 *
 * PLACEHOLDER, not a real key. This checked-in file is never modified by the
 * build: builds without AMITY_PUBKEY_H compile this all-zero placeholder, and
 * a real key is prepared out-of-tree and passed in per build:
 *
 *   python tools/update_package.py public-header \
 *       --public-key <raw-32-byte-key-file> \
 *       --output build\launcher\pubkey\amity_update_public_key.h
 *   set AMITY_PUBKEY_H=build\launcher\pubkey\amity_update_public_key.h
 *   build_launcher.bat
 *
 * The generated header keeps the exact guard AMITY_UPDATE_PUBLIC_KEY_H and the
 * symbol amity_update_public_key[32] used by amu.c. The all-zero placeholder
 * below makes every Ed25519 signature check fail, so no update is accepted
 * until a real key is compiled in (see tablet/launcher/README.md).
 *
 * Never commit a signing private key or a test key into the project.
 */
#ifndef AMITY_UPDATE_PUBLIC_KEY_H
#define AMITY_UPDATE_PUBLIC_KEY_H

static const unsigned char amity_update_public_key[32] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

#endif /* AMITY_UPDATE_PUBLIC_KEY_H */
