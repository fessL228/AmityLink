# SHA-256 (pinned, public domain)

Upstream: https://github.com/B-Con/crypto-algorithms (Brad Conte)
Pinned commit: `cfbde48414baacf51fc7c74f275190881f037d32` (2015-04-27, "Fixed typo in log string.")
License: public domain — upstream README: "This code is released into the
public domain free of any restrictions." Tested against standard known-answer
vectors by the author; the launcher smoke test re-checks the same vectors
(`sha256_test.c`).

Files:
- `sha256.c`, `sha256.h`, `sha256_test.c` — pristine upstream copies (reference
  and known-answer tests). The pristine `sha256.h` uses `unsigned long long`,
  which Visual C++ 6.0 does not support, so the build does not use it.
- `amy_sha256.c`, `amy_sha256.h` — the build uses these: algorithm unchanged,
  public symbols renamed with the `amy_` prefix (so `BYTE`/`WORD`/`SHA256_CTX`
  do not collide with `windows.h`) and `unsigned long long` replaced by
  `unsigned __int64` for VC6.

This SHA-256 is independent from the main tablet client's implementation: the
launcher is a standalone EXE and shares no source files with `tablet/src`, so
reusing or adding another SHA-256 on the client side cannot conflict with it.
