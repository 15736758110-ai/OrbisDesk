# Playden publisher runtime source

These publisher pack, Social Club runtime, stage, account and phone relay sources are copied from
[Playden for PS5](https://github.com/leolobato/playden-ps5), GPL-3.0-or-later, commit
`d5acf7fa5f7746fcc0612892a172838c2bd65aee` (2026-12-17 audit checkout). Keep upstream file headers and
license notices intact. OrbisDesk integration and PS4 adaptations belong in separate files or documented patches.

The publisher pack itself contains closed third-party binaries. OrbisDesk must not bundle those binaries in its source
or package; the runtime integration must fetch only a pinned artifact from Playden's official pack endpoint and verify
its digest before installation. Pack redistribution terms were not found during the source audit.

One compatibility adjustment: `runtime/publisher_account.cpp` uses the older pinned Playden `Storage::WriteAtomic`
API for the non-secret first-run notice. Playden's newer `WriteAtomicOpen` is not present in OrbisDesk's pinned
Steam host and changes file permissions for FTP access, which this marker does not need.

`runtime/unsupported_7z_decode.c` is an OrbisDesk compatibility stub for the generic 7-Zip decoder entry point.
Playden's `publisher_runtime.cpp` decodes the Social Club installer codecs directly and does not call this API; the
stub lets us avoid adding an unused LZMA2 implementation to the hosted Steam object.
