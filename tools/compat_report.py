#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Compatibility reports: parse a GitHub issue form, validate, and keep personal data out.

Two forms share their labels: compat-report.yml (typed by hand, dropdowns) and compat-report-console.yml (opened
by OrbisDesk's QR code with every field filled in, as text). Text answers take the dropdowns' words or the stored ones.

Standard library only. Used by the compat-validate/compat-ingest workflows and by tools/build-compat-site.py.

  compat_report.py parse --event "$GITHUB_EVENT_PATH" --out report.json --comment comment.md
      Exit 0 and write the report when the issue is valid; exit 1 and write the problems as Markdown otherwise.
  compat_report.py check compat/reports/<slug>/<issue>.json ...
      Validate stored reports (exit 1 on the first invalid file set).

Allowed values mirror the code: execution modes (platform/ps4/pw_execution_mode.h), Steam launch modes
(native/steam/steam_bigpicture.inc.cpp, kModeNames), overlay keys and values (native/hw_overlay.c, docs/OVERLAY_MENU.md).
"""
import argparse
import json
import re
import sys
from pathlib import Path

SCHEMA_VERSION = 1

STATUS = ('works', 'playable-issues', 'menus-only', 'does-not-start')
GOOD_STATUS = ('works', 'playable-issues')
SOURCES = ('steam', 'gog', 'epic', 'retail-disc', 'other')
BITS = ('32', '64', 'dos', 'unknown')
MODELS = ('ps4', 'ps4-slim', 'ps4-pro')
EXECUTION_MODES = ('auto', 'guest', 'separate', 'exclusive', 'translator')
STEAM_MODES = ('direct', 'api', 'coldclient', 'compat', 'online')
DLL_ORDERS = ('native', 'builtin', 'native,builtin', 'builtin,native', 'disabled')
RENDERERS = ('default', 'dxvk-vulkan', 'dxvk-gl', 'wined3d-vulkan', 'wined3d-gl')
FPS_LIMITS = ('30', 'off', '60', 'auto')
CONTROLLERS = ('generic', 'x360', 'xone', 'dualsense')
CURSORS = ('game', 'always', 'hidden')
KEY_MAPPINGS = ('none', 'default', 'custom')
TOGGLES = ('frame_gen', 'stretch', 'swap_sticks', 'swap_buttons', 'right_stick_mouse')
SEED_HIVES = ('HKCU', 'HKLM', 'HKCU32', 'HKLM32')

VERSION_RE = re.compile(r'^\d{2}\.\d{2}$')
RELEASE_RE = re.compile(r'^[A-Z][A-Z0-9-]{0,15}$')
FIRMWARE_RE = re.compile(r'^\d{1,2}\.\d{2}$')
EXE_RE = re.compile(r'^[A-Za-z0-9 _.()+-]{1,60}\.exe$', re.IGNORECASE)
DLL_RE = re.compile(r'^[a-z0-9_.-]{1,32}$')
LAUNCH_EXE_RE = re.compile(r'^[A-Za-z0-9 _.()+\\/-]{1,120}\.exe$', re.IGNORECASE)
SEED_NAME_RE = re.compile(r'^[A-Za-z0-9 _.()+-]{1,64}$')
SEED_KEY_RE = re.compile(r'^[A-Za-z0-9 _.()+\\-]{1,200}$')
YOUTUBE_ID = r'([A-Za-z0-9_-]{11})'
YOUTUBE_IN = re.compile(r'^(?:https?://)?(?:www\.|m\.)?(?:youtube\.com/(?:watch\?(?:[^#\s]*&)?v=|shorts/|live/|embed/)|youtu\.be/)'
                        + YOUTUBE_ID + r'(?:[?&#/][^\s]*)?$')
YOUTUBE_STORED = re.compile(r'^https://www\.youtube\.com/watch\?v=' + YOUTUBE_ID + '$')
MAX_GAME = 80
MAX_COMMENT = 500

# Issue form labels (.github/ISSUE_TEMPLATE/compat-report.yml) -> field ids. Keep both files in step.
LABELS = {
    'Game': 'game',
    'Executable': 'exe',
    'Steam app id': 'steam_app_id',
    'Where the game comes from': 'source',
    'Status': 'status',
    'OrbisDesk version': 'orbisdesk_version',
    'OrbisDesk release': 'orbisdesk_release',
    'Console model': 'console_model',
    'Console firmware': 'firmware',
    'Architecture': 'bits',
    'Execution mode': 'execution_mode',
    'Steam launch mode': 'steam_launch_mode',
    'Steam launch executable': 'steam_launch_exe',
    'DLL overrides': 'dll_overrides',
    'Renderer': 'renderer',
    'FPS limit': 'fps_limit',
    'Overlay toggles': 'toggles',
    'Controller': 'controller',
    'Controller layout Steam app id': 'steam_layout_app',
    'Cursor': 'cursor',
    'Key mapping': 'key_mapping',
    'Registry seed entries': 'registry_seed',
    'OrbisDesk settings snippet': 'snippet',
    'Comment': 'comment',
    'Gameplay video': 'video',
    'Privacy': 'privacy',
}

# Dropdown option text (or the console form's text) -> stored value: the longest prefix, ignoring case and with '-'
# read as a space, so the stored words themselves ('retail-disc', 'ps4-pro', 'does-not-start') are taken too. The
# other dropdowns start with their stored word, so the first word decides.
DROPDOWN_WORDS = {
    'source': {'Steam': 'steam', 'GOG': 'gog', 'Epic': 'epic', 'Retail': 'retail-disc', 'Other': 'other'},
    'status': {'Works': 'works', 'Playable': 'playable-issues', 'Menus': 'menus-only', "Doesn't": 'does-not-start',
               'Does': 'does-not-start'},
    'console_model': {'PS4 Pro': 'ps4-pro', 'PS4 Slim': 'ps4-slim', 'PS4': 'ps4'},
    'bits': {'32-bit': '32', '64-bit': '64', '32': '32', '64': '64', 'DOS': 'dos', 'Unknown': 'unknown'},
}
TOGGLE_LABELS = {
    'Frame generation': 'frame_gen', 'Stretch': 'stretch', 'Swap sticks': 'swap_sticks',
    'Swap A/B and X/Y': 'swap_buttons', 'Right stick mouse': 'right_stick_mouse',
}
# the console form's toggles: a list of these words (or the labels), or "none"
TOGGLE_WORDS = {**{name: name for name in TOGGLES}, **{label.lower(): name for label, name in TOGGLE_LABELS.items()}}
NO_RESPONSE = '_No response_'

# Snippet written by OrbisDesk's future SHARE SETTINGS action: "odc1;key=value;..."; dll=name:order|name:order.
SNIPPET_KEYS = {
    'exe': 'exe', 'bits': 'bits', 'mode': 'execution_mode', 'steam': 'steam_launch_mode', 'app': 'steam_app_id',
    'dll': 'dll_overrides', 'render': 'renderer', 'fps': 'fps_limit', 'fg': 'frame_gen', 'stretch': 'stretch',
    'swapsticks': 'swap_sticks', 'swapbuttons': 'swap_buttons', 'rsmouse': 'right_stick_mouse', 'pad': 'controller',
    'cursor': 'cursor', 'keys': 'key_mapping', 'ver': 'orbisdesk_version', 'rel': 'orbisdesk_release',
    'lapp': 'steam_layout_app',
}

# Personal data and secrets. A match rejects the report and names the field, never the matched text.
PRIVATE = (
    ('an email address', re.compile(r'[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}')),
    ('an IP address', re.compile(r'\b(?:\d{1,3}\.){3}\d{1,3}\b')),
    ('an IPv6 address', re.compile(r'\b(?:[0-9A-Fa-f]{1,4}:){4,7}[0-9A-Fa-f]{1,4}\b')),
    ('a MAC address', re.compile(r'\b(?:[0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}\b')),
    ('a Steam account id', re.compile(r'\b7656119\d{10}\b')),
    ('a user folder path', re.compile(r'(?i)(?:\\users\\|/users/|/home/|documents and settings)')),
    ('something that looks like a product key', re.compile(r'\b[A-Z0-9]{4,6}(?:-[A-Z0-9]{4,6}){2,}\b', re.IGNORECASE)),
    ('a long code that looks like a key or token', re.compile(r'\b(?=[A-Za-z0-9]{16,}\b)(?=(?:[A-Za-z]*\d){4})(?=(?:\d*[A-Za-z]){4})[A-Za-z0-9]+\b')),
    ('a console or account id', re.compile(r'(?i)\b(?:psn|console ?id|idps|psid|account ?id|steam ?id)\b')),
)


class Invalid(Exception):
    pass


def version_key(text):
    major, minor = text.split('.')
    return int(major), int(minor)


def parse_issue_body(body):
    """GitHub renders an issue form as '### <label>' sections. Returns {field id: raw text}."""
    fields, label, lines = {}, None, []

    def flush():
        if label in LABELS:
            value = '\n'.join(lines).strip()
            fence = re.match(r'^```[A-Za-z]*\n(.*?)\n?```$', value, re.DOTALL)  # textareas with `render:`
            if fence:
                value = fence[1].strip()
            fields[LABELS[label]] = '' if value == NO_RESPONSE else value

    for line in (body or '').replace('\r\n', '\n').split('\n'):
        heading = re.match(r'^###\s+(.+?)\s*$', line)
        if heading:
            flush()
            label, lines = heading[1], []
        elif label is not None:
            lines.append(line)
    flush()
    return fields


def dropdown(field, text):
    text = text.strip()
    if not text:
        return ''
    words = DROPDOWN_WORDS.get(field)
    if words:
        plain = text.replace('-', ' ').lower()
        for prefix in sorted(words, key=len, reverse=True):
            if plain.startswith(prefix.replace('-', ' ').lower()):
                return words[prefix]
        return text.lower()
    return text.split()[0].lower()


def parse_toggles(text):
    """The checkboxes' '- [x] Label' lines, or the console form's list of words; {name: bool}."""
    toggles = {name: False for name in TOGGLES}
    if re.search(r'^- \[[ xX]\]', text, re.MULTILINE):
        for line in text.splitlines():
            checked = re.match(r'^- \[[xX]\]\s+(.+?)\s*$', line)
            if checked and checked[1] in TOGGLE_LABELS:
                toggles[TOGGLE_LABELS[checked[1]]] = True
        return toggles
    for item in re.split(r'[,;\n]+', text):
        word = item.strip().lower()
        if word in ('', 'none', '-'):
            continue
        if word not in TOGGLE_WORDS:
            raise Invalid('Overlay toggles: write the ones that are on, from %s, or `none`.'
                          % ', '.join('`%s`' % name for name in TOGGLES))
        toggles[TOGGLE_WORDS[word]] = True
    return toggles


def parse_snippet(text):
    text = text.strip().strip('`').strip()
    if not text:
        return {}
    parts = text.split(';')
    if parts[0] != 'odc1':
        raise Invalid('OrbisDesk settings snippet: unknown format (expected it to start with `odc1;`).')
    out = {}
    for part in parts[1:]:
        if not part:
            continue
        key, sep, value = part.partition('=')
        if not sep or key not in SNIPPET_KEYS:
            raise Invalid('OrbisDesk settings snippet: unknown entry `%s`.' % key[:20])
        field = SNIPPET_KEYS[key]
        if field == 'dll_overrides':
            value = '\n'.join(item.replace(':', '=', 1) for item in value.split('|') if item)
        elif field in TOGGLES:
            value = {'1': True, 'on': True, '0': False, 'off': False}.get(value, value)
        out[field] = value
    return out


def parse_dll_overrides(text):
    result = {}
    for line in text.splitlines():
        line = line.strip().strip('`')
        if not line:
            continue
        name, sep, order = line.partition('=')
        name, order = name.strip().lower(), order.strip().replace(' ', '').lower()
        if name.endswith('.dll'):
            name = name[:-4]
        if order == '':
            order = 'disabled'
        if not sep or not DLL_RE.match(name) or order not in DLL_ORDERS:
            raise Invalid('DLL overrides: write one per line as `dll=order`, with order one of %s.'
                          % ', '.join('`%s`' % o for o in DLL_ORDERS))
        result[name] = order
    if len(result) > 16:
        raise Invalid('DLL overrides: at most 16.')
    return result


def parse_registry_seed(text):
    entries = []
    for line in text.splitlines():
        line = line.strip().strip('`')
        if not line:
            continue
        match = re.match(r'^\[?([A-Z0-9]+)\\([^\]"]+?)\]?\s+"([^"]+)"$', line)
        if not match:
            raise Invalid('Registry seed entries: write the section and the value name only, as '
                          '`HKCU\\Software\\Vendor\\Game "Value name"`. Never include the value.')
        hive, key, name = match[1], match[2].strip(), match[3]
        if hive not in SEED_HIVES or not SEED_KEY_RE.match(key) or not SEED_NAME_RE.match(name):
            raise Invalid('Registry seed entries: the hive must be one of %s.' % ', '.join(SEED_HIVES))
        entries.append({'section': hive + '\\' + key, 'name': name})
    if len(entries) > 16:
        raise Invalid('Registry seed entries: at most 16.')
    return entries


def privacy_problems(fields):
    problems = []
    for field, value in fields.items():
        if not isinstance(value, str) or field in ('dll_overrides', 'privacy', 'toggles', 'video'):
            continue
        for what, pattern in PRIVATE:
            if pattern.search(value):
                problems.append('%s seems to contain %s. Remove it; reports are public.' % (field_label(field), what))
                break
    return problems


def field_label(field):
    for label, ident in LABELS.items():
        if ident == field:
            return label
    return field


def build_report(fields, issue_number, created_at):
    """Turn parsed issue fields into a stored report. Raises Invalid with every problem found."""
    problems = privacy_problems(fields)
    snippet = {}
    try:
        snippet = parse_snippet(fields.get('snippet', ''))
    except Invalid as error:
        problems.append(str(error))
    merged = dict(fields)
    for key in ('source', 'status', 'console_model', 'bits', 'execution_mode', 'steam_launch_mode', 'renderer',
                'fps_limit', 'controller', 'cursor', 'key_mapping'):
        merged[key] = dropdown(key, merged.get(key, ''))
    try:
        toggles = parse_toggles(merged.get('toggles', ''))
    except Invalid as error:
        problems.append(str(error))
        toggles = {name: False for name in TOGGLES}
    for key, value in snippet.items():
        if key in TOGGLES:
            toggles[key] = value
        else:
            merged[key] = value
    if 'not a steam' in merged.get('steam_launch_mode', '') or merged.get('steam_launch_mode') == 'not':
        merged['steam_launch_mode'] = ''
    report = {'schema': SCHEMA_VERSION}

    def need(key, allowed=None, pattern=None, label=None, optional=False):
        value = str(merged.get(key, '') or '').strip()
        name = label or field_label(key)
        if not value:
            if not optional:
                problems.append('%s is required.' % name)
            return None
        if allowed and value not in allowed:
            problems.append('%s must be one of %s.' % (name, ', '.join('`%s`' % a for a in allowed)))
            return None
        if pattern and not pattern.match(value):
            problems.append('%s has an unexpected format.' % name)
            return None
        return value

    game = need('game')
    if game and (len(game) > MAX_GAME or '\n' in game):
        problems.append('Game: one line, at most %d characters.' % MAX_GAME)
    report['game'] = game
    exe = need('exe', pattern=EXE_RE)
    if exe and ('\\' in exe or '/' in exe):
        problems.append('Executable: the file name only, without a folder.')
    report['exe'] = exe.lower() if exe else exe
    app = need('steam_app_id', pattern=re.compile(r'^\d{1,10}$'), optional=True)
    if app:
        report['steam_app_id'] = int(app)
    report['source'] = need('source', SOURCES)
    report['bits'] = need('bits', BITS)
    report['status'] = need('status', STATUS)
    report['orbisdesk'] = {'version': need('orbisdesk_version', pattern=VERSION_RE)}
    release = need('orbisdesk_release', pattern=RELEASE_RE, optional=True)
    if release:
        report['orbisdesk']['release'] = release
    report['console'] = {'model': need('console_model', MODELS), 'firmware': need('firmware', pattern=FIRMWARE_RE)}
    report['execution_mode'] = need('execution_mode', EXECUTION_MODES)
    steam_mode = need('steam_launch_mode', STEAM_MODES, optional=True)
    launch_exe = need('steam_launch_exe', pattern=LAUNCH_EXE_RE, optional=True)
    if launch_exe and ('..' in launch_exe or launch_exe.startswith(('\\', '/')) or ':' in launch_exe):
        problems.append('Steam launch executable: a path inside the game folder, without `..` or a drive.')
    if report.get('source') == 'steam' and not steam_mode:
        problems.append('Steam launch mode is required for a Steam game.')
    if steam_mode:
        report['steam'] = {'launch_mode': steam_mode}
        if launch_exe:
            report['steam']['launch_exe'] = launch_exe.replace('/', '\\')
    try:
        dlls = parse_dll_overrides(str(merged.get('dll_overrides', '')))
        if dlls:
            report['dll_overrides'] = dlls
    except Invalid as error:
        problems.append(str(error))
    overlay = {
        'fps_limit': need('fps_limit', FPS_LIMITS, optional=True) or '30',
        'renderer': need('renderer', RENDERERS, optional=True) or 'default',
        'controller': need('controller', CONTROLLERS, optional=True) or 'generic',
        'cursor': need('cursor', CURSORS, optional=True) or 'game',
        'key_mapping': need('key_mapping', KEY_MAPPINGS, optional=True) or 'none',
    }
    for name in TOGGLES:
        if not isinstance(toggles[name], bool):
            problems.append('OrbisDesk settings snippet: `%s` must be 0 or 1.' % name)
        overlay[name] = bool(toggles[name])
    layout = need('steam_layout_app', pattern=re.compile(r'^\d{1,10}$'), optional=True)
    if layout and int(layout):
        overlay['steam_layout_app'] = int(layout)
    report['overlay'] = overlay
    try:
        seed = parse_registry_seed(str(merged.get('registry_seed', '')))
        if seed:
            report['registry_seed'] = seed
    except Invalid as error:
        problems.append(str(error))
    comment = str(merged.get('comment', '') or '').strip()
    if len(comment) > MAX_COMMENT:
        problems.append('Comment: at most %d characters (it has %d).' % (MAX_COMMENT, len(comment)))
    if re.search(r'<[A-Za-z/!]', comment):
        problems.append('Comment: plain text only, no HTML.')
    report['comment'] = comment
    video = str(merged.get('video', '') or '').strip()
    if video:
        match = YOUTUBE_IN.match(video)
        if match:
            report['video'] = 'https://www.youtube.com/watch?v=' + match[1]
        else:
            problems.append('Gameplay video: a YouTube link (youtube.com/watch?v=..., youtu.be/... or /shorts/...).')
    if not re.search(r'^- \[[xX]\]', merged.get('privacy', ''), re.MULTILINE):
        problems.append('Privacy: tick the box confirming the report has no keys, accounts, IPs or console ids.')
    report['date'] = (created_at or '')[:10]
    report['source_issue'] = int(issue_number)
    # the console form's snippet field holds only the marker "odc1"
    report['exported'] = bool(snippet) or str(fields.get('snippet', '')).strip().strip('`').strip().startswith('odc1')
    if problems:
        raise Invalid('\n'.join(dict.fromkeys(problems)))
    validate_report(report)
    return report


def validate_report(report):
    """Validate a stored report (also run by the site build on every file)."""
    problems = []

    def check(cond, message):
        if not cond:
            problems.append(message)

    allowed = {'schema', 'game', 'exe', 'steam_app_id', 'source', 'bits', 'status', 'orbisdesk', 'console',
               'execution_mode', 'steam', 'dll_overrides', 'overlay', 'registry_seed', 'comment', 'date',
               'source_issue', 'exported', 'video'}
    check(isinstance(report, dict), 'report is not an object')
    if problems:
        raise Invalid('\n'.join(problems))
    check(set(report) <= allowed, 'unknown keys: %s' % ', '.join(sorted(set(report) - allowed)))
    check(report.get('schema') == SCHEMA_VERSION, 'schema must be %d' % SCHEMA_VERSION)
    game = report.get('game')
    check(isinstance(game, str) and 0 < len(game) <= MAX_GAME and '\n' not in game, 'game')
    check(isinstance(report.get('exe'), str) and EXE_RE.match(report['exe']) and report['exe'] == report['exe'].lower(),
          'exe')
    if 'steam_app_id' in report:
        check(isinstance(report['steam_app_id'], int) and 0 < report['steam_app_id'] < 10 ** 10, 'steam_app_id')
    check(report.get('source') in SOURCES, 'source')
    check(report.get('bits') in BITS, 'bits')
    check(report.get('status') in STATUS, 'status')
    od = report.get('orbisdesk') or {}
    check(isinstance(od.get('version'), str) and VERSION_RE.match(od['version']), 'orbisdesk.version')
    check(set(od) <= {'version', 'release'}, 'orbisdesk keys')
    if 'release' in od:
        check(isinstance(od['release'], str) and RELEASE_RE.match(od['release']), 'orbisdesk.release')
    console = report.get('console') or {}
    check(console.get('model') in MODELS and isinstance(console.get('firmware'), str)
          and FIRMWARE_RE.match(console['firmware']) and set(console) == {'model', 'firmware'}, 'console')
    check(report.get('execution_mode') in EXECUTION_MODES, 'execution_mode')
    if 'steam' in report:
        steam = report['steam']
        check(isinstance(steam, dict) and steam.get('launch_mode') in STEAM_MODES
              and set(steam) <= {'launch_mode', 'launch_exe'}, 'steam')
        if isinstance(steam, dict) and 'launch_exe' in steam:
            check(LAUNCH_EXE_RE.match(steam['launch_exe']) and '..' not in steam['launch_exe'], 'steam.launch_exe')
    check(report.get('source') != 'steam' or 'steam' in report, 'steam.launch_mode is required for a Steam game')
    for name, order in (report.get('dll_overrides') or {}).items():
        check(DLL_RE.match(name) and order in DLL_ORDERS, 'dll_overrides.%s' % name)
    overlay = report.get('overlay') or {}
    check(set(overlay) - {'steam_layout_app'} == {'fps_limit', 'renderer', 'controller', 'cursor', 'key_mapping', *TOGGLES},
          'overlay keys')
    if 'steam_layout_app' in overlay:
        check(isinstance(overlay['steam_layout_app'], int) and 0 < overlay['steam_layout_app'] < 10 ** 10,
              'overlay.steam_layout_app')
    check(overlay.get('fps_limit') in FPS_LIMITS, 'overlay.fps_limit')
    check(overlay.get('renderer') in RENDERERS, 'overlay.renderer')
    check(overlay.get('controller') in CONTROLLERS, 'overlay.controller')
    check(overlay.get('cursor') in CURSORS, 'overlay.cursor')
    check(overlay.get('key_mapping') in KEY_MAPPINGS, 'overlay.key_mapping')
    for name in TOGGLES:
        check(isinstance(overlay.get(name), bool), 'overlay.%s' % name)
    for entry in report.get('registry_seed') or []:
        check(isinstance(entry, dict) and set(entry) == {'section', 'name'}
              and entry['section'].split('\\', 1)[0] in SEED_HIVES and SEED_NAME_RE.match(entry['name']),
              'registry_seed entry')
    comment = report.get('comment')
    check(isinstance(comment, str) and len(comment) <= MAX_COMMENT and not re.search(r'<[A-Za-z/!]', comment),
          'comment (plain text, at most %d characters)' % MAX_COMMENT)
    check(isinstance(report.get('date'), str) and re.match(r'^\d{4}-\d{2}-\d{2}$', report['date']), 'date')
    check(isinstance(report.get('source_issue'), int) and report['source_issue'] > 0, 'source_issue')
    check(isinstance(report.get('exported'), bool), 'exported')
    if 'video' in report:
        check(isinstance(report['video'], str) and YOUTUBE_STORED.match(report['video']), 'video (a YouTube watch link)')
    texts = {'game': report.get('game', ''), 'comment': report.get('comment', '')}
    problems += privacy_problems(texts)
    if problems:
        raise Invalid('\n'.join(problems))


def slug(report):
    if report.get('steam_app_id'):
        return 'steam-%d' % report['steam_app_id']
    return re.sub(r'[^a-z0-9]+', '-', report['exe'][:-4].lower()).strip('-') or 'game'


def report_path(root, report):
    return Path(root) / 'compat' / 'reports' / slug(report) / ('%d.json' % report['source_issue'])


def dump(report):
    return json.dumps(report, indent=2, ensure_ascii=False, sort_keys=False) + '\n'


def comment_for(problems):
    lines = ['Thanks for the report. It can\'t be added yet:', '']
    lines += ['- ' + line for line in problems.splitlines()]
    lines += ['', 'Edit the issue to fix these; it is checked again automatically. Gracias por el reporte: '
              'editá el issue para corregirlo y se vuelve a revisar solo.']
    return '\n'.join(lines) + '\n'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest='command', required=True)
    p = sub.add_parser('parse')
    p.add_argument('--event', required=True, help='GitHub issues event JSON ($GITHUB_EVENT_PATH)')
    p.add_argument('--out', required=True)
    p.add_argument('--comment', required=True)
    p.add_argument('--path-out', help='write the report path relative to the repository here')
    c = sub.add_parser('check')
    c.add_argument('files', nargs='+')
    args = parser.parse_args(argv)
    if args.command == 'parse':
        event = json.loads(Path(args.event).read_text(encoding='utf-8'))
        issue = event['issue']
        try:
            report = build_report(parse_issue_body(issue.get('body') or ''), issue['number'], issue.get('created_at'))
        except Invalid as error:
            Path(args.comment).write_text(comment_for(str(error)), encoding='utf-8')
            print(str(error), file=sys.stderr)
            return 1
        Path(args.out).write_text(dump(report), encoding='utf-8')
        Path(args.comment).write_text('This report is valid. A maintainer will review it.\n'
                                      'El reporte es válido; lo va a revisar un maintainer.\n', encoding='utf-8')
        if args.path_out:
            Path(args.path_out).write_text(report_path('', report).as_posix() + '\n', encoding='utf-8')
        return 0
    failed = 0
    for name in args.files:
        try:
            validate_report(json.loads(Path(name).read_text(encoding='utf-8')))
        except (Invalid, ValueError) as error:
            failed += 1
            print('%s: %s' % (name, str(error).replace('\n', '; ')), file=sys.stderr)
    return 1 if failed else 0


if __name__ == '__main__':
    raise SystemExit(main())
