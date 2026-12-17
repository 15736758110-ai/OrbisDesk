# Playden's Epic Games Store protocol code

These files are copied unchanged from [Playden for PS5](https://github.com/leolobato/playden-ps5) (GPL-3.0-or-later),
commit `d963fbe12a517d011e7fe0f815a43aae826bcab8`:

- `epic/client_config.*`, `epic/http.*`, `epic/hash.*`, `epic/auth.*`, `epic/api.*` and `epic/art_url.h`
- `platform/secret.h`

Only the protocol is taken from Playden: the device-code sign-in, token refresh, the library and catalog calls, and the
manifest location. OrbisDesk keeps the session itself (`native/epic/epic_session.cpp`) and its own Big Picture page
(`native/epic/epic_client.cpp`).

The rest of OrbisDesk's Playden code is the older pinned commit `fb74dbf` (`upstream/playden-ps5`). These files need
two things from its HTTP client that it didn't have yet, an `HttpMethod::kDelete` and `HttpRequest::connect_timeout_ms`.
`native/steam/patches/0012-http-delete-and-connect-timeout.patch` adds both.

`tools/build-steam-hosted.py` copies this folder into its Playden build tree and compiles the `.cpp` files with the
Steam client.

To update them, copy the same files from a newer Playden commit, change the commit above, and run
`tests/test_epic_host.py`.
