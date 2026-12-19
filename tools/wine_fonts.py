# SPDX-License-Identifier: LGPL-2.1-or-later
"""Verified font staging into an already validated, private Wine prefix."""
import hashlib,pathlib,re,shutil

def stage_fonts(root, bundle, manifest, prefix):
    # Validate all inputs before changing the prefix. No host font discovery.
    for name,entry in manifest.items():
        if pathlib.PurePosixPath(name).name!=name or '\\' in name:raise ValueError('Unsafe font asset name')
        if pathlib.PurePosixPath(entry['path']).is_absolute() or '..' in pathlib.PurePosixPath(entry['path']).parts:
            raise ValueError('Unsafe font asset path')
        source=bundle/entry['path']
        if hashlib.sha256(source.read_bytes()).hexdigest()!=entry['sha256']:
            raise ValueError('Font asset hash mismatch: '+entry['path'])
    destination=prefix/'drive_c/windows/Fonts'
    if destination.is_symlink():raise ValueError('Fonts directory cannot be a symlink')
    destination.mkdir(parents=True,exist_ok=True)
    for name,entry in manifest.items():
        target=destination/name if name.endswith('.ttf') else destination/'licenses'/name
        target.parent.mkdir(exist_ok=True)
        if target.is_symlink():raise ValueError('Font asset destination cannot be a symlink')
        shutil.copyfile(bundle/entry['path'],target)
    sections={r'Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts':{
        'Tahoma (TrueType)':r'C:\\windows\\Fonts\\tahoma.ttf',
        'Tahoma Bold (TrueType)':r'C:\\windows\\Fonts\\tahomabd.ttf',
        'Marlett (TrueType)':r'C:\\windows\\Fonts\\marlett.ttf'},
        r'Software\\Microsoft\\Windows NT\\CurrentVersion\\FontSubstitutes':{
        'MS Shell Dlg':'Tahoma','MS Shell Dlg 2':'Tahoma','MS Sans Serif':'Tahoma','Arial':'Tahoma'}}
    set_registry_values(prefix,sections)
    return {name:entry['sha256'] for name,entry in manifest.items()}

def set_registry_values(prefix,sections):
    """Each value in the prefix's system.reg: {key path: {name: string}}, replacing a value of the same name."""
    registry=prefix/'system.reg'
    text=registry.read_text()
    for section,values in sections.items():
        pattern=r'(?m)^\['+re.escape(section)+r'\][^\n]*\n([^\[]*)'
        found=re.search(pattern,text)
        body=found.group(1) if found else ''
        for key,value in values.items():
            body=re.sub(r'(?m)^"'+re.escape(key)+r'"=.*\n?','',body)
            body+='"'+key+'"="'+value+'"\n'
        block='['+section+']\n'+body.rstrip()+'\n\n'
        text=text[:found.start()]+block+text[found.end():] if found else text+'\n'+block
    registry.write_text(text)

# Liberation Serif 2.1.5 (SIL OFL 1.1; product-assets.lock.json "liberation-fonts"): Times New Roman's metrics. GOG
# Diablo's DiabloUI.dll lays out every dialog in Times New Roman 13; without it Wine fell back to a wider face, the
# dialog units grew by a tenth (the logo's control 605 pixels for its 550-pixel art), and Storm.dll read and wrote
# past each picture: black menus (2026-12-14, run-0477).
LIBERATION_SERIF=('LiberationSerif-Regular.ttf','LiberationSerif-Bold.ttf','LiberationSerif-Italic.ttf',
                  'LiberationSerif-BoldItalic.ttf')

def stage_cjk_font(root, prefix, font_name='orbis-cjk.ttf'):
    # OrbisDesk 简体中文子集字体：仓库内以 base64 分片（纯 ASCII，规避二进制连接器损坏）存放，
    # 构建机解码还原为 TTF 落进 prefix Fonts，并在 system.reg 登记。哈希记在 assets/fonts/orbis-cjk.lock.json。
    import base64, json
    asset_dir = root / 'assets' / 'fonts'
    lock = json.loads((asset_dir / 'orbis-cjk.lock.json').read_text())
    expected_sha256 = lock['sha256']
    parts = sorted(asset_dir.glob('orbis-cjk.b64-*'))
    if not parts:
        raise ValueError('CJK font base64 shards missing under assets/fonts')
    b64 = ''.join(p.read_text().strip() for p in parts)
    data = base64.b64decode(b64)
    if hashlib.sha256(data).hexdigest() != expected_sha256:
        raise ValueError('CJK font checksum mismatch: decode hash does not match lock')
    destination = prefix / 'drive_c/windows/Fonts'
    if destination.is_symlink() or (destination / 'licenses').is_symlink():
        raise ValueError('Fonts directory cannot be a symlink')
    destination.mkdir(parents=True, exist_ok=True)
    target = destination / font_name
    if target.is_symlink(): raise ValueError('CJK font destination cannot be a symlink')
    target.write_bytes(data)
    set_registry_values(prefix, {
        r'Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts': {
            'Orbis CJK (TrueType)': r'C:\\windows\\Fonts\\' + font_name}})
    return {font_name: hashlib.sha256(data).hexdigest()}

def stage_liberation_serif(archive,expected_sha256,prefix):
    import tarfile
    if hashlib.sha256(pathlib.Path(archive).read_bytes()).hexdigest()!=expected_sha256:
        raise ValueError('Liberation fonts archive differs from product-assets.lock.json')
    destination=prefix/'drive_c/windows/Fonts'
    if destination.is_symlink() or (destination/'licenses').is_symlink():raise ValueError('Fonts directory cannot be a symlink')
    (destination/'licenses').mkdir(parents=True,exist_ok=True)
    wanted={'liberation-fonts-ttf-2.1.5/'+name:destination/name for name in LIBERATION_SERIF}
    wanted['liberation-fonts-ttf-2.1.5/LICENSE']=destination/'licenses/LiberationFonts-LICENSE.txt'
    staged={}
    with tarfile.open(archive) as source:
        for member in source.getmembers():
            if member.name not in wanted:continue
            if not member.isfile():raise ValueError('Unexpected Liberation fonts entry: '+member.name)
            target=wanted[member.name]
            if target.is_symlink():raise ValueError('Font asset destination cannot be a symlink')
            data=source.extractfile(member).read();target.write_bytes(data)
            staged[target.name]=hashlib.sha256(data).hexdigest()
    if len(staged)!=len(wanted):raise ValueError('Liberation fonts archive lacks '+', '.join(sorted(set(wanted)-{'liberation-fonts-ttf-2.1.5/'+n for n in staged})))
    set_registry_values(prefix,{
        r'Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts':{
            'Liberation Serif (TrueType)':r'C:\\windows\\Fonts\\LiberationSerif-Regular.ttf',
            'Liberation Serif Bold (TrueType)':r'C:\\windows\\Fonts\\LiberationSerif-Bold.ttf',
            'Liberation Serif Italic (TrueType)':r'C:\\windows\\Fonts\\LiberationSerif-Italic.ttf',
            'Liberation Serif Bold Italic (TrueType)':r'C:\\windows\\Fonts\\LiberationSerif-BoldItalic.ttf'},
        r'Software\\Microsoft\\Windows NT\\CurrentVersion\\FontSubstitutes':{'Times New Roman':'Liberation Serif'}})
    return staged
