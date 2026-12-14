#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Build the hardware shell32.dll with Windows-style Run dialog command parsing.

The pinned shell32 Run dialog passed its entire edit-box text as ShellExecuteExW.lpFile.
This overlay separates a resolved executable and its arguments before calling ShellExecuteExW.
Only dialogs.c is recompiled; the remaining objects and imports come from the pinned Wine build.
Output: out/shell32-hw/shell32.dll and manifest.json.
"""
import hashlib
import json
import pathlib
import shutil
import struct
import subprocess

ROOT = pathlib.Path(__file__).resolve().parents[1]
SOURCE = ROOT / '.deps/wine/source'
BUILD = ROOT / '.deps/wine/runtime/build'
OVERLAY = ROOT / '.deps/wine/shell32-hw-overlay'
WORK = ROOT / 'build/shell32-hw'
OUT = ROOT / 'out/shell32-hw'
ARCH = 'x86_64-windows'
UNIT = 'dialogs'


def sha(path):
    return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()


commit = subprocess.check_output(['git', '-C', str(SOURCE), 'rev-parse', 'HEAD'], text=True).strip()
pinned = json.loads((ROOT / 'sources.lock.json').read_text())['sources']['wine']['commit']
if commit != pinned:
    raise SystemExit('Wine source is not the pinned revision')
if OVERLAY.exists():
    shutil.rmtree(OVERLAY)
shutil.copytree(SOURCE / 'dlls/shell32', OVERLAY)
for folder in (WORK, OUT):
    folder.mkdir(parents=True, exist_ok=True)


def revise(old, new, why):
    target = OVERLAY / 'dialogs.c'
    text = target.read_text()
    if text.count(old) != 1:
        raise SystemExit('Unexpected context in dialogs.c: ' + old[:80])
    target.write_text(text.replace(old, new))
    return {'path': 'dlls/shell32/dialogs.c', 'why': why}


revisions = []
revisions.append(revise('''/* Dialog procedure for RunFileDlg */
static INT_PTR CALLBACK RunDlgProc (HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {''', r'''/* The Run dialog accepts a command line, unlike ShellExecuteExW's separate lpFile and lpParameters. */
static BOOL RunDlg_IsFile(const WCHAR *path)
{
    DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL RunDlg_ResolveCommand(const WCHAR *command, WCHAR *image, DWORD image_size,
                                  const WCHAR **parameters)
{
    const WCHAR *start = command, *p, *end, *tail;
    WCHAR candidate[MAX_PATH];
    DWORD length;
    BOOL found = FALSE;

    *parameters = NULL;
    while (*start == ' ' || *start == '\t') start++;
    if (!*start) return FALSE;

    /* A quoted first token is unambiguous; resolve it, then leave the remaining text as arguments. */
    if (*start == '"')
    {
        end = wcschr(start + 1, '"');
        if (!end || end == start + 1 || (length = end - start - 1) >= ARRAY_SIZE(candidate)) return FALSE;
        memcpy(candidate, start + 1, length * sizeof(WCHAR));
        candidate[length] = 0;
        if (RunDlg_IsFile(candidate)) lstrcpynW(image, candidate, image_size);
        else if (!(length = SearchPathW(NULL, candidate, L".exe", image_size, image, NULL)) || length >= image_size)
            return FALSE;
        tail = end + 1;
        while (*tail == ' ' || *tail == '\t') tail++;
        *parameters = *tail ? tail : NULL;
        return TRUE;
    }

    /* Preserve a command that is itself a file, including a path containing spaces. */
    if (RunDlg_IsFile(start))
    {
        if ((DWORD)lstrlenW(start) >= image_size) return FALSE;
        lstrcpynW(image, start, image_size);
        return TRUE;
    }

    /* Unquoted paths may contain spaces. Keep the longest prefix that is an existing file. */
    for (p = start; ; p++)
    {
        if (*p != ' ' && *p != '\t' && *p) continue;
        end = p;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
        length = end - start;
        if (length && length < ARRAY_SIZE(candidate))
        {
            memcpy(candidate, start, length * sizeof(WCHAR));
            candidate[length] = 0;
            if (RunDlg_IsFile(candidate))
            {
                lstrcpynW(image, candidate, image_size);
                tail = p;
                while (*tail == ' ' || *tail == '\t') tail++;
                *parameters = *tail ? tail : NULL;
                found = TRUE;
            }
        }
        if (!*p) break;
    }
    if (found) return TRUE;

    /* A bare program name is searched through the normal Windows search path, adding .exe. */
    end = start;
    while (*end && *end != ' ' && *end != '\t') end++;
    length = end - start;
    if (!length || length >= ARRAY_SIZE(candidate)) return FALSE;
    memcpy(candidate, start, length * sizeof(WCHAR));
    candidate[length] = 0;
    if (!(length = SearchPathW(NULL, candidate, L".exe", image_size, image, NULL)) || length >= image_size)
        return FALSE;
    tail = end;
    while (*tail == ' ' || *tail == '\t') tail++;
    *parameters = *tail ? tail : NULL;
    return TRUE;
}

/* Dialog procedure for RunFileDlg */
static INT_PTR CALLBACK RunDlgProc (HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {''','''Resolve the Run dialog's command line into an executable and argument string before ShellExecuteExW.'''))

revisions.append(revise('''                        WCHAR *psz, *parent=NULL ;
                        SHELLEXECUTEINFOW sei ;''', r'''                        WCHAR *psz, *parent=NULL ;
                        WCHAR image[MAX_PATH];
                        const WCHAR *parameters = NULL;
                        BOOL resolved;
                        SHELLEXECUTEINFOW sei ;''', '''Run dialog holds resolved executable and parameters.'''))
revisions.append(revise('''                        sei.hwnd = hwnd;
                        sei.nShow = SW_SHOWNORMAL;
                        sei.lpFile = psz;

                        if (prfdp->lpstrDirectory)
                            sei.lpDirectory = prfdp->lpstrDirectory;
                        else
                            sei.lpDirectory = parent = RunDlg_GetParentDir(sei.lpFile);''', r'''                        sei.hwnd = hwnd;
                        sei.nShow = SW_SHOWNORMAL;
                        resolved = RunDlg_ResolveCommand(psz, image, ARRAY_SIZE(image), &parameters);
                        sei.lpFile = resolved ? image : psz;
                        sei.lpParameters = resolved ? parameters : NULL;

                        if (prfdp->lpstrDirectory)
                            sei.lpDirectory = prfdp->lpstrDirectory;
                        else
                            sei.lpDirectory = parent = RunDlg_GetParentDir(sei.lpFile);''', '''Run dialog invokes the parsed image with its arguments; unresolved shell targets retain the old ShellExecute behavior.'''))

# make -n provides the exact compiler and link commands of the pinned Wine build.
dry = subprocess.run(['make', '-n', f'-W../../source/dlls/shell32/{UNIT}.c',
                      f'dlls/shell32/{ARCH}/shell32.dll'], cwd=BUILD,
                     capture_output=True, text=True, check=True).stdout.replace('\\\n', ' ')
commands = []
for line in dry.splitlines():
    if 'dlls/shell32/' not in line:
        continue
    line = line.replace(f'../../source/dlls/shell32/{UNIT}.c', str(OVERLAY / f'{UNIT}.c'))
    for name in (f'{UNIT}.o', 'shell32.dll'):
        line = line.replace(f'dlls/shell32/{ARCH}/{name}', str(WORK / name))
    commands.append(line)
if not any(str(OVERLAY / f'{UNIT}.c') in command for command in commands) or not any(
        str(WORK / 'shell32.dll') in command for command in commands):
    raise SystemExit('make -n did not give the shell32 commands:\n' + dry[-2000:])
for command in commands:
    run = subprocess.run(command, shell=True, cwd=BUILD, capture_output=True, text=True)
    if run.returncode:
        raise SystemExit(command[:300] + '\n' + run.stdout + run.stderr)
    if 'warning' in run.stderr:
        print(run.stderr)

built = WORK / 'shell32.dll'
data = built.read_bytes()
pe = struct.unpack_from('<I', data, 0x3c)[0]
if data[:2] != b'MZ' or data[pe:pe + 4] != b'PE\0\0' or struct.unpack_from('<H', data, pe + 4)[0] != 0x8664:
    raise SystemExit('built shell32 is not a PE64 AMD64 DLL')
target = OUT / 'shell32.dll'
shutil.copyfile(built, target)
manifest = {'schema_version': 1, 'wine_commit': commit, 'arch': ARCH,
            'shell32': {'path': target.name, 'sha256': sha(target), 'bytes': len(data)},
            'revisions': revisions, 'commands': commands,
            'overlay_sha256': {f'{UNIT}.c': sha(OVERLAY / f'{UNIT}.c')},
            'builder_sha256': sha(pathlib.Path(__file__))}
(OUT / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
print(json.dumps({'shell32': str(target.relative_to(ROOT)), 'sha256': manifest['shell32']['sha256'],
                  'revisions': len(revisions)}))
