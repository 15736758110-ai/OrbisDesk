/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef PW_SHELL_OPEN_H
#define PW_SHELL_OPEN_H
#include <windows.h>
#define PW_SHELL_OPEN_TAG 0x50574f50u
#define PW_SHELL_OPEN_MESSAGE (WM_APP + 0x4b5)
struct pw_shell_open_request { WCHAR path[MAX_PATH]; WCHAR directory[MAX_PATH]; };
/* PoP D.4: a program a separate Windows process starts, to run here as a guest (docs/POP_SEPARATE_PROCESS.md).
 * The separate process writes PW_TITLE_LAUNCH_FILE (UTF-8: image, command line, directory and a token, one per
 * line); explorer's watcher posts it to the desktop window, which starts it with CreateProcessW and answers in
 * PW_TITLE_LAUNCH_REPLY_FILE: "<token> started <pid>" or "<token> failed <error>", then "<token> ended" when the
 * guest has ended. The separate process stays until then, as a launcher stays while its game runs: Prince of
 * Persia's POP.exe ends with status 300 unless the launcher's named shared memory (PrinceSM) is alive. */
#define PW_SHELL_LAUNCH_MESSAGE (WM_APP + 0x4b6)
#define PW_TITLE_LAUNCH_FILE L"Z:\\orbisdesk\\process-p014\\title-launch"
#define PW_TITLE_LAUNCH_REPLY_FILE L"Z:\\orbisdesk\\process-p014\\title-launch-reply"
/* An optional fifth line: variables the program gets in its environment, NAME=VALUE separated by tabs (2026-12-04:
 * the title's Steam client starts a Valve Steam (Online) game with SteamAppId and SteamGameId, as Steam does on a PC;
 * without them Silksong's steam_api asked Steam to start it again and quit). Guests share the title process's
 * environment, so the starter sets them before its CreateProcessW and puts the previous values back when that program
 * has ended (05.67: restored right after CreateProcessW, the game read none). */
#define PW_LAUNCH_ENV_CHARS 256
#define PW_LAUNCH_ENV_MAX 4
struct pw_launch_env_saved { int count; WCHAR name[PW_LAUNCH_ENV_MAX][64]; WCHAR value[PW_LAUNCH_ENV_MAX][128]; BOOL had[PW_LAUNCH_ENV_MAX]; };
static inline void pw_launch_env_set(const WCHAR *vars, struct pw_launch_env_saved *saved)
{
    const WCHAR *at = vars;
    saved->count = 0;
    while (at && *at && saved->count < PW_LAUNCH_ENV_MAX)
    {
        const WCHAR *end = at, *equals = NULL;
        WCHAR value[128];
        int n = saved->count, len;
        while (*end && *end != '\t') { if (*end == '=' && !equals) equals = end; ++end; }
        if (equals && equals > at && equals - at < 64 && end - equals - 1 < 128)
        {
            memcpy(saved->name[n], at, (equals - at) * sizeof(WCHAR));
            saved->name[n][equals - at] = 0;
            len = (int)(end - equals - 1);
            memcpy(value, equals + 1, len * sizeof(WCHAR));
            value[len] = 0;
            saved->value[n][0] = 0;
            saved->had[n] = GetEnvironmentVariableW(saved->name[n], saved->value[n], 128) - 1 < 127;
            if (SetEnvironmentVariableW(saved->name[n], value)) saved->count++;
        }
        at = *end ? end + 1 : end;
    }
}
static inline void pw_launch_env_restore(const struct pw_launch_env_saved *saved)
{
    int n;
    for (n = saved->count - 1; n >= 0; --n)
        SetEnvironmentVariableW(saved->name[n], saved->had[n] ? saved->value[n] : NULL);
}
/* An optional sixth line, "play": the user started this program with Play (Steam Big Picture, a shortcut or a tile
 * through it), which already is the confirmation that a program that must run on its own (a relaunch) asks for.
 * kernelbase's relaunch dialog would sit behind Big Picture's window, where nobody can answer it (MDK, run-0126).
 * The starter names its own thread in PW_PLAY_CONFIRMED_VAR around its CreateProcessW: kernelbase skips the dialog
 * only for the thread named there, and clears it, so another guest's CreateProcess at the same time still asks. */
#define PW_PLAY_CONFIRMED_VAR L"PW_PS4_PLAY_CONFIRMED_THREAD"
static inline void pw_play_confirmed_set(BOOL play)
{
    WCHAR digits[12], text[12];
    DWORD id = GetCurrentThreadId();
    int n = 0, k = 0;
    if (!play) { SetEnvironmentVariableW(PW_PLAY_CONFIRMED_VAR, NULL); return; }
    do { digits[n++] = (WCHAR)('0' + id % 10); id /= 10; } while (id && n < 11);
    while (n) text[k++] = digits[--n];
    text[k] = 0;
    SetEnvironmentVariableW(PW_PLAY_CONFIRMED_VAR, text);
}
struct pw_shell_launch_request { WCHAR image[MAX_PATH]; WCHAR command[1024]; WCHAR directory[MAX_PATH]; DWORD token;
                                 WCHAR environment[PW_LAUNCH_ENV_CHARS]; BOOL play; };
/* An Epic game's one-time sign-in code (-AUTH_PASSWORD=<code>, native/epic/epic_launch.h) as <hidden> in a copy
 * of a command line, for a log line (kernelbase's ps4_log_cmdline does the same, tools/build-guest-hw.py) */
static inline const WCHAR *pw_log_command(const WCHAR *cmd, WCHAR *out, size_t size)
{
    static const WCHAR secret[] = L"-AUTH_PASSWORD=", hidden[] = L"<hidden>";
    size_t n = 0, k;
    const WCHAR *at = cmd;
    if (!cmd || !out || size < 2) return cmd;
    while (*at && n + 1 < size)
    {
        for (k = 0; secret[k] && at[k] == secret[k]; ++k);
        if (!secret[k])
        {
            for (k = 0; secret[k] && n + 1 < size; ++k) out[n++] = secret[k];
            for (k = 0; hidden[k] && n + 1 < size; ++k) out[n++] = hidden[k];
            at += sizeof(secret) / sizeof(secret[0]) - 1;
            while (*at && *at != ' ' && *at != '\t' && *at != '"') ++at;
            continue;
        }
        out[n++] = *at++;
    }
    out[n] = 0;
    return out;
}
#endif
