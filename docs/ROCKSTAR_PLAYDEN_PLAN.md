# Rockstar launcher support, following Playden

**Status:** implementation plan for draft PR #253. The selected approach is Playden's publisher pack and launcher-helper flow. This is not the official Rockstar Games Launcher path in the issue's original wording; the issue should be updated to reflect this scope before the feature is considered complete.

## First target

Start with the vanilla Steam copy of **Grand Theft Auto IV: The Complete Edition** (Steam app 12210). Keep Steam's ownership checks and account sign-in in the flow. Do not claim support for GTA V, Max Payne 3, or Red Dead Redemption 2 until each has its own validation; GTA V Enhanced and RDR2 also depend on D3D12, which is not established on OrbisDesk.

For GTA IV, the Steam entry normally opens `PlayGTAIV.exe`. Playden starts the game's `GTAIV/GTAIV.exe` directly with the launcher's arguments and runs its launcher helper beside the game. The existing Big Picture executable override can represent the direct executable and arguments, but it does not supply the helper or Social Club state by itself.

## Playden flow to port

1. **Verify the game path first.** GTA IV has reached DXVK rendering on OrbisDesk, then stalled while loading after exhausting file descriptors at roughly 660 open descriptors. Fix or isolate that blocker before interpreting a Rockstar handoff failure.
2. **Prepare the pinned publisher pack.** Download the versioned pack, verify both its pinned archive hash and unpacked tree hash, then stage the validated runtime. Never run an unverified pack. Keep version pins and pack files outside the game folder until Play is prepared.
3. **Extract the game's Social Club installer.** Read its self-extracting 7z archive with LZMA, BCJ2 and x86 BCJ support. Preserve the Social Club version required by the installed title across game updates.
4. **Add a helper guest before the game.** Start the pack's helper beside the game and make the title observe it as its launcher through the Playden process/module identity behavior. The helper must have a distinct Windows process identity and share the title's Wine server. The game itself remains in the GPU-owning title process.
5. **Stage per-title state at Play.** Apply the title's manifest files, registry values, ini and command-line arguments. Keep each title's configuration explicit and reversible; do not globally register the Rockstar stand-in for unrelated games.
6. **Sign in and hand off.** Reuse the phone relay pattern for Rockstar's token flow and renewal, protect saved credentials, and let the helper complete the supported offline/session handoff. Steam ownership remains enforced. Online play is out of scope for the first target.

## OrbisDesk constraints

- OrbisDesk currently runs most Windows programs in one guest process. Its separate-process Wine path can share the title's Wine server, but the separate process does not own a GPU. That is acceptable only if the Rockstar helper is non-rendering and the game stays in the title process. If the pack requires the helper to render a UI, stop and scope that graphics work separately.
- There is no Rockstar publisher-pack staging, Social Club extraction, account flow or per-title helper identity integration in `dev` today. Steam's executable override and Steam URL handler are useful launch plumbing, not the missing publisher integration.
- Keep pack integrity checks, version compatibility, cancellation and cleanup in scope. A partially staged runtime must not be used on the next launch.
- The Playden publisher pack is closed and contains third-party binaries. The draft adopts that dependency as the selected plan; it must not be represented as source-built OrbisDesk code. Record the pack's provenance, license/redistribution terms and exact hashes before enabling downloads in a release.

## Acceptance for the first title

- The pinned pack is downloaded or found locally, verified, prepared and staged without modifying the installed game's files.
- Social Club components are extracted from the game's installer and the expected version is retained on update.
- The helper starts with its own process identity, is visible to the game's launcher checks, and is cleaned up when the title exits.
- The vanilla GTA IV executable receives the expected arguments and reaches its menu after legitimate Steam/Rockstar sign-in.
- No unrelated game sees Rockstar registry values, DLLs, helper identity or launch options.
- The 660-descriptor GTA IV load failure is measured separately; a launcher handoff test is not called successful if the game still stalls before the menu.

## Follow-up titles

After GTA IV acceptance, add a separate title manifest and hardware validation for GTA V Legacy and Max Payne 3. Treat GTA V Enhanced and RDR2 as blocked on D3D12 validation. Keep title-specific audio, launch arguments, installer extraction and account errors in data/configuration where possible rather than adding global behavior.

## Playden implementation references

The plan follows Playden's publisher runtime at `src/runtime/publisher_{manifest,pack,runtime,stage}.cpp`, publisher account and refresh code, and the Rockstar helper implementation. Relevant upstream Playden commits include `1939686b` (helper flow and publisher pack), `db4bec42` (x86 BCJ extraction), and `b6fc7ca6` (preserve a title's Social Club across updates). OrbisDesk's port must adapt those interfaces to its native Steam/Big Picture host rather than copying Playden's homebrew UI wholesale.
