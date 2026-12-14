# OrbisDesk release updates

[English](RELEASE_UPDATES.md) | [Español](RELEASE_UPDATES-es.md)

## Design

The hosted Steam Big Picture client starts checking for a newer OrbisDesk version in the background during startup,
after networking and the CA bundle are ready. This does not block startup or library loading. When a newer release is
found, a small banner appears in the top bar and points the user to Settings. Settings also has an **OrbisDesk updates**
row for a manual check and the download action.

Only published OrbisDesk releases are considered: drafts, CI artifacts, and releases for other tags are ignored. The
project currently labels its published beta releases as prereleases, so those published releases are eligible. The
newest matching release must have the `orbisdesk-NN.NN-<12-hex-SHA>` tag and an `OrbisDesk.pkg` asset with a published
SHA-256 digest.

The user confirms the download. It is saved as
`/data/pkg/OrbisDesk-NN.NN-<12-hex-SHA>.pkg.part` while downloading, then renamed to `.pkg` only after its size/ranges
and SHA-256 have been verified. Interrupted downloads resume from the partial file. The app never installs the PKG;
the user installs it through GoldHEN Package Installer. Release URLs and redirects are restricted to GitHub release
asset hosts.

## Current release-channel state

At implementation time, the repository's publishing workflow marked published OrbisDesk releases as prereleases.
The updater reads the published release list instead of GitHub's stable-only `releases/latest` endpoint, so the
published beta package can be offered while draft releases remain invisible.

This first implementation checks when the hosted Steam Big Picture client starts. It does not check during a Windows
desktop-only start, run on a schedule, or install updates automatically.
