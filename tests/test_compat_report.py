#!/usr/bin/env python3
"""Host checks for compatibility reports: issue form parsing, validation, privacy and the site build."""
import json
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import compat_report as cr  # noqa: E402


def body(**over):
    fields = {
        'Game': 'MDK', 'Executable': 'MDK.exe', 'Steam app id': '_No response_', 'Where the game comes from': 'Other',
        'Status': 'Works', 'OrbisDesk version': '05.73', 'OrbisDesk release': 'ALPHA-2', 'Console model': 'PS4 Pro',
        'Console firmware': '12.50', 'Architecture': '32-bit', 'Execution mode': 'translator (Exclusive, x86 translator, 32-bit)',
        'Steam launch mode': 'Not a Steam game', 'Steam launch executable': '_No response_',
        'DLL overrides': '```text\ndxgi=native,builtin\n```', 'Renderer': 'default', 'FPS limit': '30 (default)',
        'Overlay toggles': '- [ ] Frame generation\n- [X] Stretch\n- [ ] Swap sticks\n- [ ] Swap A/B and X/Y\n- [ ] Right stick mouse',
        'Controller': 'generic (default)', 'Cursor': 'game (default)', 'Key mapping': 'none (no key mapping)',
        'Registry seed entries': '_No response_', 'OrbisDesk settings snippet': '_No response_',
        'Comment': 'Needs the translator.', 'Privacy': '- [X] This report has no keys, account names, IPs or console ids. / x',
    }
    fields.update(over)
    return '\n\n'.join('### %s\n\n%s' % item for item in fields.items())


def build(**over):
    return cr.build_report(cr.parse_issue_body(body(**over)), 42, '2026-12-05T10:00:00Z')


def rejects(text, **over):
    try:
        build(**over)
    except cr.Invalid as error:
        assert text in str(error), (text, str(error))
        return str(error)
    raise AssertionError('accepted: %r' % over)


def test_valid_form():
    report = build()
    assert report['exe'] == 'mdk.exe' and report['execution_mode'] == 'translator'
    assert report['dll_overrides'] == {'dxgi': 'native,builtin'}
    assert report['overlay']['stretch'] is True and report['overlay']['frame_gen'] is False
    assert report['overlay']['fps_limit'] == '30' and report['console'] == {'model': 'ps4-pro', 'firmware': '12.50'}
    assert 'steam' not in report and report['date'] == '2026-12-05' and report['exported'] is False
    assert cr.report_path('', report).as_posix() == 'compat/reports/mdk/42.json'
    assert 'video' not in report
    for link in ('https://youtu.be/A1b2C3d4E5f?t=42', 'youtube.com/watch?v=A1b2C3d4E5f&list=x',
                 'https://www.youtube.com/shorts/A1b2C3d4E5f', 'https://m.youtube.com/watch?feature=share&v=A1b2C3d4E5f'):
        assert build(**{'Gameplay video': link})['video'] == 'https://www.youtube.com/watch?v=A1b2C3d4E5f', link


def test_steam_and_snippet():
    report = build(**{'Where the game comes from': 'Steam', 'Steam app id': '70', 'Steam launch mode': 'direct (Direct)',
                      'OrbisDesk settings snippet': '```text\nodc1;exe=hl.exe;mode=auto;fg=1;render=wined3d-gl;dll=d3d9:builtin|dxgi:native,builtin\n```',
                      'Registry seed entries': '```text\nHKCU\\Software\\Valve\\Half-Life\\Settings "Key"\n```'})
    assert report['exe'] == 'hl.exe' and report['execution_mode'] == 'auto' and report['exported'] is True
    assert report['overlay']['frame_gen'] is True and report['overlay']['renderer'] == 'wined3d-gl'
    assert report['dll_overrides'] == {'d3d9': 'builtin', 'dxgi': 'native,builtin'}
    assert report['steam'] == {'launch_mode': 'direct'} and report['steam_app_id'] == 70
    assert report['registry_seed'] == [{'section': 'HKCU\\Software\\Valve\\Half-Life\\Settings', 'name': 'Key'}]
    assert cr.slug(report) == 'steam-70'


def test_rejections():
    rejects('Steam launch mode is required', **{'Where the game comes from': 'Steam'})
    rejects('OrbisDesk version has an unexpected format', **{'OrbisDesk version': '5.7'})
    rejects('Never include the value', **{'Registry seed entries': 'HKCU\\Software\\Valve\\Half-Life\\Settings "Key"=string:"ABCD"'})
    rejects('DLL overrides', **{'DLL overrides': 'dxgi=sometimes'})
    rejects('Privacy: tick the box', Privacy='- [ ] nope')
    rejects('Executable has an unexpected format', Executable='C:\\Games\\mdk.exe')
    rejects('plain text only', Comment='<script>alert(1)</script>')
    rejects('at most 500', Comment='x' * 501)
    rejects('unknown format', **{'OrbisDesk settings snippet': 'hello'})
    for link in ('https://vimeo.com/123', 'https://youtube.com.evil.example/watch?v=A1b2C3d4E5f',
                 'javascript:alert(1)', 'https://www.youtube.com/watch?v=short'):
        rejects('Gameplay video: a YouTube link', **{'Gameplay video': link})
    rejects('Where the game comes from must be one of', **{'Where the game comes from': 'itch.io'})
    try:
        cr.validate_report(dict(build(), comment='<b>x</b>'))
    except cr.Invalid as error:
        assert 'plain text' in str(error)
    else:
        raise AssertionError('stored HTML comment accepted')


def test_privacy():
    for text in ('my key is 1234-56789-ABCDE-FGHIJ', 'mail me at someone@example.com', 'console at 192.168.0.100',
                 'steam 76561198000000000', 'C:\\Users\\jose\\Games', 'token Ab3dEf7hIj9kLm1nOp',
                 'PSN name is x'):
        error = rejects('Comment seems to contain', Comment=text)
        assert text not in error
    build(Comment='Runs at 30 fps on 05.73, DirectX 9 via wined3d-gl. Half-Life 2 too.')
    # #173: a long EXE name has no digits of its own; the digits of the fields after it are not part of it
    build(Comment='odc1;exe=assassinscreediigame.exe;bits=32;mode=auto;render=default;fps=30;fg=1;ver=04.51')


def test_site_build():
    with tempfile.TemporaryDirectory() as temp:
        root = pathlib.Path(temp)
        good = build()
        bad = dict(build(), source_issue=43, status='does-not-start', orbisdesk={'version': '05.80'})
        for report in (good, bad):
            path = root / cr.report_path('', report)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(cr.dump(report), encoding='utf-8')
        (root / 'compat' / 'versions.json').write_text('{"latest": "05.73"}\n', encoding='utf-8')
        out = root / 'out'
        subprocess.run([sys.executable, str(ROOT / 'tools' / 'build-compat-site.py'), '--root', str(root),
                        '--site', str(ROOT / 'site'), '--out', str(out)], check=True)
        data = json.loads((out / 'compat.json').read_text(encoding='utf-8'))
        assert data['latest_version'] == '05.80' and data['releases'] == ['05.73', '05.80']
        cli = root / 'out-cli'
        subprocess.run([sys.executable, str(ROOT / 'tools' / 'build-compat-site.py'), '--root', str(root),
                        '--site', str(ROOT / 'site'), '--out', str(cli), '--releases', '04.42'], check=True)
        assert json.loads((cli / 'compat.json').read_text(encoding='utf-8'))['releases'] == ['04.42']
        assert [g['slug'] for g in data['games']] == ['mdk']
        assert [r['orbisdesk']['version'] for r in data['games'][0]['reports']] == ['05.73', '05.80']
        assert (out / 'index.html').is_file()
        assert (out / 'icon.png').read_bytes()[:8] == bytes([0x89]) + b'PNG' + bytes([13, 10, 26, 10])
        (root / 'compat' / 'reports' / 'mdk' / '44.json').write_text('{"schema": 1}', encoding='utf-8')
        failed = subprocess.run([sys.executable, str(ROOT / 'tools' / 'build-compat-site.py'), '--root', str(root),
                                 '--site', str(ROOT / 'site'), '--out', str(out)])
        assert failed.returncode != 0


def test_form_options_avoid_reserved_none():
    # GitHub rejects the whole issue form when a dropdown option is the reserved word "None" (any case), and the
    # form then never opens: the template list and the QR's ?template= link fall back to a blank issue.
    import re
    form = (ROOT / '.github' / 'ISSUE_TEMPLATE' / 'compat-report.yml').read_text(encoding='utf-8')
    options = []
    for inline in re.findall(r'^\s*options:\s*\[(.*)\]\s*$', form, re.M):
        options += [o.strip().strip('"\'') for o in inline.split(',')]
    options += [o.strip().strip('"\'') for o in re.findall(r'^\s*-\s+(?!label:|type:)([^\n]+)$', form, re.M)]
    assert options and not [o for o in options if o.lower() == 'none'], options



def console_body(**over):
    """An issue as the console's QR code opens compat-report-console.yml: every answer typed as text."""
    fields = {
        'Game': 'Diablo', 'Executable': 'Diablo.exe', 'Steam app id': '_No response_', 'Where the game comes from': 'GOG',
        'Status': "Doesn't start", 'OrbisDesk version': '06.97', 'OrbisDesk release': 'BETA-2', 'Console model': 'PS4',
        'Console firmware': '11.00', 'Architecture': '32-bit', 'Execution mode': 'auto',
        'Steam launch mode': '_No response_', 'Steam launch executable': '_No response_',
        'DLL overrides': '```text\nddraw=native,builtin\ndsound=builtin\n```', 'Renderer': 'wined3d-gl',
        'FPS limit': '60', 'Overlay toggles': 'frame_gen, stretch', 'Controller': 'x360',
        'Controller layout Steam app id': '489830', 'Cursor': 'always', 'Key mapping': 'custom',
        'Registry seed entries': '_No response_', 'OrbisDesk settings snippet': '```text\nodc1\n```',
        'Comment': '_No response_', 'Gameplay video': '_No response_',
        'Privacy': '- [X] This report has no keys, account names, IPs or console ids. / x',
    }
    fields.update(over)
    return '\n\n'.join('### %s\n\n%s' % item for item in fields.items())


def build_console(**over):
    return cr.build_report(cr.parse_issue_body(console_body(**over)), 43, '2026-12-17T10:00:00Z')


def test_console_form():
    report = build_console()
    assert report['source'] == 'gog' and report['status'] == 'does-not-start' and report['bits'] == '32'
    assert report['console'] == {'model': 'ps4', 'firmware': '11.00'} and report['execution_mode'] == 'auto'
    assert report['dll_overrides'] == {'ddraw': 'native,builtin', 'dsound': 'builtin'}
    overlay = report['overlay']
    assert overlay['frame_gen'] and overlay['stretch'] and not overlay['swap_sticks'] and overlay['renderer'] == 'wined3d-gl'
    assert overlay['fps_limit'] == '60' and overlay['controller'] == 'x360' and overlay['cursor'] == 'always'
    assert overlay['key_mapping'] == 'custom' and overlay['steam_layout_app'] == 489830
    assert report['exported'] is True and 'steam' not in report
    cr.validate_report(report)
    # the stored words and other casing are taken as well as the dropdowns' labels
    assert build_console(**{'Where the game comes from': 'epic'})['source'] == 'epic'
    assert build_console(**{'Where the game comes from': 'retail-disc'})['source'] == 'retail-disc'
    assert build_console(**{'Console model': 'ps4-pro'})['console']['model'] == 'ps4-pro'
    assert build_console(**{'Status': 'does-not-start'})['status'] == 'does-not-start'
    assert build_console(**{'Status': 'playable with issues'})['status'] == 'playable-issues'
    assert build_console(**{'Architecture': '64'})['bits'] == '64'
    none = build_console(**{'Overlay toggles': 'none', 'Controller layout Steam app id': '_No response_'})['overlay']
    assert not any(none[name] for name in cr.TOGGLES) and 'steam_layout_app' not in none
    steam = build_console(**{'Where the game comes from': 'Steam', 'Steam app id': '489830', 'Steam launch mode': 'coldclient',
                             'Steam launch executable': 'Binaries\\Win64\\Game-Win64-Shipping.exe'})
    assert steam['steam'] == {'launch_mode': 'coldclient', 'launch_exe': 'Binaries\\Win64\\Game-Win64-Shipping.exe'}
    try:
        build_console(**{'Overlay toggles': 'frame_gen, turbo'})
    except cr.Invalid as error:
        assert 'Overlay toggles' in str(error)
    else:
        raise AssertionError('an unknown toggle was accepted')
    try:
        build_console(**{'Where the game comes from': 'itch'})
    except cr.Invalid as error:
        assert 'Where the game comes from must be one of' in str(error)
    else:
        raise AssertionError('an unknown source was accepted')


def test_hand_form_sources_and_layout():
    report = build(**{'Where the game comes from': 'GOG', 'Controller layout Steam app id': '70'})
    assert report['source'] == 'gog' and report['overlay']['steam_layout_app'] == 70
    assert build(**{'Where the game comes from': 'Epic'})['source'] == 'epic'
    assert build(**{'Where the game comes from': 'Retail disc'})['source'] == 'retail-disc'
    snippet = build(**{'OrbisDesk settings snippet': '```text\nodc1;exe=mdk.exe;lapp=70\n```'})
    assert snippet['overlay']['steam_layout_app'] == 70 and snippet['exported'] is True


def test_forms_share_labels():
    # tools/compat_report.py reads both forms by their labels: the same labels, in the same order, all known
    import re
    labels = {}
    for name in ('compat-report.yml', 'compat-report-console.yml'):
        form = (ROOT / '.github' / 'ISSUE_TEMPLATE' / name).read_text(encoding='utf-8')
        labels[name] = re.findall(r'^      label: (.+)$', form, re.M)
    assert labels['compat-report.yml'] == labels['compat-report-console.yml'], labels
    assert set(labels['compat-report.yml']) == set(cr.LABELS), set(labels['compat-report.yml']) ^ set(cr.LABELS)
    console = (ROOT / '.github' / 'ISSUE_TEMPLATE' / 'compat-report-console.yml').read_text(encoding='utf-8')
    assert 'type: dropdown' not in console  # GitHub fills no dropdown from a URL


if __name__ == '__main__':
    for name, test in sorted(globals().items()):
        if name.startswith('test_'):
            test()
            print('ok', name)
