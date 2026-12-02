# Smoke-test helper: drives tools/update_package.py programmatically so the
# launcher can be exercised with a throwaway Ed25519 key generated at runtime
# in %TEMP% (never stored in the repository).
# Usage: python up_helper.py <toolsdir> <mode> <args...>
#   keygen <priv> <pubraw> <header>
#   pack   <client> <version> <priv> <out>     (verifies after packing)
#   verify <pubraw> <package>
import sys
from pathlib import Path

sys.path.insert(0, sys.argv[1])
import update_package as up
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import (
    Ed25519PrivateKey, Ed25519PublicKey)

mode = sys.argv[2]

if mode == 'keygen':
    priv, pubraw, hdr = (Path(x) for x in sys.argv[3:6])
    key = Ed25519PrivateKey.generate()
    priv.write_bytes(key.private_bytes(
        serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
        serialization.NoEncryption()))
    raw = key.public_key().public_bytes(
        serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    pubraw.write_bytes(raw)
    values = ', '.join('0x%02x' % b for b in raw)
    hdr.write_text(
        '#ifndef AMITY_UPDATE_PUBLIC_KEY_H\n'
        '#define AMITY_UPDATE_PUBLIC_KEY_H\n\n'
        'static const unsigned char amity_update_public_key[32] = { %s };\n\n'
        '#endif\n' % values)
    print('KEYGEN_OK')

elif mode == 'pack':
    client, version = sys.argv[3], int(sys.argv[4])
    privpath, out = sys.argv[5], sys.argv[6]
    data = Path(client).read_bytes()
    key = serialization.load_pem_private_key(
        Path(privpath).read_bytes(), password=None)
    pkg = up.pack(data, version, key)
    Path(out).write_bytes(pkg)
    up.verify(pkg, key.public_key())  # sanity check before handing off
    print('PACK_OK v%d %d bytes' % (version, len(pkg)))

elif mode == 'verify':
    pubraw, pkg = sys.argv[3], sys.argv[4]
    pub = Ed25519PublicKey.from_public_bytes(Path(pubraw).read_bytes())
    up.verify(Path(pkg).read_bytes(), pub)
    print('VERIFY_OK')

else:
    raise SystemExit('unknown mode %s' % mode)
