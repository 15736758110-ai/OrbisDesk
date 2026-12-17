#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""06.92 file parking (docs/FILE_PARKING.md): static checks of the vendored prospero-win patches and, when this
checkout has it, the prepared console overlay (.deps/wine/ps4-overlay, tools/prepare-wine-boot.py).

Without the overlay: the protocol version that patch 1021 sets is the separate-process client's pin
(native/pop_wine_proto.h), release_fd_loan is appended last, and every ntdll hunk of 1021 that removes a close of a
descriptor from server_get_unix_fd puts server_put_unix_fd in its place.
With the overlay: no ntdll unit that calls server_get_unix_fd closes such a descriptor with close() any more, the
server's PS5_CACHED_FILES equals the client's cache budget (tools/wine_fd_pressure.py), the request table ends with
release_fd_loan, and the pin matches the overlay's SERVER_PROTOCOL_VERSION. Nothing here runs the parking code.
"""
import pathlib, re, sys

r = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(r / 'tools'))
import wine_fd_pressure

errors = []
def check(ok, message):
    if not ok: errors.append(message)

pin = int(re.search(r'#define\s+POP_SERVER_PROTOCOL_VERSION\s+(\d+)', (r / 'native/pop_wine_proto.h').read_text()).group(1))
budget = int(re.search(r'PW_FILE_FD_CACHE_LIMIT = (\d+)', ''.join(new for old, new in wine_fd_pressure.BUDGET_CHANGES)).group(1))

# the vendored patch
patch = (r / 'patches/wine/prospero/1021-server-ps5-park-files-opened-for-writing.patch').read_text()
version = re.search(r'^\+#define SERVER_PROTOCOL_VERSION (\d+)', patch, re.M)
check(version and int(version.group(1)) == pin, 'pop_wine_proto.h pins %d, prospero 1021 sets %s' % (pin, version and version.group(1)))
check(re.search(r'REQ_alpc_create_port,\n\+    REQ_release_fd_loan,\n     REQ_NB_REQUESTS', patch), 'release_fd_loan is not appended last in 1021')
files = re.split(r'^diff --git ', patch, flags=re.M)[1:]
converted = 0
for chunk in files:
    path = chunk.split()[0][2:]
    if not path.startswith('dlls/ntdll/unix/'): continue
    removed = len(re.findall(r'^-.*\bclose\( *\w+ *\);', chunk, re.M))
    added = len(re.findall(r'^\+.*\bserver_put_unix_fd\( *\w+ *\);', chunk, re.M))
    check(added >= removed, '%s: %d closes removed, %d server_put_unix_fd added' % (path, removed, added))
    converted += added
check(converted > 50, 'too few server_put_unix_fd conversions in 1021: %d' % converted)

# the prepared overlay, when present
overlay = r / '.deps/wine/ps4-overlay'
if not (overlay / 'server/fd.c').is_file() or 'ps5_lend_fd' not in (overlay / 'server/fd.c').read_text():
    print('SKIP overlay: no prepared parking overlay in this checkout (python3 tools/prepare-wine-boot.py)')
else:
    fd = (overlay / 'server/fd.c').read_text()
    cached = re.search(r'#define PS5_CACHED_FILES (\d+)', fd)
    check(cached and int(cached.group(1)) == budget, 'server PS5_CACHED_FILES %s, client budget %d' % (cached and cached.group(1), budget))
    check('struct stat st = {0};' in fd, 'ps5_reopen_file reads st uninitialised in PWPARK reopen_changed')
    header = (overlay / 'include/wine/server_protocol.h').read_text()
    version = int(re.search(r'#define SERVER_PROTOCOL_VERSION (\d+)', header).group(1))
    check(version == pin, 'overlay protocol %d, pop_wine_proto.h pins %d' % (version, pin))
    enum = header[header.index('enum request\n'):]
    check(re.search(r'REQ_release_fd_loan,\s*REQ_NB_REQUESTS', enum), 'release_fd_loan is not the last request')
    handlers = (overlay / 'server/request_handlers.h').read_text()
    check(re.search(r'\(req_handler\)req_release_fd_loan,\s*\};', handlers), 'req_release_fd_loan is not the last handler')
    # a descriptor from server_get_unix_fd that needs closing is closed through server_put_unix_fd
    units = 0
    for unit in sorted((overlay / 'dlls/ntdll/unix').glob('*.c')):
        text = unit.read_text()
        if 'server_get_unix_fd' not in text: continue
        units += 1
        for match in re.finditer(r'if \(\s*\*?(\w*needs_close)\s*\)\s*close\(', text):
            errors.append('%s: %s closed with close(), not server_put_unix_fd (line %d)' % (
                unit.name, match.group(1), text.count('\n', 0, match.start()) + 1))
    check(units >= 8, 'only %d ntdll units call server_get_unix_fd' % units)

if errors:
    print('FAIL:\n  ' + '\n  '.join(errors))
    sys.exit(1)
print('PASS: file parking patches (protocol %d pinned, %d ntdll closes through server_put_unix_fd), cache budget %d'
      % (pin, converted, budget))
