# Rockstar support following Playden

[English](ROCKSTAR_PLAYDEN_PLAN.md) | [Español](ROCKSTAR_PLAYDEN_PLAN-es.md)

**Status:** implementation plan. Issue [#355](https://github.com/jl-casella/OrbisDesk/issues/355) scoped the approaches; after that review, the user selected Playden's approach for this work, starting with GTA IV. This replaces #253's earlier requirement to run Rockstar's official launcher without a stand-in. The plan must keep Steam ownership checks and real Rockstar account authentication; it must describe the helper as a stand-in and must not claim the official launcher runs. This is not permission to bypass Steam ownership or Rockstar authentication.

## Step 0: record the test-only pack boundary

The user approved fetching Playden's pinned Rockstar pack to the console for an initial compatibility test. The archive and extracted binaries stay outside the source tree and OrbisDesk package; fetch only from Playden's official endpoint and verify the pinned archive and tree hashes before use. This approval does not establish a license for redistribution or bundling. Before publishing automated pack downloads or including any pack binaries in a release, review and record the license, provenance, permitted use, and redistribution terms. If those terms do not allow the planned distribution, keep the pack external or choose another approach.

## First target

Start with the vanilla Steam copy of **Grand Theft Auto IV: The Complete Edition** (Steam app 12210). Keep Steam ownership checks in the flow. Rockstar authentication and the permitted launcher handoff remain subject to the product decision above. Do not claim support for GTA V, Max Payne 3, or Red Dead Redemption 2 until each has its own validation; GTA V Enhanced and RDR2 also depend on D3D12, which is not established on OrbisDesk.

For GTA IV, Steam normally opens `PlayGTAIV.exe`. Its installer path starts Rockstar's launcher installer, which cannot start as a child PS5 title. Playden addressed this in commit [`044ac39`](https://github.com/leolobato/playden-ps5/commit/044ac39), closing issue [#1438](https://github.com/leolobato/playden-ps5/issues/1438): the recipe starts `GTAIV/GTAIV.exe` directly, with the launcher helper beside the game. The available console report reached play but stopped within a minute, so it is a starting point, not end-to-end compatibility evidence. OrbisDesk's executable override can select the direct executable and arguments, but does not provide the helper or Social Club state.

## Playden flow to investigate

1. **Re-measure the game baseline.** The approximately 658-descriptor EMFILE stall is from the 04.60-era GTA IV run-0034 ([GUEST_COMPATIBILITY.md](GUEST_COMPATIBILITY.md#follow-up-after-the-0461-test)). Later work, including the December 6 `diag/gta-iv-perf` investigation, may have changed how far the game gets. Reproduce on the current candidate and record the first failing operation, descriptor counts, and whether the game reaches its menu. Do not use the old count as a gate or attribute a new failure to launcher handoff until this is measured.
2. **Prepare the test publisher pack.** For the initial console test, fetch the pinned archive from Playden's separate official publisher-pack host and verify the archive and unpacked-tree hashes before staging. The closed binaries stay outside the source tree and OrbisDesk package. No pack-specific license or redistribution terms were found in the public notices; review those terms before enabling ongoing automated downloads or release distribution. Keep pack files and version pins outside the game directory. Never execute unverified contents.
3. **Extract the game's Social Club installer.** Read its self-extracting 7z archive with LZMA, BCJ2, and x86 BCJ support. Preserve the Social Club version required by the installed title across game updates.
4. **Solve helper identity and handoff.** OrbisDesk usually runs Windows guests inside explorer's title process. A Playden-style helper must instead have a distinct Windows process identity, share the title's Wine server, and appear to the game as its launcher/parent. This is the central engineering risk, not just process creation. Playden used Wine changes 1011–1013 and 1022–1023 for shared-server second-process behavior and process/module identity queries (listed in #355). OrbisDesk already has a separate-process Wine path ([POP_SEPARATE_PROCESS.md](POP_SEPARATE_PROCESS.md)); investigate whether its child-process handles and title-launch route can host the helper, then identify the required Wine API virtualization for parent PID, process enumeration, and module paths. Do not assume the existing path supplies Playden's semantics. The game must remain in the title process unless rendering in a child is separately proven.
5. **Stage per-title state at Play.** Apply manifest files, registry values, ini, and command-line arguments for that title only. Keep the setup explicit, reversible, and isolated from unrelated games.
6. **Resolve sign-in and handoff semantics.** Playden uses a phone relay and token flow; define the credential storage, authentication, renewal, and error behavior. Document exactly which Steam ownership and Rockstar authentication checks run. The selected path uses an authenticated Rockstar session with a stand-in; it does not execute Rockstar's official launcher. Online play remains out of scope for the initial target unless separately approved and validated.

## OrbisDesk constraints and evidence

- The separate-process path is real but bounded. In [POP_SEPARATE_PROCESS.md](POP_SEPARATE_PROCESS.md#direct3d-in-the-separate-process), physical test D.4a records a separate-process attempt to load `libSceGnmDriver.sprx` ending in a kernel fatal trap; the documented architecture keeps GPU/VideoOut in the title. Therefore the plan assumes a non-rendering helper and a game in the title process. That is a design assumption to validate against the pack, not a proven property of every helper version.
- There is no Rockstar publisher-pack staging, Social Club extraction, account flow, or per-title helper identity integration in `dev`. Steam executable overrides and URL handlers are launch plumbing only.
- Keep pack integrity checks, version compatibility, cancellation, and cleanup in scope. A partially staged runtime must not be used by the next launch.
- The publisher pack is closed third-party software. It must not be represented as source-built OrbisDesk code. The initial test-only fetch is authorized; distribution in OrbisDesk source or releases still requires a separate terms review.

## Acceptance for the first title

- The initial test uses the separately fetched pinned pack, with archive and tree hashes verified; it is not bundled in OrbisDesk source or the test package. Any later release distribution requires a separate terms review.
- A current GTA IV baseline is measured independently of the launcher handoff.
- Social Club components are extracted from the game's installer and the required version is retained on game update.
- The helper has a distinct process identity, is recognized by the game as its launcher, and is cleaned up when the title exits.
- The vanilla GTA IV executable receives the expected arguments and reaches its menu.
- The exact Steam ownership and Rockstar authentication behavior has been approved and documented; no claim of real-launcher execution is made if the stand-in replaces it.
- No unrelated game sees Rockstar registry values, DLLs, helper identity, or launch options.

## Follow-up titles

After GTA IV acceptance, add a separate title manifest and hardware validation for GTA V Legacy and Max Payne 3. Treat GTA V Enhanced and RDR2 as blocked on D3D12 validation. Keep title-specific audio, launch arguments, installer extraction, and account errors in per-title data where possible rather than adding global behavior.

## Playden implementation references

The plan follows Playden's publisher runtime at `src/runtime/publisher_{manifest,pack,runtime,stage}.cpp`, its publisher account and refresh code, and the Rockstar helper implementation. Relevant upstream Playden commits include `1939686b` (helper flow and publisher pack), `db4bec42` (x86 BCJ extraction), and `b6fc7ca6` (preserve a title's Social Club across updates). OrbisDesk must adapt those interfaces to its native Steam/Big Picture host rather than copy Playden's homebrew UI wholesale.
