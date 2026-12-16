#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""W120, phase 3 of the PE32 plan: Wine's audio for the console.

1. prospero-win's mmdevapi driver (upstream/prospero-win/wine/wineps5/unix.c with
   src/pw_audio_mix.c, LGPL-2.1-or-later) as "wineps4": the same stream and mixing code,
   with its sink linked (native/wine_audio.c, platform/ps4/pw_wine_audio.h) instead of found
   with dlsym. Compiled with the OrbisDesk recipe of a Unix library (ws2_32's), its call
   tables renamed pw_wineps4_unix_call_funcs / _wow64_funcs for platform/ps4/pw_wine_unixlibs.c.
2. ntdll's virtual.c with one addition: MemoryWineLoadUnixLibByName (how mmdevapi loads
   "wineps4.drv") looks in the static Unix library table first; unloading such a library
   is a no-op. The proven source is checked by hash and compiled with its own recipe, as
   tools/build-telemetry-ps4.py does for system.c.
"""
import hashlib,json,pathlib,shlex,subprocess
ROOT=pathlib.Path(__file__).resolve().parents[1]
# Keep the checkout and $HOME out of __FILE__ strings and debug info.
PREFIX_MAP='-ffile-prefix-map=%s=. -ffile-prefix-map=%s=vk-h0'%(ROOT,pathlib.Path.home()/'vk-h0')
SOURCE=ROOT/'.deps/wine/source';UNIX=ROOT/'.deps/wine/ps4-unix';UP=ROOT/'upstream/prospero-win'
work=ROOT/'build/audio-ps4';work.mkdir(parents=True,exist_ok=True)
def sha(path):return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()
commit=subprocess.check_output(['git','-C',str(SOURCE),'rev-parse','HEAD'],text=True).strip()
if commit!=json.loads((ROOT/'sources.lock.json').read_text())['sources']['wine']['commit']:
    raise SystemExit('Wine source is not the pinned revision')
report={'schema_version':1,'wine_commit':commit,'sources':{},'objects':{}}
def substitute(text,old,new,where):
    if text.count(old)!=1:raise SystemExit('Unexpected context in '+where+': '+old[:60])
    return text.replace(old,new,1)

# 1. the driver
driver_src=UP/'wine/wineps5/unix.c';mix_src=UP/'src/pw_audio_mix.c'
report['sources']['wineps5/unix.c']=sha(driver_src);report['sources']['pw_audio_mix.c']=sha(mix_src)
text=driver_src.read_text()
text=substitute(text,'#include <dlfcn.h>\n','','driver')
text=substitute(text,'#include "pw_wine_sink.h"','#include "pw_wine_audio.h"','driver')
text=substitute(text,'''    audio_available = dlsym(RTLD_DEFAULT, "pw_wine_audio_available");
    audio_output = dlsym(RTLD_DEFAULT, "pw_wine_audio_output");''','''    /* OrbisDesk: one static ELF; the sink is linked (native/wine_audio.c). */
    audio_available = pw_wine_audio_available;
    audio_output = pw_wine_audio_output;''','driver')
text=substitute(text,'static const char device_name[] = "ps5";','static const char device_name[] = "ps4";','driver')
text=substitute(text,"static const WCHAR endpoint_name[] = {'P','S','5',0};","static const WCHAR endpoint_name[] = {'P','S','4',0};",'driver')
# W274 (W273: after NFS Underground 2 crashed, its second run had no sound; the mixer kept writing silent
# grains): each stream's create, start, stop and release, and every ~5 s the streams the mixer holds
# (playing, held frames, written frames), to see a dead program's stream and the new one. Read only.
text=substitute(text,'''    pthread_mutex_lock(&lock);
    stream->next = streams;
    streams = stream;
    pthread_mutex_unlock(&lock);
''','''    pthread_mutex_lock(&lock);
    stream->next = streams;
    streams = stream;
    pthread_mutex_unlock(&lock);
    fprintf(stderr, "PWAUDIO stream create %p rate=%u channels=%u period=%u buffer=%u flags=%#x\\n", stream,
            (unsigned)params->fmt->nSamplesPerSec, (unsigned)params->fmt->nChannels, (unsigned)stream->period_frames,
            (unsigned)stream->bufsize_frames, (unsigned)stream->flags);
''','driver')
text=substitute(text,'''    /* the mixer only touches streams under the lock */
    pthread_mutex_lock(&lock);
''','''    /* the mixer only touches streams under the lock */
    fprintf(stderr, "PWAUDIO stream release %p\\n", stream);
    pthread_mutex_lock(&lock);
''','driver')
text=substitute(text,'''    stream->playing = TRUE;
    stream->since_event = 0;
    pthread_cond_signal(&started);
''','''    stream->playing = TRUE;
    stream->since_event = 0;
    pthread_cond_signal(&started);
    fprintf(stderr, "PWAUDIO stream start %p held=%u\\n", stream, (unsigned)stream->mix.held);
''','driver')
text=substitute(text,'''    stream->playing = FALSE;

    return unlock_result(&params->result, S_OK);
''','''    stream->playing = FALSE;
    fprintf(stderr, "PWAUDIO stream stop %p\\n", stream);

    return unlock_result(&params->result, S_OK);
''','driver')
text=substitute(text,'''        pw_audio_mix_store(accumulator, grain, PW_WINE_AUDIO_GRAIN);
        pthread_mutex_unlock(&lock);
''','''        pw_audio_mix_store(accumulator, grain, PW_WINE_AUDIO_GRAIN);
        {
            static unsigned int grains;
            extern int pw_trace_enabled( void );  /* alpha-1: traces only (platform/ps4/pw_trace.h) */
            if (!(++grains % 1000) && pw_trace_enabled())
                for (stream = streams; stream; stream = stream->next)
                    fprintf(stderr, "PWAUDIO mixer grain=%u stream=%p playing=%d held=%u written=%llu\\n", grains,
                            stream, (int)stream->playing, (unsigned)stream->mix.held,
                            (unsigned long long)stream->written_frames);
        }
        pthread_mutex_unlock(&lock);
''','driver')
# W285 (W284: NFS Underground 2 closed from the overlay left its stream in the mixer, playing with nothing held,
# until OrbisDesk ended; a guest's threads are ended without its IAudioClient being released). Each stream
# records the guest of the thread that created it (TEB.UserReserved[0], of the 32-bit TEB for WoW64 calls;
# tools/build-guest-hw.py). One more call, after mmdevapi's, takes a guest's streams out of the mixer when the
# guest unloads. They are kept as orphans, not freed: mmdevapi's session list, shared by every guest of the
# process, still holds the dead guest's clients and their stream handles. A later release frees an orphan.
text=substitute(text,'''    PwAudioMixStream mix;
    struct ps5_stream *next;
};''','''    PwAudioMixStream mix;
    struct ps5_stream *next;
    UINT64 owner;   /* OrbisDesk W285: the guest that created it, 0 for none */
    BOOL owner_wow; /* the owner is a 32-bit guest */
};''','driver')
text=substitute(text,'static struct ps5_stream *streams;\n','''static struct ps5_stream *streams;
static struct ps5_stream *orphans; /* OrbisDesk W285: streams of guests that ended, out of the mixer */
''','driver')
text=substitute(text,'''    fprintf(stderr, "PWAUDIO stream create %p rate=%u channels=%u period=%u buffer=%u flags=%#x\\n", stream,''','''    stream->owner = *(ULONG_PTR *)NtCurrentTeb()->UserReserved;
    fprintf(stderr, "PWAUDIO stream create %p rate=%u channels=%u period=%u buffer=%u flags=%#x\\n", stream,''','driver')
text=substitute(text,'''    ps5_create_stream(&params);
    params32->result = params.result;
    return STATUS_SUCCESS;
}''','''    ps5_create_stream(&params);
    params32->result = params.result;
    if (SUCCEEDED(params.result))
    {
        /* OrbisDesk W285: the owner of a WoW64 stream is the 32-bit guest of the thread */
        TEB *teb = NtCurrentTeb();
        struct ps5_stream *stream = *(struct ps5_stream **)params.stream;

        pthread_mutex_lock(&lock);
        stream->owner = teb->WowTebOffset ? ((TEB32 *)((char *)teb + teb->WowTebOffset))->UserReserved[0] : 0;
        stream->owner_wow = TRUE;
        pthread_mutex_unlock(&lock);
        fprintf(stderr, "PWAUDIO stream %p owner=%#llx wow=1\\n", stream, (unsigned long long)stream->owner);
    }
    return STATUS_SUCCESS;
}''','driver')
text=substitute(text,'''    pthread_mutex_lock(&lock);
    for (link = &streams; *link; link = &(*link)->next)
        if (*link == stream)
        {
            *link = stream->next;
            break;
        }
    pthread_mutex_unlock(&lock);

    free_stream(stream);
    params->result = S_OK;
    return STATUS_SUCCESS;
}''','''    BOOL found = FALSE;

    pthread_mutex_lock(&lock);
    for (link = &streams; *link; link = &(*link)->next)
        if (*link == stream)
        {
            *link = stream->next;
            found = TRUE;
            break;
        }
    /* OrbisDesk W285: or an orphan; a handle in neither list is not a stream and is not freed */
    if (!found)
        for (link = &orphans; *link; link = &(*link)->next)
            if (*link == stream)
            {
                *link = stream->next;
                found = TRUE;
                fprintf(stderr, "PWAUDIO orphan %p released\\n", stream);
                break;
            }
    if (!found)
    {
        pthread_mutex_unlock(&lock);
        fprintf(stderr, "PWAUDIO stream release %p: not a stream of this driver\\n", stream);
        params->result = E_HANDLE;
        return STATUS_SUCCESS;
    }
    pthread_mutex_unlock(&lock);

    free_stream(stream);
    params->result = S_OK;
    return STATUS_SUCCESS;
}

/* OrbisDesk W285: called by kernelbase when a guest unloads (tools/build-guest-hw.py), with the guest
 * of its threads; its streams leave the mixer and wait as orphans for a release that may never come. */
struct pw_release_guest_streams_params
{
    UINT64 owner;
    UINT32 orphaned, kept;
};

static NTSTATUS pw_release_guest_streams_wow(struct pw_release_guest_streams_params *params, BOOL wow)
{
    struct ps5_stream *stream, **link;

    params->orphaned = params->kept = 0;
    if (!params->owner) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock(&lock);
    for (link = &streams; (stream = *link);)
    {
        if (stream->owner != params->owner || stream->owner_wow != wow)
        {
            params->kept++;
            link = &stream->next;
            continue;
        }
        *link = stream->next;
        stream->playing = FALSE;
        stream->next = orphans;
        orphans = stream;
        params->orphaned++;
        fprintf(stderr, "PWAUDIO stream %p orphaned: guest %#llx wow=%d ended (written=%llu)\\n", stream,
                (unsigned long long)params->owner, wow, (unsigned long long)stream->written_frames);
    }
    pthread_mutex_unlock(&lock);
    return STATUS_SUCCESS;
}

static NTSTATUS pw_release_guest_streams(void *args)
{
    return pw_release_guest_streams_wow(args, FALSE);
}

static NTSTATUS pw_wow64_release_guest_streams(void *args)
{
    return pw_release_guest_streams_wow(args, TRUE);
}''','driver')
text=substitute(text,'''    ps5_aux_message,
};

C_ASSERT(ARRAYSIZE(__wine_unix_call_funcs) == funcs_count);''','''    ps5_aux_message,
    pw_release_guest_streams, /* OrbisDesk W285: index funcs_count, 37 */
};

C_ASSERT(funcs_count == 37);
C_ASSERT(ARRAYSIZE(__wine_unix_call_funcs) == funcs_count + 1);''','driver')
text=substitute(text,'''    ps5_wow64_aux_message,
};

C_ASSERT(ARRAYSIZE(__wine_unix_call_wow64_funcs) == funcs_count);''','''    ps5_wow64_aux_message,
    pw_wow64_release_guest_streams, /* OrbisDesk W285 */
};

C_ASSERT(ARRAYSIZE(__wine_unix_call_wow64_funcs) == funcs_count + 1);''','driver')
driver=work/'wineps4.c';driver.write_text(text)
makefile=(UNIX/'Makefile').read_text().splitlines()
def recipe(target):
    index=next((i for i,line in enumerate(makefile) if line.startswith(target+': ') and i+1<len(makefile)
                and makefile[i+1].startswith('\t$(CC)')),None)
    if index is None:raise SystemExit('No recipe for '+target)
    parts=[];index+=1
    while True:
        line=makefile[index];parts.append(line.rstrip().removesuffix('\\'))
        if not line.rstrip().endswith('\\'):break
        index+=1
    return ' '.join(parts).replace('$(CC)',str(UNIX/'orbis-cc')).replace('$(CFLAGS)','-g -O2 '+PREFIX_MAP)
template=recipe('dlls/ws2_32/unixlib.o')
ws2_source=str(SOURCE/'dlls/ws2_32/unixlib.c')
objects=[]
for name,source in (('wineps4',driver),('pw_audio_mix',mix_src)):
    output=work/(name+'.o')
    command=shlex.split(template.replace('$@',str(output)))
    command=[str(source) if arg==ws2_source else arg for arg in command
             if arg not in ('-Idlls/ws2_32','-I'+str(SOURCE/'dlls/ws2_32'),'-D_WS2_32_')]
    if str(source) not in command:raise SystemExit('ws2_32 recipe changed: no source argument')
    # mmdevapi's unixlib.h and the mixer header come first; generated IDL headers last
    command[1:1]=['-I'+str(SOURCE/'dlls/mmdevapi'),'-I'+str(UP/'src'),'-I'+str(ROOT/'platform/ps4')]
    command+=['-D__ORBIS__','-ffunction-sections','-fdata-sections','-include',str(ROOT/'platform/ps4/pw_wine_posix.h'),
              '-idirafter',str(ROOT/'.deps/wine/runtime/build/include')]
    with (work/(name+'.log')).open('w') as log:
        run=subprocess.run(command,cwd=UNIX,stdout=log,stderr=subprocess.STDOUT)
    if run.returncode:raise SystemExit('cannot compile '+name+'; see '+str(work/(name+'.log')))
    objects.append(output)
combined=work/'wineps4-combined.o';final=work/'wineps4-unix.o'
subprocess.run(['ld.lld','-r','-o',str(combined),*map(str,objects)],check=True)
subprocess.run(['objcopy','--localize-hidden',
                '--redefine-sym','__wine_unix_call_funcs=pw_wineps4_unix_call_funcs',
                '--redefine-sym','__wine_unix_call_wow64_funcs=pw_wineps4_unix_call_wow64_funcs',
                '--redefine-sym','pthread_once=pw_wine_pthread_once',str(combined),str(final)],check=True)
report['objects']['driver']={'object':str(final.relative_to(ROOT)),'sha256':sha(final)}

# 2. ntdll virtual.c: load-by-name through the static table
base=json.loads((ROOT/'build/wine-boot/report.json').read_text())
entry=next(e for e in base['results'] if e['unit']=='virtual')
original=ROOT/'.deps/wine/ps4-overlay/dlls/ntdll/unix/virtual.c'
if sha(original)!=entry['source_sha256']:raise SystemExit('virtual.c differs from the proven build input')
text=original.read_text()
text=substitute(text,'''                if ((status = load_unixlib_by_name( name, &handle ))) return status;''','''#ifdef __ORBIS__
                /* OrbisDesk W120: one static ELF; a library loaded by name (mmdevapi's audio
                 * driver) comes from the static table. Its module handle is a marker that
                 * MemoryWineUnloadUnixLib accepts without dlclose. */
                {
                    extern int pw_wine_static_unixlib_by_name( const void *name, int wow, const void **funcs,
                                                               NTSTATUS (**init)(void) );
                    if (pw_wine_static_unixlib_by_name( name, info_class == MemoryWineLoadUnixLibByNameWow64,
                                                        &funcs, &entry ))
                    {
                        fprintf( stderr, "PWBOOT static_unixlib_by_name %s wow=%d\\n", debugstr_us(name),
                                 info_class == MemoryWineLoadUnixLibByNameWow64 );
                        res[0] = PW_STATIC_UNIXLIB_MODULE;
                        res[1] = (UINT_PTR)funcs;
                        status = entry ? entry() : (funcs ? STATUS_SUCCESS : STATUS_ENTRYPOINT_NOT_FOUND);
                        if (!status) memcpy( buffer, res, min( len, sizeof(res) ));
                        return status;
                    }
                }
#endif
                if ((status = load_unixlib_by_name( name, &handle ))) return status;''','virtual.c')
text=substitute(text,'''                const unixlib_module_t *handle = addr;
''','''                const unixlib_module_t *handle = addr;
#ifdef __ORBIS__
                if (*handle == PW_STATIC_UNIXLIB_MODULE) return STATUS_SUCCESS;
#endif
''','virtual.c')
text=substitute(text,'/***********************************************************************\n *           get_unixlib_funcs',
                '#define PW_STATIC_UNIXLIB_MODULE 0x50574c4942ull /* "PWLIB": a static Unix library */\n\n'
                '/***********************************************************************\n *           get_unixlib_funcs','virtual.c')
# W172: W171's log answered it: on the faulting page sceKernelVirtualQuery fails with EACCES
# (0x8002000d) before and after, while mprotect returns 0. Wine's PROT_NONE anon_mmap_fixed
# (decommit, release inside a reserved area) leaves pages the kernel does not report, and
# pw_wine_memory_protect commits only the pages the query reports as uncommitted, so committing
# such a page again changed nothing. When set_protection commits pages Wine has as uncommitted,
# a page the query cannot see gets flexible memory mapped over it first. Those pages hold no
# data, so the map is fixed; if it fails, the page is unmapped and mapped again.
text=substitute(text,'''    if (!set_vprot( view, base, size, vprot | VPROT_COMMITTED )) return STATUS_ACCESS_DENIED;
    return STATUS_SUCCESS;
}''','''#ifdef __ORBIS__
    if (get_unix_prot( vprot | VPROT_COMMITTED )) pw_commit_backing( base, size, get_unix_prot( vprot | VPROT_COMMITTED ) );
#endif
    if (!set_vprot( view, base, size, vprot | VPROT_COMMITTED )) return STATUS_ACCESS_DENIED;
    return STATUS_SUCCESS;
}''','virtual.c')
text=substitute(text,'''/***********************************************************************
 *           set_protection
''','''#ifdef __ORBIS__
/* OrbisDesk W175: W174's log: the flexible memory budget, not a leak. During the race the free
 * flexible memory moved between ~80 and ~170 MB; at the end SuperMarioKart committed 25 more
 * 3 MiB heap blocks without freeing and the last one got committed with 1 MB left
 * (flexible_free=1048576), so its pages were never there. The title has ~400 MB of flexible
 * memory and ~4.6 GB of free direct memory. A commit of 1 MiB or more now maps direct memory
 * (CPU write-back) over its uncommitted runs. Each run is recorded with its direct memory offset
 * and released when Wine releases or decommits any part of it. If the allocation or the map
 * fails, the commit takes the flexible path as before and the failure is logged.
 * virtual_mutex is held by every caller. */
extern int sceKernelAllocateDirectMemory( long start, long end, size_t size, size_t align, int type, long *offset );
extern int sceKernelMapDirectMemory( void **addr, size_t size, int prot, int flags, long offset, size_t align );
extern int sceKernelReleaseDirectMemory( long offset, size_t size );
extern size_t sceKernelGetDirectMemorySize( void );
/* flexible reserve: 32768 records (was 8192): small commits take direct memory too once the flexible pool is
 * low (pw_flexible_low), one record per run of 16 KiB pages. */
static struct pw_direct { char *base; size_t size; long offset; } pw_directs[32768];
static unsigned int pw_direct_count;

/* OrbisDesk (docs/SEAMONKEY_FLEXIBLE_MEMORY.md): SeaMonkey's heavy pages ran the title's flexible memory dry (W224/W225:
 * "commit_backing ... flexible map=0x80020016", then "map_view anon mmap error Invalid argument" and
 * a NULL write in ucrtbase). The pool is ~390 MB for the whole title, and Wine's libc, wineserver
 * and Mesa can only use it. Below PW_FLEXIBLE_RESERVE free, Wine's commits and views of any size
 * take direct memory (~4.6 GB), so the rest stays for what has no other memory. One query of the
 * kernel per call. */
#define PW_FLEXIBLE_RESERVE (64u << 20)
static int pw_flexible_low(void)
{
    extern int sceKernelAvailableFlexibleMemorySize( size_t *size );
    static unsigned int logged;
    size_t flexible = 0;

    if (sceKernelAvailableFlexibleMemorySize( &flexible ) || flexible >= PW_FLEXIBLE_RESERVE) return 0;
    if (logged++ < 8)
        ERR( "PWVM flexible low: %zu bytes free, under the %u reserve; direct memory instead (%u)\\n",
             flexible, PW_FLEXIBLE_RESERVE, logged );
    return 1;
}

/* OrbisDesk W220, a diagnostic: C:\\orbis\\nodirect.txt turns direct memory off for the title, so
 * every commit takes the flexible path as before W175 (W217/W218: SeaMonkey and Pale Moon ran on
 * freed memory; mozjemalloc's 1 MiB chunks are direct memory). Read once. */
static int pw_direct_disabled(void)
{
    static int disabled = -1;

    if (disabled < 0)
    {
        char path[512];
        struct stat st;

        snprintf( path, sizeof(path), "%s/drive_c/orbis/nodirect.txt", config_dir );
        disabled = !stat( path, &st );
        if (disabled) ERR( "PWVM direct memory off (%s)\\n", path );
    }
    return disabled;
}

/* run-0071 (PEAK, Unity 6): Level_131 loaded with 256 MB free, then RADV asked nine times for 19 MB of direct memory
 * and was refused; OrbisDesk's native heap could not get a 32 MB block either, and pipeline creation faulted. The free
 * memory was in pieces of about 16 KiB. Wine's commits (many small ones once the flexible pool is low) and RADV's
 * buffers took direct memory from the same place, the lowest free address, so Wine's pages ended up spread between
 * the GPU's buffers. Wine's commits now look above PW_DIRECT_FLOOR first (the upper two
 * thirds of direct memory) and take the whole range only when nothing there fits; RADV, the audio sink and the
 * Steam overlay still search from the bottom, so their buffers find the low third without Wine's pages in it. */
static int pw_direct_allocate( size_t size, long *offset )
{
    long top = (long)sceKernelGetDirectMemorySize();
    long floor = (top / 3) & ~0x1fffffL;  /* PW_DIRECT_FLOOR, 2 MiB aligned */
    int rc = sceKernelAllocateDirectMemory( floor, top, size, host_page_size, 0 /* WB_ONION */, offset );

    if (rc) rc = sceKernelAllocateDirectMemory( 0, top, size, host_page_size, 0 /* WB_ONION */, offset );
    return rc;
}

static unsigned int pw_direct_quiet;  /* pw_direct_map_pieces: a piece that fails is not logged */

/* run-0056 (PEAK, Unity 6): decommits keep their direct memory (pw_decommit_host, the flexible reserve), and Unity
 * decommits far more than it releases. Leaving the Airport scene freed ~225 MB inside Unity without a byte coming
 * back; loading the next level then found no direct memory ("direct map ... failed rc=0x80020023", EAGAIN), no
 * flexible memory either, and faulted in a new 4 MiB allocator block. When an allocation fails, the direct memory
 * under host pages Wine has as uncommitted (kept by decommits) is given back (pw_rereserve, as a release does) and
 * the allocation is tried again. Only during a commit (pw_commit_backing, the path that failed): pages of that commit are
 * left alone, since its runs are mapped before Wine marks them committed, and the other callers of pw_direct_map (new
 * views, the high-address fallback) never reclaim. Until memory runs out nothing changes, so mozjemalloc's
 * decommit/commit (SeaMonkey) keeps its direct memory as before. virtual_mutex is held by every caller.
 * pw_direct_release logs a release the kernel refuses; the count of those is in the reclaim line, and the retry's own
 * result decides, so a reclaim that frees nothing still ends in the usual "direct map ... failed" line. */
static void pw_rereserve( void *addr, size_t size );
static unsigned int pw_direct_kept;     /* decommits that kept direct memory since the last reclaim */
static char *pw_commit_lo, *pw_commit_hi;  /* the commit in progress (pw_commit_backing); NULL outside one */
static unsigned int pw_direct_release_failures;  /* sceKernelReleaseDirectMemory refusals (pw_direct_release) */

static unsigned int pw_direct_reclaim_quiet;  /* 06.95: set by pw_direct_reclaim_all, which logs once itself */
static size_t pw_direct_reclaim( size_t want )
{
    static unsigned int logged;
    static struct { char *base; size_t size; } runs[4096];  /* run-0071: 1024 runs of ~16 KiB were only 16 MB */
    unsigned int count = 0, i, records = pw_direct_count, refused = pw_direct_release_failures;
    size_t freed = 0;

    if (!pw_commit_hi) return 0;    /* not inside a commit: the view and high-address paths do not reclaim */
    if (!pw_direct_kept) return 0;  /* nothing kept since the last time: no scan for each failing page */
    pw_direct_kept = 0;
    for (i = 0; i < pw_direct_count && count < ARRAY_SIZE(runs); i++)
    {
        char *p = pw_directs[i].base, *end = p + pw_directs[i].size, *run = NULL;

        for (;; p += host_page_size)
        {
            BOOL kept = p < end && !(p < pw_commit_hi && p + host_page_size > pw_commit_lo) &&
                        !(get_host_page_vprot( p ) & VPROT_COMMITTED);
            if (kept && !run) run = p;
            if (!kept && run)
            {
                runs[count].base = run;
                runs[count].size = p - run;
                freed += p - run;
                run = NULL;
                if (++count == ARRAY_SIZE(runs)) break;
            }
            if (p >= end) break;
        }
    }
    /* collected first: pw_rereserve (pw_direct_release) reorders and splits the records */
    for (i = 0; i < count; i++) pw_rereserve( runs[i].base, runs[i].size );
    if (count == ARRAY_SIZE(runs)) pw_direct_kept = 1;  /* more may be left for the next failure */
    if (!pw_direct_reclaim_quiet && logged++ < 16)
        ERR( "PWVM direct reclaim want=%#zx kept=%#zx runs=%u records %u->%u release_refused=%u\\n", want, freed,
             count, records, pw_direct_count, pw_direct_release_failures - refused );
    return pw_direct_release_failures == refused ? freed : 0;  /* a refused release: no retry on uncertain memory */
}

/* OrbisDesk 06.95: before explorer starts a program (NtSetInformationProcess class 1101, tools/patch-explorer-open.py),
 * give back the direct memory every decommit kept, not only when one of Wine's commits fails. A game that ended left
 * its heaps' decommitted pages holding direct memory, which only Wine's own failing commits took back: RADV's buffers
 * (Skyrim SE after seven programs in one session, run-0540: "radv/ps4: allocating 33554432 bytes of direct memory
 * failed") and the next program found less each time, 0.9 GB after Skyrim alone (run-0544). With virtual_mutex held
 * no commit is in progress, so every kept page may go; the reclaim's own limit of 4096 runs is taken in rounds. */
__attribute__((visibility("default"))) void pw_direct_reclaim_all( void )
{
    extern int pw_wine_memory_info( unsigned long long *total, unsigned long long *available );
    unsigned long long total = 0, free_before = 0, free_after = 0, wine_before, wine_after;
    unsigned int runs_before, runs_after, rounds = 0;
    size_t freed = 0, got;
    sigset_t sigset;

    pw_wine_memory_info( &total, &free_before );
    server_enter_uninterrupted_section( &virtual_mutex, &sigset );
    wine_before = 0;
    for (runs_before = 0; runs_before < pw_direct_count; runs_before++) wine_before += pw_directs[runs_before].size;
    pw_commit_lo = pw_commit_hi = (char *)1;  /* no commit in progress: no page is left alone */
    pw_direct_reclaim_quiet = 1;
    do
    {
        pw_direct_kept = 1;  /* scan even when no decommit was counted since the last reclaim */
        got = pw_direct_reclaim( 0 );
        freed += got;
    } while (got && pw_direct_kept && ++rounds < 64);
    pw_direct_reclaim_quiet = 0;
    pw_commit_lo = pw_commit_hi = NULL;
    wine_after = 0;
    for (runs_after = 0; runs_after < pw_direct_count; runs_after++) wine_after += pw_directs[runs_after].size;
    server_leave_uninterrupted_section( &virtual_mutex, &sigset );
    pw_wine_memory_info( &total, &free_after );
    ERR( "PWVM launch_reclaim freed=%zu rounds=%u wine_direct=%llu->%llu runs=%u->%u free=%llu->%llu total=%llu\\n",
         freed, rounds + 1, wine_before, wine_after, runs_before, runs_after, free_before, free_after, total );
}

static int pw_direct_map( char *addr, size_t size, int unix_prot )
{
    static unsigned int logged;
    long offset = 0;
    void *at = addr;
    int rc;

    if (pw_direct_disabled()) return -1;  /* W220: the flexible path takes it, unlogged */

    if (pw_direct_count == ARRAY_SIZE(pw_directs)) rc = -1;
    else
    {
        rc = pw_direct_allocate( size, &offset );  /* run-0071: above a third first */
        if (rc && pw_direct_reclaim( size ))  /* run-0056: give back what decommits kept, then once more */
        {
            static unsigned int retries;
            int first = rc;

            rc = pw_direct_allocate( size, &offset );
            if (retries++ < 16)
                ERR( "PWVM direct reclaim retry %p size=%#zx first rc=%#x, now rc=%#x\\n", addr, size, first, rc );
        }
    }
    if (!rc && pw_direct_count == ARRAY_SIZE(pw_directs))
    {
        /* run-0056: a reclaim that split records filled the table; no record, no mapping */
        sceKernelReleaseDirectMemory( offset, size );
        rc = -1;
    }
    if (!rc)
    {
        /* W176: direct memory keeps what was there before, and Windows hands out committed
         * memory zeroed: W175's SuperMarioKart parsed a .x file out of a fresh block and failed
         * ("Array cannot be used to specify variable array size"). Mapped read/write, zeroed
         * here; set_protection then applies the protection asked for. */
        rc = sceKernelMapDirectMemory( &at, size, PROT_READ | PROT_WRITE, 0x10 /* MAP_FIXED */, offset, host_page_size );
        if (!rc && at != addr) rc = -2;
        if (rc) sceKernelReleaseDirectMemory( offset, size );
        else memset( addr, 0, size );
    }
    if (rc)
    {
        if (!pw_direct_quiet && logged++ < 32)
            ERR( "PWVM direct map %p-%p failed rc=%#x at=%p entries=%u; flexible path\\n",
                 addr, addr + size, rc, at, pw_direct_count );
        return rc;
    }
    pw_directs[pw_direct_count].base = addr;
    pw_directs[pw_direct_count].size = size;
    pw_directs[pw_direct_count].offset = offset;
    pw_direct_count++;
    return 0;
}

/* Give back the direct memory under [start, start + size). Called before Wine unmaps or
 * re-reserves the range; a record that covers more than the range keeps the rest. */
static void pw_direct_release( void *start, size_t size )
{
    char *lo = start, *hi = lo + size;
    unsigned int i = 0;

    while (i < pw_direct_count)
    {
        struct pw_direct *d = &pw_directs[i];
        char *a = d->base, *b = d->base + d->size;
        char *cut_lo = a > lo ? a : lo, *cut_hi = b < hi ? b : hi;
        int rc;

        if (cut_lo >= cut_hi) { i++; continue; }
        rc = sceKernelReleaseDirectMemory( d->offset + (cut_lo - a), cut_hi - cut_lo );
        if (rc)
        {
            pw_direct_release_failures++;  /* run-0056: pw_direct_reclaim reports and does not retry on it */
            ERR( "PWVM direct release %p-%p failed rc=%#x\\n", cut_lo, cut_hi, rc );
        }
        if (cut_lo > a && cut_hi < b && pw_direct_count < ARRAY_SIZE(pw_directs))
        {
            /* the middle went: keep the tail as a new record and the head in this one */
            pw_directs[pw_direct_count].base = cut_hi;
            pw_directs[pw_direct_count].size = b - cut_hi;
            pw_directs[pw_direct_count].offset = d->offset + (cut_hi - a);
            pw_direct_count++;
            d->size = cut_lo - a;
            i++;
        }
        else if (cut_lo > a) { d->size = cut_lo - a; i++; }
        else if (cut_hi < b)
        {
            d->offset += cut_hi - a;
            d->base = cut_hi;
            d->size = b - cut_hi;
            i++;
        }
        else *d = pw_directs[--pw_direct_count];
    }
}

/* OrbisDesk alpha-1 (run-0185): the direct memory Wine's commits hold now, for win32u's guest memory lines
 * (tools/build-win32u-ps4.py). A terminated guest's large commits stay until their range is released. */
__attribute__((visibility("default"))) unsigned long long pw_vm_direct_bytes( unsigned int *runs )
{
    unsigned long long bytes = 0;
    unsigned int i;

    mutex_lock( &virtual_mutex );
    for (i = 0; i < pw_direct_count; i++) bytes += pw_directs[i].size;
    *runs = pw_direct_count;
    mutex_unlock( &virtual_mutex );
    return bytes;
}

/* run-0071: a commit run that does not fit in one piece of direct memory was committed page by page (16 KiB
 * each, flexible memory first and then direct), which used up the free pieces of every size and left the GPU none
 * large enough. It is now mapped in the largest pieces that fit, halving down to PW_DIRECT_PIECE_MIN; only the part
 * no piece of that size covers is left to the page path. Each piece is its own record. Returns 0 when it all fit. */
#define PW_DIRECT_PIECE_MIN 0x40000u  /* 256 KiB */
static int pw_direct_map_pieces( char *addr, size_t size, int unix_prot )
{
    static unsigned int logged;
    size_t done = 0, piece = (size / 2) & ~(size_t)host_page_mask;
    unsigned int pieces = 0;
    int rc = pw_direct_map( addr, size, unix_prot );

    if (!rc || size <= PW_DIRECT_PIECE_MIN) return rc;
    if (piece < PW_DIRECT_PIECE_MIN) piece = PW_DIRECT_PIECE_MIN;
    pw_direct_quiet++;
    while (done < size)
    {
        size_t len = size - done < piece ? size - done : piece;

        if (!(rc = pw_direct_map( addr + done, len, unix_prot )))
        {
            done += len;
            pieces++;
            continue;  /* the same size again: what fit once may fit twice */
        }
        if (piece == PW_DIRECT_PIECE_MIN) break;
        piece = (piece / 2) & ~(size_t)host_page_mask;
        if (piece < PW_DIRECT_PIECE_MIN) piece = PW_DIRECT_PIECE_MIN;
    }
    pw_direct_quiet--;
    if (logged++ < 16)
        ERR( "PWVM direct pieces %p size=%#zx: %u pieces cover %#zx, smallest tried %#zx%s\\n", addr, size, pieces, done,
             piece, rc ? "; the rest takes the page path" : "" );
    return rc;
}

/* OrbisDesk W172: see tools/build-audio-ps4.py. virtual_mutex is held by the caller.
 * A commit of 1 MiB or more takes direct memory (W175, pw_direct_map). Otherwise, and when that
 * fails, each page Wine has as uncommitted is checked: a page counts as backed only when the region
 * the kernel reports contains it and is committed (flags bit 4; a query also succeeds for an
 * address outside any region, reporting the next one), a reservation that contains it is left to
 * pw_wine_memory_protect, and any other page gets flexible memory mapped over it. */
static void pw_commit_backing( void *base, size_t size, int unix_prot )
{
    extern int sceKernelVirtualQuery( const void *addr, int flags, void *info, size_t size );
    extern int sceKernelMapFlexibleMemory( void **addr, size_t size, int prot, int flags );
    extern int sceKernelMunmap( void *addr, size_t size );
    struct { void *start, *end; long offset; int prot, type; unsigned char flags; char name[32]; } info;
    char *page = ROUND_ADDR( base, host_page_mask );
    char *end = (char *)ROUND_SIZE( 0, (char *)base + size, host_page_mask );

    pw_commit_lo = page;  /* run-0056: pw_direct_reclaim leaves this commit's pages alone */
    pw_commit_hi = end;
    if (size >= 0x100000 || pw_flexible_low())  /* flexible reserve: any size once the flexible pool is low */
    {
        unsigned int runs = 0, run_failures = 0;
        char *p, *run = NULL, *region_lo = NULL, *region_hi = NULL;
        BOOL region_direct = FALSE;
        for (p = page; ; p += host_page_size)
        {
            BOOL open = p < end && !(get_host_page_vprot( p ) & VPROT_COMMITTED);
            /* flexible reserve: a page decommitted inside direct memory keeps it (pw_decommit_host); a run is
             * mapped only over pages without it. One query per kernel region. */
            if (open && (p < region_lo || p >= region_hi))
            {
                memset( &info, 0, sizeof(info) );
                if (!sceKernelVirtualQuery( p, 0, &info, sizeof(info) ) &&
                    (char *)info.start <= p && p < (char *)info.end)
                {
                    region_lo = info.start;
                    region_hi = info.end;
                    region_direct = (info.flags & 0x2) != 0;
                }
                else
                {
                    region_lo = p;
                    region_hi = p + host_page_size;
                    region_direct = FALSE;
                }
            }
            if (open && region_direct) open = FALSE;
            if (open && !run) run = p;
            if (!open && run)
            {
                if (pw_direct_map_pieces( run, p - run, unix_prot )) run_failures++;  /* run-0071 */
                else runs++;
                run = NULL;
            }
            if (p >= end) break;
        }
        if (runs && !run_failures)
        {
            pw_commit_lo = pw_commit_hi = NULL;
            return;
        }
    }
    for (; page < end; page += host_page_size)
    {
        void *at = page;
        int query, map, unmap = 0;

        if (get_host_page_vprot( page ) & VPROT_COMMITTED) continue;
        memset( &info, 0, sizeof(info) );
        query = sceKernelVirtualQuery( page, 0, &info, sizeof(info) );
        if (!query && (char *)info.start <= page && page < (char *)info.end)
        {
            /* W224: W222's fault: commit_reserved maps flexible memory during Wine's mprotect, whose
             * result Wine ignores, so a commit with the title's flexible memory used up left the
             * page without memory. A reservation page is committed here; without flexible memory,
             * with direct memory. Committed and direct pages are already backed (flags bits 4, 1). */
            static unsigned int fallbacks;

            if (info.flags & 0x12) continue;
            map = sceKernelMapFlexibleMemory( &at, host_page_size, unix_prot, 0x10 /* MAP_FIXED */ );
            if (!map && at == page) continue;
            if (!pw_direct_map( page, host_page_size, unix_prot ))
            {
                if (fallbacks++ < 16)
                    ERR( "PWVM commit_backing page=%p flexible map=%#x at=%p; direct memory instead (%u)\\n",
                         page, map, at, fallbacks );
                continue;
            }
            ERR( "PWVM commit_backing page=%p flexible map=%#x at=%p and direct memory failed; no memory\\n",
                 page, map, at );
            continue;
        }
        map = sceKernelMapFlexibleMemory( &at, host_page_size, unix_prot, 0x10 /* MAP_FIXED */ );
        if (map)
        {
            unmap = sceKernelMunmap( page, host_page_size );
            at = page;
            map = sceKernelMapFlexibleMemory( &at, host_page_size, unix_prot, 0x10 );
        }
        if (map || at != page)
            ERR( "PWVM commit_backing page=%p query=%#x region=%p-%p flags=%#x unmap=%#x map=%#x at=%p\\n",
                 page, query, info.start, info.end, info.flags, unmap, map, at );
    }
    pw_commit_lo = pw_commit_hi = NULL;  /* run-0056 */
}

/* OrbisDesk W174: W173's log: the faulting 3 MiB heap block was the last of a long run (2304
 * commits of 0x2F0000, 7.3 GiB committed over the race, with as many frees), each in a region
 * the kernel reports as flexible and uncommitted. Wine gives memory back by mapping PROT_NONE
 * over it with libc mmap, which may keep the flexible memory charged; the budget is ~400 MB.
 * Here the range is unmapped first (pw_wine_memory_release: sceKernelMunmap), which returns the
 * memory, and reserved again through pw_wine_anon_tryfixed (sceKernelReserveVirtualRange), the
 * reservation pw_wine_memory_protect knows how to commit. If either fails, Wine's own PROT_NONE
 * map runs as before and the failure is logged. virtual_mutex is held by the caller. */
/* alpha-4 (05.15 run-0144): munmap and then the fixed reservation left the range free for a moment,
 * and virtual_mutex only holds Wine's threads. A native thread (RADV compiling a pipeline) put its
 * malloc heap in the hole, the reservation failed with EEXIST and the PROT_NONE fallback was mapped
 * over RADV's memory: spirv_to_nir faulted reading b->values inside the range. The range is now
 * replaced without being unmapped first: one fixed reservation without MAP_NO_OVERWRITE, which the
 * kernel swaps in under its own map lock and which gives the replaced pages back as the munmap did;
 * if the kernel refuses, Wine's PROT_NONE map, also in place. Nothing can map there in between. */
static void pw_rereserve( void *addr, size_t size )
{
    extern int pw_ps4_kernel_reserve( void **address, size_t bytes, int flags, size_t alignment );
    static unsigned int logged;
    void *ptr = addr;
    int rc;

    pw_direct_release( addr, size );  /* W175 */
    rc = pw_ps4_kernel_reserve( &ptr, size, 0x10 /* fixed, overwriting */, 0x4000 );
    if (!rc && ptr == addr) return;
    if (logged++ < 32)
        ERR( "PWVM rereserve %p-%p rc=%#x reserve=%p; falling back to a PROT_NONE map in place\\n",
             addr, (char *)addr + size, rc, ptr );
    anon_mmap_fixed( addr, size, PROT_NONE, MAP_NORESERVE );
}

/* OrbisDesk W222: W220's dump (SeaMonkey, direct memory off): the main thread looped without end
 * in PLDHashTable's rehash, every slot of the new calloc'd table reading e5e5e5e5 (mozjemalloc's
 * freed fill). mozjemalloc decommits and commits 4 KiB pages and, as on Windows, counts a page
 * committed again as zeroed. The console's host pages are 16 KiB and decommit_pages gives back only
 * the whole host pages inside the range, so a 4 KiB page decommitted inside a host page kept its
 * contents. Here the committed pages of a decommit that covers only part of a host page are zeroed
 * before the bits are cleared. virtual_mutex is held by the caller. */
static void pw_decommit_partial( char *base, size_t size )
{
    static unsigned int logged;
    char *end = base + size, *last = ROUND_ADDR( end - 1, host_page_mask ), *host;

    for (host = ROUND_ADDR( base, host_page_mask ); host; host = host == last ? NULL : last)
    {
        char *start = host < base ? base : host, *page;
        char *stop = host + host_page_size > end ? end : host + host_page_size;
        int unix_prot = get_unix_prot( get_host_page_vprot( host ) ), restore = 0;
        int writable = (unix_prot & (PROT_READ | PROT_WRITE)) == (PROT_READ | PROT_WRITE);
        unsigned int zeroed = 0;

        if (start == host && stop == host + host_page_size) continue;  /* given back by the caller */
        for (page = start; page < stop; page += page_size)
        {
            if (!(get_page_vprot( page ) & VPROT_COMMITTED)) continue;
            if (!writable)
            {
                if (mprotect( host, host_page_size, PROT_READ | PROT_WRITE ))
                {
                    ERR( "PWVM decommit_partial host=%p mprotect errno %d; old contents stay\\n", host, errno );
                    break;
                }
                writable = restore = 1;
            }
            memset( page, 0, page_size );
            zeroed++;
        }
        if (restore) mprotect( host, host_page_size, unix_prot );
        if (zeroed && logged++ < 8)
            ERR( "PWVM decommit_partial host=%p range=%p-%p zeroed=%u\\n", host, start, stop, zeroed );
    }
}

/* OrbisDesk, flexible reserve: the record of direct memory that contains addr, or NULL; with next, the lowest
 * record start in (addr, limit), or limit. */
static struct pw_direct *pw_direct_find( char *addr, char *limit, char **next )
{
    unsigned int i;

    *next = limit;
    for (i = 0; i < pw_direct_count; i++)
    {
        struct pw_direct *d = &pw_directs[i];
        if (d->base <= addr && addr < d->base + d->size) return d;
        if (d->base > addr && d->base < *next) *next = d->base;
    }
    return NULL;
}

/* OrbisDesk, flexible reserve: whole host pages of a decommit. mozjemalloc (SeaMonkey) maps each 1 MiB chunk
 * committed, which takes direct memory (W184), decommits everything after the chunk's header at once
 * and commits runs of a few pages as it needs them. Giving the direct memory back here
 * (pw_rereserve) left those commits under 1 MiB, so they took flexible memory: the whole malloc
 * heap moved to the ~390 MB pool and a heavy page used it up (W224/W225). Pages under our direct
 * memory now keep it: the 4 KiB pages Wine has committed are zeroed (Windows hands a page committed
 * again out zeroed, W222) and the range becomes PROT_NONE, so an access faults as on Windows. A
 * commit finds them backed (pw_commit_backing: flags bit 1); a release gives the memory back
 * (unmap_area). Other pages are re-reserved as before. virtual_mutex is held by the caller. */
static void pw_decommit_host( char *start, size_t size )
{
    static unsigned int logged, failed;
    char *end = start + size, *p = start;

    while (p < end)
    {
        char *next, *stop, *page;
        struct pw_direct *d = pw_direct_find( p, end, &next );
        int dirty = 0;

        if (!d)
        {
            pw_rereserve( p, next - p );
            p = next;
            continue;
        }
        stop = d->base + d->size < end ? d->base + d->size : end;
        for (page = p; page < stop && !dirty; page += page_size)
            dirty = (get_page_vprot( page ) & VPROT_COMMITTED) != 0;
        if (dirty && mprotect( p, stop - p, PROT_READ | PROT_WRITE ))
        {
            /* not writable: give it back instead, as before the flexible reserve */
            if (failed++ < 8)
                ERR( "PWVM decommit_host %p-%p mprotect errno %d; released instead\\n", p, stop, errno );
            pw_rereserve( p, stop - p );
            p = stop;
            continue;
        }
        if (dirty)
            for (page = p; page < stop; page += page_size)
                if (get_page_vprot( page ) & VPROT_COMMITTED) memset( page, 0, page_size );
        mprotect( p, stop - p, PROT_NONE );
        pw_direct_kept++;  /* run-0056: pw_direct_reclaim may give it back when memory runs out */
        if (logged++ < 8)
            ERR( "PWVM decommit_host %p-%p keeps direct memory (zeroed=%d)\\n", p, stop, dirty );
        p = stop;
    }
}
#endif

/***********************************************************************
 *           set_protection
''','virtual.c')
# W182: a PROT_NONE reservation at any address is a kernel reservation. W180: Pale Moon reserves
# 1 GiB (0x40010000) with nothing mapped, and the console refused that anonymous mmap with EINVAL;
# Pale Moon then stopped on a breakpoint and took the title with it. sceKernelReserveVirtualRange
# holds address space without memory, as pw_wine_anon_tryfixed does for fixed addresses, and
# commits find it the same way. If the kernel refuses, the mmap runs as before. Cyberpunk 2077
# requests 64 GiB and 32 GiB reservations, which the null-address kernel path refuses even though
# fixed reservations at 64 GiB and 128 GiB+64 KiB work. W303 therefore tries monotonically chosen
# fixed high ranges for large reserves before falling back to mmap.
# Large PROT_NONE reservations first retain the normal kernel-chosen placement. If that fails,
# reserve an exact high address. Cyberpunk's Windows 10 path also requests a 2.6 MiB no-access view
# after its 64 GiB and 32 GiB reservations; the console rejects the null-address reserve and mmap,
# then the game dereferences the failed allocation. Extend this fallback to moderate reservations in
# a 64-bit guest, but never give a WOW64 guest an address above its 32-bit user-space limit.
# Later (run-0123) the game reserved 1 MiB and 1.5 MiB views the kernel
# also refused at a kernel-chosen address (rc 0x8002000c) and mmap failed: the high range takes any size now. The
# atomic cursor keeps concurrent allocations disjoint; a failed reservation advances without
# overwriting an existing mapping.
text=substitute(text,'''void *anon_mmap_alloc( size_t size, int prot )
{
    assert( !(size & host_page_mask) );

    return mmap( NULL, size, prot, MAP_PRIVATE | MAP_ANON, -1, 0 );
}''','''#ifdef __ORBIS__
static int pw_direct_map( char *addr, size_t size, int unix_prot );
static uintptr_t pw_anon_high_reserve_cursor = 0x1000000000ULL;
/* the high range's PWVM lines: the first 64 only (a big game reserves thousands of views) */
static LONG pw_high_log_count;
#define PW_HIGH_LOG(...) do { if (__sync_add_and_fetch( &pw_high_log_count, 1 ) <= 64) ERR( __VA_ARGS__ ); } while (0)

static void *pw_anon_reserve_high( size_t size )
{
    extern int pw_ps4_kernel_reserve( void **address, size_t bytes, int flags, size_t alignment );
    extern int pw_ps4_kernel_unmap( void *address, size_t bytes );
    const uintptr_t limit = 0x700000000000ULL;
    uintptr_t step = size + host_page_size;

    if (step < size) return MAP_FAILED;
    for (unsigned int attempt = 0; attempt < 64; attempt++)
    {
        uintptr_t base = __sync_fetch_and_add( &pw_anon_high_reserve_cursor, step );
        void *ptr;
        int rc;

        if (base >= limit || size > limit - base) break;
        ptr = (void *)base;
        rc = pw_ps4_kernel_reserve( &ptr, size, 0x10 | 0x80, host_page_size );
        if (!rc && ptr == (void *)base)
        {
            PW_HIGH_LOG( "PWVM high reserve size %#zx at %p succeeded (attempt %u)\\n", size, ptr, attempt + 1 );
            return ptr;
        }
        if (!rc && ptr)
        {
            int unmap_rc = pw_ps4_kernel_unmap( ptr, size );
            PW_HIGH_LOG( "PWVM high reserve size %#zx requested %p got %p; released rc=%#x\\n",
                 size, (void *)base, ptr, unmap_rc );
        }
        else if (attempt < 8 || !(attempt & 15))
            PW_HIGH_LOG( "PWVM high reserve size %#zx at %p failed rc=%#x (attempt %u)\\n",
                 size, (void *)base, rc, attempt + 1 );
    }
    ERR( "PWVM high reserve exhausted for %#zx bytes\\n", size );
    return MAP_FAILED;
}
#endif

void *anon_mmap_alloc( size_t size, int prot )
{
    assert( !(size & host_page_mask) );

#ifdef __ORBIS__
    if (prot == PROT_NONE)
    {
        extern int pw_ps4_kernel_reserve( void **address, size_t bytes, int flags, size_t alignment );
        /* Placeholder placement is selected by map_view() through Wine's views_tree.
         * Keep this low-level fallback kernel-first for callers outside that path. */
        void *ptr = NULL;
        int rc = pw_ps4_kernel_reserve( &ptr, size, 0, host_page_size );

        if (!rc && ptr) return ptr;
        PW_HIGH_LOG( "PWVM placeholder kernel reserve of %#zx bytes failed rc=%#x; trying high reservation\\n",
                     size, rc );
        if (!is_wow64() && (ptr = pw_anon_reserve_high( size )) != MAP_FAILED)
            return ptr;
        errno = ENOMEM;
        return MAP_FAILED;
    }
    else
    {
        /* Cyberpunk 2077 (05.47 run-0137): with the kernel's range full, the 1 MiB chunk of Wine's page
         * protection table (alloc_pages_vprot, read/write) failed here and the 4 GiB reservation that needed
         * it returned STATUS_NO_MEMORY. Accessible memory then comes from a high reservation backed by
         * zeroed direct memory (pw_direct_map), with the protection asked for. */
        extern int pw_ps4_kernel_unmap( void *address, size_t bytes );
        void *ptr = mmap( NULL, size, prot, MAP_PRIVATE | MAP_ANON, -1, 0 ), *high;

        if (ptr != MAP_FAILED || is_wow64()) return ptr;
        if ((high = pw_anon_reserve_high( size )) != MAP_FAILED)
        {
            if (!pw_direct_map( high, size, prot ))
            {
                if (prot != (PROT_READ | PROT_WRITE)) mprotect( high, size, prot );
                PW_HIGH_LOG( "PWVM anon %#zx bytes prot %#x: direct memory at high %p\\n", size, prot, high );
                return high;
            }
            pw_ps4_kernel_unmap( high, size );
        }
        errno = ENOMEM;
        return MAP_FAILED;
    }
#endif
    return mmap( NULL, size, prot, MAP_PRIVATE | MAP_ANON, -1, 0 );
}''','virtual.c')
# W184: a new view of 1 MiB or more that is committed from the start takes direct memory too.
# W183: Pale Moon, run alone, asked for 8 MiB read/write (0x810000, prot 3); the console refused the
# anonymous mmap with EINVAL and xul then read NULL+0x80. Such a view is now a kernel reservation
# (anon_mmap_alloc with PROT_NONE, W182) and, after the alignment slack is trimmed, direct memory
# zeroed over it (pw_direct_map, as for large commits), released with the view (unmap_area). If
# that fails, the protection change commits flexible memory over the reservation; if that fails
# too, the allocation returns STATUS_NO_MEMORY with a line in the log.
text=substitute(text,'''        size_t unmap_size, view_size = host_size + align_mask + 1;''','''        size_t unmap_size, view_size = host_size + align_mask + 1;
#ifdef __ORBIS__
        int pw_backing_prot = (unix_prot && (view_size >= 0x100000 || pw_flexible_low())) ? unix_prot : 0;  /* flexible reserve */
#endif''','virtual.c')
text=substitute(text,'''            if ((ptr = anon_mmap_alloc( view_size, unix_prot )) == MAP_FAILED)''','''#ifdef __ORBIS__
            if ((ptr = anon_mmap_alloc( view_size, pw_backing_prot ? PROT_NONE : unix_prot )) == MAP_FAILED)
#else
            if ((ptr = anon_mmap_alloc( view_size, unix_prot )) == MAP_FAILED)
#endif''','virtual.c')
text=substitute(text,'''        ptr = unmap_extra_space( ptr, view_size, host_size, align_mask );''','''        ptr = unmap_extra_space( ptr, view_size, host_size, align_mask );
#ifdef __ORBIS__
        if (pw_backing_prot && pw_direct_map( ptr, host_size, pw_backing_prot ) &&
            mprotect( ptr, host_size, pw_backing_prot ))
        {
            ERR( "PWVM view %p-%p (prot %#x) got no memory, errno %d\\n", ptr, (char *)ptr + host_size,
                 pw_backing_prot, errno );
            unmap_area( ptr, host_size );
            return STATUS_NO_MEMORY;
        }
        if (pw_backing_prot && pw_backing_prot != (PROT_READ | PROT_WRITE)) mprotect( ptr, host_size, pw_backing_prot );
#endif''','virtual.c')
# W174: free and decommit return flexible memory (pw_rereserve above; unmap_area comes first in
# virtual.c, so it is declared there).
# W224: an access violation on a page Wine has committed with an access that allows it (W222:
# SeaMonkey's memcpy wrote to a page it had just committed) is logged with the kernel's view.
text=substitute(text,'''    mutex_unlock( &virtual_mutex );
    rec->ExceptionCode = ret;
    return ret;
}''','''#ifdef __ORBIS__
    if (ret == STATUS_ACCESS_VIOLATION && (get_page_vprot( addr ) & VPROT_COMMITTED) &&
        (get_unix_prot( get_page_vprot( addr )) & (err == EXCEPTION_WRITE_FAULT ? PROT_WRITE :
                                                   err == EXCEPTION_EXECUTE_FAULT ? PROT_EXEC : PROT_READ)))
    {
        extern int sceKernelVirtualQuery( const void *addr, int flags, void *info, size_t size );
        extern int sceKernelAvailableFlexibleMemorySize( size_t *size );
        struct { void *start, *end; long offset; int prot, type; unsigned char flags; char name[32]; } info;
        static unsigned int logged;
        size_t flexible = 0;
        int query, avail;

        if (logged++ < 16)
        {
            memset( &info, 0, sizeof(info) );
            query = sceKernelVirtualQuery( page, 0, &info, sizeof(info) );
            avail = sceKernelAvailableFlexibleMemorySize( &flexible );
            ERR( "PWVM fault_committed addr=%p err=%lu vprot=%02x,%02x,%02x,%02x query=%#x region=%p-%p prot=%#x "
                 "flags=%#x flexible_free=%zu (%#x)\\n", addr, (unsigned long)err,
                 get_page_vprot( page ), get_page_vprot( page + 0x1000 ), get_page_vprot( page + 0x2000 ),
                 get_page_vprot( page + 0x3000 ), query, info.start, info.end, info.prot, info.flags, flexible, avail );
        }
    }
#endif
    mutex_unlock( &virtual_mutex );
    rec->ExceptionCode = ret;
    return ret;
}''','virtual.c')
text=substitute(text,'''static void unmap_area( void *start, size_t size )
{''','''#ifdef __ORBIS__
static void pw_rereserve( void *addr, size_t size );
static void pw_direct_release( void *start, size_t size );
#endif
static void unmap_area( void *start, size_t size )
{''','virtual.c')
# W175: a released range gives its direct memory back first (outside reserved areas Wine only
# munmaps, which does not free direct memory).
text=substitute(text,'''    if (!(size = unmap_area_above_user_limit( start, size ))) return;

    end = (char *)start + size;''','''    if (!(size = unmap_area_above_user_limit( start, size ))) return;
#ifdef __ORBIS__
    pw_direct_release( start, size );
#endif

    end = (char *)start + size;''','virtual.c')
text=substitute(text,'''            anon_mmap_fixed( start, (char *)end - (char *)start, PROT_NONE, MAP_NORESERVE );
            return;''','''#ifdef __ORBIS__
            pw_rereserve( start, (char *)end - (char *)start );
#else
            anon_mmap_fixed( start, (char *)end - (char *)start, PROT_NONE, MAP_NORESERVE );
#endif
            return;''','virtual.c')
text=substitute(text,'''        anon_mmap_fixed( start, (char *)area_end - (char *)start, PROT_NONE, MAP_NORESERVE );''','''#ifdef __ORBIS__
        pw_rereserve( start, (char *)area_end - (char *)start );
#else
        anon_mmap_fixed( start, (char *)area_end - (char *)start, PROT_NONE, MAP_NORESERVE );
#endif''','virtual.c')
text=substitute(text,'''    if (host_start < host_end) anon_mmap_fixed( host_start, host_end - host_start, PROT_NONE, 0 );''','''#ifdef __ORBIS__
    pw_decommit_partial( base, size );  /* W222 */
    if (host_start < host_end) pw_decommit_host( host_start, host_end - host_start );  /* flexible reserve */
#else
    if (host_start < host_end) anon_mmap_fixed( host_start, host_end - host_start, PROT_NONE, 0 );
#endif''','virtual.c')
# W303: the high-address fallback for very large PROT_NONE reservations can return a range
# beyond the 34 GiB host allocation cap above. Wine's protection table is sized only to that
# cap, so create_view() asserts while recording the reservation (observed with Cyberpunk's
# 64 GiB reservation at 128 GiB). Grow only the table's index range to the same ceiling as
# pw_anon_reserve_high; keep host_addr_space_limit unchanged for ordinary placement policy.
text=substitute(text,'''    pages_vprot_size = ((size_t)host_addr_space_limit >> page_shift >> pages_vprot_shift) + 1;''','''    {
        size_t pw_vprot_limit = (size_t)host_addr_space_limit;
#ifdef __ORBIS__
        if (pw_vprot_limit < 0x700000000000ULL) pw_vprot_limit = 0x700000000000ULL;
#endif
        pages_vprot_size = (pw_vprot_limit >> page_shift >> pages_vprot_shift) + 1;
    }''','virtual.c')
needle = '''        if ((ptr = map_reserved_area( start, end, host_size, top_down, unix_prot, align_mask )))
        {
            TRACE( "got mem in reserved area %p-%p\\n", ptr, (char *)ptr + size );
            goto done;
        }

        if (start > address_space_start || end < host_addr_space_limit || top_down)'''
replacement = '''        if ((ptr = map_reserved_area( start, end, host_size, top_down, unix_prot, align_mask )))
        {
            TRACE( "got mem in reserved area %p-%p\\n", ptr, (char *)ptr + size );
            goto done;
        }

#ifdef __ORBIS__
        /* run-0493: mmap chose a range overlapping a live Wine placeholder. Choose new
         * placeholders through views_tree so the full range is checked before registration. */
        if (alloc_type & MEM_RESERVE_PLACEHOLDER)
        {
            if (!(ptr = map_free_area( start, end, host_size, top_down,
                                      pw_backing_prot ? PROT_NONE : unix_prot, align_mask )))
                return STATUS_NO_MEMORY;
            TRACE( "PWVM placeholder from free view range %p-%p\\n", ptr, (char *)ptr + size );
            goto done;
        }
#endif

        if (start > address_space_start || end < host_addr_space_limit || top_down)'''
text = substitute(text, needle, replacement, 'virtual.c')
# MEM_REPLACE_PLACEHOLDER may also include MEM_COMMIT. Wine updates its vprot table in
# this branch without going through set_protection(); commit backing here before vprot
# marks the pages committed, otherwise the later protect call skips the Orbis map.
text=substitute(text,'''        view->protect = vprot | VPROT_PLACEHOLDER;
        set_vprot( view, base, size, vprot );''','''#ifdef __ORBIS__
        if (vprot & VPROT_COMMITTED)
        {
            int pw_prot = get_unix_prot( vprot );
            ERR( "PWVM placeholder replacement commit base=%p size=%#zx prot=%#x\\n", base, size, pw_prot );
            if (pw_prot) pw_commit_backing( base, size, pw_prot );
        }
#endif
        view->protect = vprot | VPROT_PLACEHOLDER;
        set_vprot( view, base, size, vprot );''','virtual.c')
# W309 (experimental): free placeholders created by PCSX2's 4 KiB split operations must be
# represented as Windows-page-aligned Wine views even when the Orbis host page is 16 KiB.
# Other view types retain Wine's host-page alignment requirement; mainstream hosts have
# matching 4 KiB host/Windows pages, so the exception has no effect there.
text=substitute(text,'''    assert( !((UINT_PTR)base & host_page_mask) );''','''#ifdef __ORBIS__
    assert( !((UINT_PTR)base & ((vprot & VPROT_FREE_PLACEHOLDER) ? page_mask : host_page_mask)) );
#else
    assert( !((UINT_PTR)base & host_page_mask) );
#endif''','virtual.c')
# W310: permit section replacement of a Windows-page-aligned placeholder even when its
# address is not host-page-aligned. Wine's logical view tree owns the subpage; the host
# mapping path still validates and reports whether it can represent the backing safely.
unaligned_guard = '''    if ((UINT_PTR)*addr_ptr & host_page_mask)
    {
        ERR( "unaligned placeholder at %p\\n", *addr_ptr );
        return STATUS_MAPPED_ALIGNMENT;
    }'''
unaligned_replace = '''    if ((UINT_PTR)*addr_ptr & host_page_mask)
    {
#ifdef __ORBIS__
        /* PCSX2 Fastmem replaces Windows-page placeholders at 4 KiB granularity. */
        if (alloc_type & MEM_REPLACE_PLACEHOLDER)
            ERR( "PWVM Fastmem subpage section replace addr=%p size=%#zx\\n", *addr_ptr, *size_ptr );
        else
#endif
        {
            ERR( "unaligned placeholder at %p\\n", *addr_ptr );
            return STATUS_MAPPED_ALIGNMENT;
        }
    }'''
unaligned_guard_count = text.count(unaligned_guard)
if unaligned_guard_count != 2:
    raise SystemExit(f'Unexpected context in NtMapViewOfSection variants: found {unaligned_guard_count} alignment guards')
# Wine has the same host-page guard in both NtMapViewOfSection and
# NtMapViewOfSectionEx. Apply the Orbis-only replacement rule to both.
text = text.replace(unaligned_guard, unaligned_replace)
# Capture the exact view pair that trips Wine's overlap invariant on the console.
text = substitute(text, '''        TRACE( "overlapping view %p-%p for %p-%p\\n",
               view->base, (char *)view->base + view->size, base, (char *)base + size );
        assert( view->protect & VPROT_SYSTEM );''', '''        TRACE( "overlapping view %p-%p for %p-%p\\n",
               view->base, (char *)view->base + view->size, base, (char *)base + size );
#ifdef __ORBIS__
        ERR( "PWVM create_view overlap new=%p-%p prot=%#x old=%p-%p prot=%#x\\n",
             base, (char *)base + size, vprot, view->base, (char *)view->base + view->size, view->protect );
#endif
        assert( view->protect & VPROT_SYSTEM );''', 'virtual.c')
# W308 (experimental): PCSX2 Fastmem splits a host-aligned 16 KiB placeholder at 4 KiB
# boundaries. Wine tracks placeholders at Windows-page granularity, while Orbis mmap can
# replace only 16 KiB host pages. Permit 4 KiB split edges and round the remap below. This can
# replace adjacent 4 KiB aliases in a host page; the PCSX2 test determines whether its mapping
# sequence safely recreates them.
text=substitute(text,'''        if ((UINT_PTR)base & host_page_mask ||
            ((size & host_page_mask) && base + size != (char *)view->base + view->size))''','''#ifdef __ORBIS__
        if (0)
#else
        if ((UINT_PTR)base & host_page_mask ||
            ((size & host_page_mask) && base + size != (char *)view->base + view->size))
#endif''','virtual.c')
text=substitute(text,'''        status = remove_pages_from_view( view, base, size );''','''#ifdef __ORBIS__
        if (((UINT_PTR)base & host_page_mask) || (size & host_page_mask))
            ERR( "PWVM Fastmem placeholder subpage split base=%p size=%#zx view=%p-%p\\n",
                 base, size, view->base, (char *)view->base + view->size );
#endif
        status = remove_pages_from_view( view, base, size );''','virtual.c')
text=substitute(text,'''    anon_mmap_fixed( view->base, ROUND_SIZE( 0, view->size, host_page_mask ), PROT_NONE, 0 );''','''#ifdef __ORBIS__
    {
        char *host_base = ROUND_ADDR( view->base, host_page_mask );
        size_t host_size = ROUND_SIZE( view->base, view->size, host_page_mask );
        if (host_size != view->size || host_base != view->base)
            ERR( "PWVM Fastmem host-page remap view=%p size=%#zx map=%p size=%#zx\\n",
                 view->base, view->size, host_base, host_size );
        anon_mmap_fixed( host_base, host_size, PROT_NONE, 0 );
    }
#else
    anon_mmap_fixed( view->base, ROUND_SIZE( 0, view->size, host_page_mask ), PROT_NONE, 0 );
#endif''','virtual.c')
selected=work/'virtual.c';selected.write_text(text)
obj=work/'virtual.o'
command=[str(selected) if arg==str(original) else str(obj) if arg==str(ROOT/'build/wine-boot/virtual.o') else arg
         for arg in entry['command']]
if str(obj) not in command or str(selected) not in command:raise SystemExit('virtual.o recipe changed')
with (work/'virtual.log').open('w') as log:
    run=subprocess.run(command,cwd=UNIX,stdout=log,stderr=subprocess.STDOUT)
if run.returncode:raise SystemExit('cannot compile virtual.c; see '+str(work/'virtual.log'))
report['objects']['virtual']={'object':str(obj.relative_to(ROOT)),'sha256':sha(obj),
                              'original_source_sha256':sha(original),'source_sha256':sha(selected)}
report['builder_sha256']=sha(pathlib.Path(__file__))
(work/'report.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps({k:v['sha256'] for k,v in report['objects'].items()}))
