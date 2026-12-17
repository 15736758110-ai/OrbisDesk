#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Decide whether a pull request needs the platform matrix, and the Steam client host tests.

The matrix builds the diagnostic ELF (tools/build.py), the own Windows fixtures and the emulator, then runs
the platform-v1 cases. Files that none of those read cannot change its result. A PR whose every changed file
is in OUTSIDE_MATRIX skips the matrix. Any other file, an empty diff, or a git failure runs it.

The Steam job builds the Big Picture client's launch modes and the Valve-client host handshake on the host
(tests/test_steamstub_launch_mode_host.py, tests/test_steam_valve_host_host.py, tests/test_orbis_stat_fix_host.py).
It runs when a file in STEAM_INPUTS changed, or the change list is unknown.
"""
import argparse
import fnmatch
import os
import subprocess
import sys

# Keep this list to files the matrix provably does not read. When in doubt, leave a path out: it then runs.
OUTSIDE_MATRIX = (
    # public documentation and license texts
    'docs/*', '*.md', 'LICENSES/*',
    # the hardware launcher, its runtime installer and its manage menu (product package only)
    'native/hw_install.h', 'native/hw_manage.h', 'native/wine_hardware.c',
    # console delivery and evidence collection
    'tools/upload-hardware.py', 'tools/fetch-hardware.py', 'tools/watch-hardware-run.py',
    'tools/console_state.py', 'tools/ask-server.js',
    # product package builders
    'tools/build-wine-hardware.py', 'tools/build-pop-wine-child.py',
    # the compatibility site: reports, page, its tools, test, issue form and workflows (docs/COMPATIBILITY_REPORTS.md)
    'compat/*', 'site/*', 'tools/compat_report.py', 'tools/build-compat-site.py', 'tests/test_compat_report.py',
    'tools/compat_covers.py', 'tests/test_compat_covers.py',
    '.github/ISSUE_TEMPLATE/compat-report.yml', '.github/ISSUE_TEMPLATE/compat-report-console.yml',
    '.github/workflows/compat-*.yml',
)

# What the Steam host tests read, and what decides how they run. When in doubt, add a path: it then runs.
STEAM_INPUTS = (
    'native/steam/*', 'native/epic/*', 'tests/test_steam*', 'tests/test_epic*', 'tests/epic_*',
    'tests/test_orbis_stat_fix_host.py', 'tools/build-steam-hosted.py',
    'dependencies.lock.json',
    '.github/workflows/ci-pr.yml', 'tools/ci/pr_scope.py', 'tools/ci/install-steam-tests.sh',
)


def needs_steam(paths):
    paths = [p.strip() for p in paths if p.strip()]
    if not paths:
        return True, 'no changed files listed'
    inside = [p for p in paths if any(fnmatch.fnmatchcase(p, pattern) for pattern in STEAM_INPUTS)]
    if inside:
        return True, 'Steam client inputs changed: ' + ', '.join(inside[:5]) + (' ...' if len(inside) > 5 else '')
    return False, 'no Steam client input changed'


def needs_matrix(paths):
    paths = [p.strip() for p in paths if p.strip()]
    if not paths:
        return True, 'no changed files listed'
    inside = [p for p in paths if not any(fnmatch.fnmatchcase(p, pattern) for pattern in OUTSIDE_MATRIX)]
    if inside:
        return True, 'matrix inputs changed: ' + ', '.join(inside[:5]) + (' ...' if len(inside) > 5 else '')
    return False, 'only files outside the matrix changed (%d)' % len(paths)


def changed_paths(base, head):
    out = subprocess.check_output(['git', 'diff', '--name-only', '--no-renames', base, head], text=True)
    return out.splitlines()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--base', default='HEAD^1')
    parser.add_argument('--head', default='HEAD')
    args = parser.parse_args()
    try:
        paths = changed_paths(args.base, args.head)
        needed, why = needs_matrix(paths)
        steam, steam_why = needs_steam(paths)
    except (subprocess.CalledProcessError, OSError) as error:
        paths, needed, why = [], True, 'cannot list changes (%s)' % error
        steam, steam_why = True, why
    for path in paths:
        print(path)
    print(('matrix needed: ' if needed else 'matrix skipped: ') + why)
    print(('steam tests needed: ' if steam else 'steam tests skipped: ') + steam_why)
    output = os.environ.get('GITHUB_OUTPUT')
    if output:
        with open(output, 'a') as stream:
            stream.write('matrix=%s\n' % ('true' if needed else 'false'))
            stream.write('steam=%s\n' % ('true' if steam else 'false'))
    return 0


if __name__ == '__main__':
    sys.exit(main())
