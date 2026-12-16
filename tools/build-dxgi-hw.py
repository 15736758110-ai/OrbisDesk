#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Build the hardware variant of Wine's dxgi.dll, 64-bit (PE64) and 32-bit (PE32).

W192. Same method as build-ddraw-hw.py: the pinned sources are copied to an overlay and revised
there; each revised object is compiled with the exact command the pinned Wine build uses (taken
from `make -n`), only with the overlay source and a separate output.

Explorer and every 64-bit guest in its process load Wine's builtin dxgi (W190,
AppDefaults\\explorer.exe "dxgi"="builtin"): the Khronos loader, MangoHud and Gecko use it, and a
process holds one dxgi.dll. Direct3D 10/11 is DXVK's, and DXVK 2.x devices no longer offer the
interface Wine's factory creates swap chains with (IWineDXGISwapChainFactory): W189's
d3d11test64 failed with "This is not the device we're looking for". For a device that is neither
wined3d's nor a D3D12 queue, the factory now creates the swap chain through DXVK's own dxgi,
staged as system32\\dxvk_dxgi.dll so it can sit beside Wine's (tools/build-wine-hardware.py).
Alpha-4: CheckInterfaceSupport for the Direct3D 10 interfaces is answered by DXVK's adapter when
wined3d (no3d in the 64-bit world) is below feature level 10; SDL3's D3D12 GPU device needs it.
05.90 (Far Cry 3 DX11): the same holds for 32-bit guests. They run in explorer's 32-bit world, which
loads Wine's i386 dxgi as builtin like the 64-bit side, while d3d10core/d3d11 are DXVK's x32
(syswow64): farcry3_d3d11.exe looped on "This is not the device we're looking for" (W303 05.90
run-0106/run-0107). The same revised sources are built for i386-windows too, and DXVK's x32
dxgi.dll is staged as syswow64\dxvk_dxgi.dll.
"""
import hashlib,json,pathlib,shutil,subprocess
ROOT=pathlib.Path(__file__).resolve().parents[1]
SOURCE=ROOT/'.deps/wine/source';BUILD=ROOT/'.deps/wine/runtime/build'
overlay=ROOT/'.deps/wine/dxgi-hw-overlay';work=ROOT/'build/dxgi-hw';out=ROOT/'out/dxgi-hw'
UNITS=('factory','adapter')
# (Wine build arch, output beside out/; the 64-bit path stays where its consumers read it)
ARCHES=(('x86_64-windows','dxgi.dll'),('i386-windows','i386/dxgi.dll'))
def sha(path):return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()
commit=subprocess.check_output(['git','-C',str(SOURCE),'rev-parse','HEAD'],text=True).strip()
if commit!=json.loads((ROOT/'sources.lock.json').read_text())['sources']['wine']['commit']:
    raise SystemExit('Wine source is not the pinned revision')
if overlay.exists():shutil.rmtree(overlay)
shutil.copytree(SOURCE/'dlls/dxgi',overlay)
for folder in (work,out):folder.mkdir(parents=True,exist_ok=True)
revisions=[]
def revise(path,old,new,why):
    target=overlay/path;text=target.read_text()
    if text.count(old)!=1:raise SystemExit('Unexpected context in '+path+': '+old[:60])
    target.write_text(text.replace(old,new));revisions.append({'path':path,'why':why})

revise('factory.c','''static HRESULT STDMETHODCALLTYPE dxgi_factory_CreateSwapChainForHwnd(IWineDXGIFactory *iface,''','''/* OrbisDesk W192: a swap chain for a DXVK device, through DXVK's dxgi (system32\\\\dxvk_dxgi.dll,
 * tools/build-dxgi-hw.py). The output is Wine's object, which DXVK's factory cannot use; Wine's
 * own path ignores it as well. */
static HRESULT dxgi_dxvk_swapchain(IUnknown *device, HWND window, const DXGI_SWAP_CHAIN_DESC1 *desc,
        const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen_desc, IDXGISwapChain1 **swapchain)
{
    static HRESULT (WINAPI *create_factory)(UINT flags, REFIID iid, void **factory);
    static LONG logged;
    IDXGIFactory2 *factory;
    HMODULE module;
    HRESULT hr;

    if (!create_factory)
    {
        if (!(module = LoadLibraryW(L"dxvk_dxgi.dll")))
        {
            ERR("PWDXGI dxvk_dxgi.dll did not load, error %lu.\\n", GetLastError());
            return DXGI_ERROR_UNSUPPORTED;
        }
        if (!(create_factory = (void *)GetProcAddress(module, "CreateDXGIFactory2")))
        {
            ERR("PWDXGI dxvk_dxgi.dll has no CreateDXGIFactory2.\\n");
            return DXGI_ERROR_UNSUPPORTED;
        }
    }
    if (FAILED(hr = create_factory(0, &IID_IDXGIFactory2, (void **)&factory)))
    {
        ERR("PWDXGI DXVK factory failed, hr %#lx.\\n", hr);
        return hr;
    }
    hr = IDXGIFactory2_CreateSwapChainForHwnd(factory, device, window, desc, fullscreen_desc, NULL, swapchain);
    IDXGIFactory2_Release(factory);
    if (FAILED(hr)) ERR("PWDXGI DXVK swap chain for window %p failed, hr %#lx.\\n", window, hr);
    else if (!InterlockedExchange(&logged, 1)) ERR("PWDXGI swap chain through DXVK's dxgi for window %p.\\n", window);
    return hr;
}

static HRESULT STDMETHODCALLTYPE dxgi_factory_CreateSwapChainForHwnd(IWineDXGIFactory *iface,''','Swap chain helper through DXVK dxgi.')
revise('factory.c','''        ID3D12CommandQueue_Release(command_queue);
        return hr;
    }

    ERR("This is not the device we're looking for.\\n");
    return DXGI_ERROR_UNSUPPORTED;
}''','''        ID3D12CommandQueue_Release(command_queue);
        return hr;
    }

    /* OrbisDesk W192: a DXVK Direct3D 10/11 device */
    return dxgi_dxvk_swapchain(device, window, desc, fullscreen_desc, swapchain);
}''','Devices that are not wined3d or D3D12 go to DXVK dxgi.')
revise('factory.c','''    if (SUCCEEDED(IUnknown_QueryInterface(device, &IID_ID3D12CommandQueue, (void **)&command_queue)))
    {
        hr = d3d12_swapchain_create(iface, command_queue, window, desc, fullscreen_desc, swapchain);''','''    /* OrbisDesk alpha-4: a vkd3d-proton queue (a game's own d3d12.dll/d3d12core.dll, VF3 recomp)
     * offers DXVK's IDXGIVkSwapChainFactory, not Wine vkd3d's internals: d3d12_swapchain_create()
     * would read it through wined3d's vkd3d and fault (W303 05.00 run-0060, wined3d.dll+15fc60
     * under DXGI.DLL+7190). DXVK's dxgi is the factory that queue is made for. Wine's own
     * d3d12.dll does not offer the interface and keeps the path below. */
    {
        static const GUID iid_dxgi_vk_swapchain_factory =
                {0xe7d6c3ca, 0x23a0, 0x4e08, {0x9f, 0x2f, 0xea, 0x52, 0x31, 0xdf, 0x66, 0x33}};
        IUnknown *vk_factory;

        if (SUCCEEDED(IUnknown_QueryInterface(device, &iid_dxgi_vk_swapchain_factory, (void **)&vk_factory)))
        {
            IUnknown_Release(vk_factory);
            return dxgi_dxvk_swapchain(device, window, desc, fullscreen_desc, swapchain);
        }
    }

    if (SUCCEEDED(IUnknown_QueryInterface(device, &IID_ID3D12CommandQueue, (void **)&command_queue)))
    {
        hr = d3d12_swapchain_create(iface, command_queue, window, desc, fullscreen_desc, swapchain);''','vkd3d-proton D3D12 queues go to DXVK dxgi.')

# Alpha-4 (Virtua Fighter 3 Recomp, SDL3 GPU on D3D12): SDL reads the driver version with
# IDXGIAdapter::CheckInterfaceSupport(IDXGIDevice), as Windows answers it for any Direct3D 10 adapter. Wine's
# adapter answers from wined3d, which in the 64-bit world is no3d (native/wine_hardware.c, WINE_D3D_CONFIG
# renderer=no3d), feature level below 10, so it said DXGI_ERROR_UNSUPPORTED (0x887A0004) and SDL gave up on
# D3D12. Direct3D 10/11 here are DXVK's (native d3d10core/d3d11), so DXVK's adapter of the same ordinal answers
# (S_OK, and the UMD version DXVK gives: it has none of the Windows driver's).
revise('adapter.c','''static HRESULT STDMETHODCALLTYPE dxgi_adapter_CheckInterfaceSupport(IWineDXGIAdapter *iface,
        REFGUID guid, LARGE_INTEGER *umd_version)
{''','''/* OrbisDesk alpha-4: Direct3D 10/11 are DXVK's (tools/build-dxgi-hw.py); its adapter answers */
static HRESULT dxgi_dxvk_check_interface_support(UINT ordinal, REFGUID guid, LARGE_INTEGER *umd_version)
{
    static HRESULT (WINAPI *create_factory)(UINT flags, REFIID iid, void **factory);
    IDXGIFactory1 *factory;
    IDXGIAdapter1 *adapter;
    HMODULE module;
    HRESULT hr;

    if (!create_factory)
    {
        if (!(module = LoadLibraryW(L"dxvk_dxgi.dll")))
        {
            ERR("PWDXGI dxvk_dxgi.dll did not load, error %lu.\\n", GetLastError());
            return DXGI_ERROR_UNSUPPORTED;
        }
        if (!(create_factory = (void *)GetProcAddress(module, "CreateDXGIFactory2")))
        {
            ERR("PWDXGI dxvk_dxgi.dll has no CreateDXGIFactory2.\\n");
            return DXGI_ERROR_UNSUPPORTED;
        }
    }
    if (FAILED(hr = create_factory(0, &IID_IDXGIFactory1, (void **)&factory)))
    {
        ERR("PWDXGI DXVK factory failed, hr %#lx.\\n", hr);
        return DXGI_ERROR_UNSUPPORTED;
    }
    if (SUCCEEDED(hr = IDXGIFactory1_EnumAdapters1(factory, ordinal, &adapter)))
    {
        hr = IDXGIAdapter1_CheckInterfaceSupport(adapter, guid, umd_version);
        IDXGIAdapter1_Release(adapter);
    }
    else hr = DXGI_ERROR_UNSUPPORTED;
    IDXGIFactory1_Release(factory);
    ERR("PWDXGI CheckInterfaceSupport %s of adapter %u through DXVK's dxgi: hr %#lx, UMD version %s.\\n",
            debugstr_guid(guid), ordinal, hr,
            wine_dbgstr_longlong(SUCCEEDED(hr) && umd_version ? umd_version->QuadPart : 0));
    return hr;
}

static HRESULT STDMETHODCALLTYPE dxgi_adapter_CheckInterfaceSupport(IWineDXGIAdapter *iface,
        REFGUID guid, LARGE_INTEGER *umd_version)
{''','DXVK helper for CheckInterfaceSupport.')
revise('adapter.c','''    if (FAILED(hr))
        return hr;
    if (caps.max_feature_level < WINED3D_FEATURE_LEVEL_10)
        return DXGI_ERROR_UNSUPPORTED;

    if (umd_version)
        *umd_version = adapter_id.driver_version;''','''    /* OrbisDesk alpha-4: a no3d wined3d (64-bit world) is not what implements Direct3D 10 here */
    if (FAILED(hr) || caps.max_feature_level < WINED3D_FEATURE_LEVEL_10)
        return dxgi_dxvk_check_interface_support(adapter->ordinal, guid, umd_version);

    if (umd_version)
        *umd_version = adapter_id.driver_version;''','A wined3d below feature level 10 asks DXVK dxgi for D3D10 interfaces.')

all_commands={};outputs={}
for ARCH,output in ARCHES:
    arch_work=work/ARCH;arch_work.mkdir(parents=True,exist_ok=True)
    dry=subprocess.run(['make','-n']+[f'-W../../source/dlls/dxgi/{u}.c' for u in UNITS]+
                       [f'dlls/dxgi/{ARCH}/dxgi.dll'],cwd=BUILD,capture_output=True,text=True,check=True).stdout
    dry=dry.replace('\\\n',' ')
    commands=[]
    for line in dry.splitlines():
        if 'dlls/dxgi/' not in line:continue
        for u in UNITS:line=line.replace(f'../../source/dlls/dxgi/{u}.c',str(overlay/(u+'.c')))
        # Only the revised units and the link go to arch_work/; the other objects are the pinned build's.
        for name in [u+'.o' for u in UNITS]+['dxgi.dll']:
            line=line.replace(f'dlls/dxgi/{ARCH}/'+name,str(arch_work/name))
        commands.append(line)
    if not all(any(str(overlay/(u+'.c')) in c for c in commands) for u in UNITS) or not any(str(arch_work/'dxgi.dll') in c for c in commands):
        raise SystemExit('make -n did not give the dxgi commands:\n'+dry[-2000:])
    for command in commands:
        run=subprocess.run(command,shell=True,cwd=BUILD,capture_output=True,text=True)
        if run.returncode:raise SystemExit(command[:300]+'\n'+run.stdout+run.stderr)
        if 'warning' in run.stderr:print(run.stderr)
    target=out/output;target.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(arch_work/'dxgi.dll',target)
    all_commands[ARCH]=commands;outputs[ARCH]={'path':output,'sha256':sha(target)}
# 'dxgi' stays the 64-bit entry its consumers read; 'dxgi_i386' is the 32-bit one (05.90)
manifest={'schema_version':2,'wine_commit':commit,'arch':'x86_64-windows','dxgi':outputs['x86_64-windows'],
          'dxgi_i386':outputs['i386-windows'],'revisions':revisions,'commands':all_commands,
          'overlay_sha256':{u+'.c':sha(overlay/(u+'.c')) for u in UNITS},
          'builder_sha256':sha(pathlib.Path(__file__))}
(out/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print(json.dumps({'dxgi':outputs,'revisions':len(revisions)}))
