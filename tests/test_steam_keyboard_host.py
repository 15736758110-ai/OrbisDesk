#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile and exercise the Big Picture keyboard path with the real Steam UI input code."""
from pathlib import Path
import os
import subprocess

root = Path(__file__).resolve().parents[1]
build = Path(os.environ.get("STEAM_KEYBOARD_TEST_DIR") or os.environ["RUNNER_TEMP"])
build.mkdir(parents=True, exist_ok=True)
binary = build / "steam-keyboard-host"
(build / "qrcodegen.h").write_text(r'''#include <stdbool.h>
#include <stdint.h>
enum qrcodegen_Ecc { qrcodegen_Ecc_MEDIUM };
enum { qrcodegen_BUFFER_LEN_MAX = 1024, qrcodegen_VERSION_MIN = 1, qrcodegen_VERSION_MAX = 40,
       qrcodegen_Mask_AUTO = -1 };
bool qrcodegen_encodeText(const char *, uint8_t *, uint8_t *, enum qrcodegen_Ecc, int, int, int, bool);
int qrcodegen_getSize(const uint8_t *);
bool qrcodegen_getModule(const uint8_t *, int, int);
''')
subprocess.run(
    [
        "clang-19",
        "-std=gnu11",
        "-DSTEAM_HOST",
        "-ffunction-sections",
        "-fdata-sections",
        "-Wl,--gc-sections",
        "-I",
        str(build),
        "-I",
        str(root / "native/steam"),
        str(root / "native/steam/steam_ui.c"),
        str(root / "tests/steam_keyboard_host.c"),
        "-pthread",
        "-o",
        str(binary),
    ],
    check=True,
)
subprocess.run([str(binary)], check=True, timeout=10)
