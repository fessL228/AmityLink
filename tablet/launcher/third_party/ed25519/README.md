# orlp/ed25519 (pinned, independent verifier)

Upstream: https://github.com/orlp/ed25519
Pinned commit: `b1f19fab4aebe607805620d25a5e42566ce46a0e` (2022-10-02, "Update readme.md")
License: zlib-style ("as-is", permission granted, see `license.txt`, kept verbatim from upstream).

Used here: `ed25519_verify()` only — an independent Ed25519 verifier for the
`.AMU` package signature. `fixedint.h` already provides the Microsoft `__int64`
path required by Visual C++ 6.0, so the sources compile unmodified.

Files kept: `ed25519.h`, `fixedint.h`, `fe.[ch]`, `ge.[ch]`, `sc.[ch]`,
`sha512.[ch]`, `verify.c`, `precomp_data.h`, `license.txt`.
Not needed and not kept: `sign.c`, `keypair.c`, `seed.c`, `add_scalar.c`,
`key_exchange.c`, `test.c`, the DLLs, `readme.md`.

The global symbols from this directory (`ed25519_verify`, `sha512_*`, ge/fe/sc
internals) must never be linked into the same EXE as a second copy of this
library. The launcher is a standalone EXE, so it does not collide with the main
tablet client's build.
