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

The hosted Steam build includes the pinned SDK's `7zDec.c` with `Z7_NO_METHODS_FILTERS` and
`Z7_NO_METHOD_LZMA2`. Playden's Social Club installer reader calls `SzArEx_Open`, whose 7z parser needs
`SzAr_DecodeFolder` to unpack compressed archive headers before the reader decodes file payloads itself.
