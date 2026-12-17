# Per-game CPU identity profiles

[English](CPU-IDENTITY-PROFILES.md) | [Español](CPU-IDENTITY-PROFILES-es.md)

The L3+R3 overlay's **System → Game CPU** setting selects a CPUID identity for the current 32-bit executable. The choice is saved per executable in `C:\orbis\overlay.ini` and takes effect the next time that executable starts. **Auto** reports the host identity.

Profiles are read from `C:\orbis\cpu-profiles.txt`. Add one row per profile, using this format:

```text
id|label|vendor|signature|brand
```

- `id`: letters, digits, `_` or `-`; used in `overlay.ini`.
- `label`: at most 24 printable characters; shown as the selected value.
- `vendor`: exactly 12 printable characters, such as `AuthenticAMD` or `GenuineIntel`.
- `signature`: exactly 8 hexadecimal digits for CPUID leaf 1 EAX.
- `brand`: up to 47 printable characters for CPUID brand leaves `0x80000002` through `0x80000004`.

The shipped profiles are AMD Athlon XP 3200+, Athlon 64 3200+, and Athlon 64 X2 4200+. The profile changes the vendor, processor signature, and brand string. CPUID feature bits remain those supported by the host and filtered by the translator, so this presents a compatibility identity rather than emulating an older CPU's instruction set or performance.

Both CPU backends use the selected identity. The translator applies it in its CPUID emulator after the existing unsupported-feature mask. Native WoW64, as each PE32 image is loaded, follows its code from the entry point, the exports and the TLS callbacks (and, with an extra check, from function pointers stored in its data sections), and replaces in memory each CPUID instruction it reaches with a same-size trap; the signal handler supplies the selected CPUID result. It never sweeps bytes: a `0F A2` that is part of data (jump tables, constants) is left alone. A CPUID not reached this way sees the real CPU. Game files on disk are not modified. The selector is available only for 32-bit programs.

There is one identity at a time: each 32-bit EXE sets it when it starts, one in **Auto** too, which goes back to the real CPU. If two 32-bit games run at once on the desktop, the one started last decides (games usually read the CPU only at start). A game that checks its own code (some DRM of the time, such as SecuROM or SafeDisc) can notice the changed byte with native WoW64; for that game, use **Auto** or the translator.
