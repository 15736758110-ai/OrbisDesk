#!/usr/bin/env python3
"""Source patches the host Wine block applies to the pinned checkout (.deps/wine/source).

The host Wine steps (build-wine, build-host-wine-closure, build-host-wine-tree) all compile from that
checkout, so a patch stays applied across them: tools/ci/product_blocks.py applies it before the block
and reverses it after; a local build-wine.py run applies it to a clean checkout and leaves it there for
the following steps. `python3 tools/wine_source_patches.py reverse` restores the clean pin.

    python3 tools/wine_source_patches.py status|apply|reverse
"""
import contextlib,pathlib,subprocess,sys
ROOT=pathlib.Path(__file__).resolve().parents[1]
SOURCE=ROOT/'.deps/wine/source'
# issue #143: Quartz's elementary MPEG-audio splitter and l3codecx's mp3dmod fallback (docs/OBLIVION_MP3.md)
PATCHES=(ROOT/'patches/wine/0005-quartz-mp3-without-gstreamer.patch',
         ROOT/'patches/wine/0006-msvproc-reject-undersized-video-buffers.patch',
         ROOT/'patches/wine/0007-mfsrcsnk-preserve-demuxer-sample-time.patch',
         ROOT/'patches/wine/0008-mfreadwrite-synthesize-missing-sample-time.patch',
         ROOT/'patches/wine/0009-user32-skip-pointer-frame-messages.patch',
         ROOT/'patches/wine/0010-resampledmo-default-layout-without-channel-mask.patch',
         ROOT/'patches/wine/0011-mf-audio-sample-size-within-a-subtype.patch')

def _git(*args,check=False):
    return subprocess.run(['git','-C',str(SOURCE),*args],stdout=subprocess.PIPE,stderr=subprocess.DEVNULL,text=True,check=check)

def touched(patch):
    """The paths a patch changes, as `git status --porcelain` names them."""
    paths=set()
    for line in pathlib.Path(patch).read_text().splitlines():
        if line.startswith('diff --git a/'):paths.add(line.split(' b/',1)[0][len('diff --git a/'):])
        elif line.startswith('--- a/'):paths.add(line[len('--- a/'):])
    return paths

def state():
    """'clean', 'applied' (exactly these patches and nothing else), or 'other'."""
    dirty={line[3:] for line in _git('status','--porcelain',check=True).stdout.splitlines() if line.strip()}
    if not dirty:return 'clean'
    expected=set().union(*(touched(p) for p in PATCHES))
    if dirty==expected and all(not _git('apply','--reverse','--check',str(p)).returncode for p in PATCHES):
        return 'applied'
    return 'other'

def apply():
    current=state()
    if current=='applied':return
    if current!='clean':raise SystemExit('Wine source has modifications other than '+', '.join(p.name for p in PATCHES))
    for patch in PATCHES:
        _git('apply','--check',str(patch),check=True);_git('apply',str(patch),check=True)

def reverse():
    current=state()
    if current=='clean':return
    if current!='applied':raise SystemExit('Wine source has modifications other than '+', '.join(p.name for p in PATCHES))
    for patch in reversed(PATCHES):
        _git('apply','--reverse','--check',str(patch),check=True);_git('apply','--reverse',str(patch),check=True)

@contextlib.contextmanager
def applied():
    apply()
    try:yield
    finally:reverse()

if __name__=='__main__':
    action=sys.argv[1] if len(sys.argv)==2 else ''
    if action=='status':print(state())
    elif action=='apply':apply();print(state())
    elif action=='reverse':reverse();print(state())
    else:raise SystemExit(__doc__)
