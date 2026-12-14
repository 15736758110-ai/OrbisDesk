/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ubiorbitapi_r2.dll: OrbisDesk's offline stand-in for Ubisoft's Orbit API r2 (the Uplay-era launcher API
 * Assassin's Creed II resolves by name from <HKLM\SOFTWARE\Ubisoft\Launcher InstallDir>\ubiorbitapi_r2.dll).
 * Clean-room, from the documented interface (docs/UBISOFT_STANDIN.md):
 *  - every MgOrbitdll* export is __cdecl; a listener is a game object whose vtable slot 0 is its one
 *    callback, __thiscall with stack arguments (callee pops);
 *  - successes are delivered from MgOrbitdllUpdate on the game's thread, failures at once, as the
 *    launcher's DLL does;
 *  - StartLauncher answers "attached, keep running" (false); GetLoginDetails gives the Windows user,
 *    an empty password and no CD key; AC2 uses a local OSI mission service; savegames are the launcher's
 *    .save files under %APPDATA%\OrbisDesk\Ubisoft\savegames\<uplay id>. */
#include "ubi_common.h"
#include <stdlib.h>
#include <string.h>
#include "orbit_osi.h"

const char ubi_dll_name[] = "orbit_r2";

typedef unsigned int uint;
#define THISCALL __attribute__((thiscall))
typedef void(THISCALL *login_cb)(void *self, uint request, const char *user, const WCHAR *password, const char *cdkey);
typedef void(THISCALL *list_cb)(void *self, uint request, void *array, uint count);
typedef void(THISCALL *object_cb)(void *self, uint request, uint error, void *object);
typedef void(THISCALL *status_cb)(void *self, uint request, uint value);
typedef void(THISCALL *server_cb)(void *self, uint request, void *pipe);

static void *slot0(void *listener) { return (*(void ***)listener)[0]; }

/* the Orbit error a listener gets: 0 = OK, 3 = failed (every failure, as the launcher's DLL maps them) */
enum { ORBIT_OK = 0, ORBIT_FAILED = 3 };

typedef struct orbit_object { int handle; } orbit_object;   /* a SavegameReader or SavegameWriter */
typedef struct orbit_info { WCHAR name[257]; uint product, id, size; } orbit_info;

enum kind { K_LOGIN, K_READER, K_WRITER, K_LIST, K_REMOVE, K_READ, K_WRITE, K_SERVER };
typedef struct pending {
    struct pending *next;
    enum kind kind;
    uint request, value;
    void *listener;
    int handle;
} pending;

static pending *queue_head, *queue_tail;
static uint counter, uplay_id;
static CRITICAL_SECTION queue_lock;
static char session_byte;   /* every session is this one object: the state is global, as in the launcher's DLL */

static void push(enum kind kind, uint request, void *listener, uint value, int handle)
{
    pending *p = calloc(1, sizeof(*p));
    if (!p) return;
    p->kind = kind;
    p->request = request;
    p->listener = listener;
    p->value = value;
    p->handle = handle;
    EnterCriticalSection(&queue_lock);
    if (queue_tail) queue_tail->next = p;
    else queue_head = p;
    queue_tail = p;
    LeaveCriticalSection(&queue_lock);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
    (void)instance;
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) InitializeCriticalSection(&queue_lock);
    if (reason == DLL_PROCESS_DETACH) osi_stop();
    return TRUE;
}

void *__cdecl MgOrbitdllGetSession(void)
{
    ubi_log("GetSession");
    return &session_byte;
}

void *__cdecl MgOrbitdllGetFakeSession(void)
{
    ubi_log("GetFakeSession (deprecated, none)");
    return NULL;
}

int __cdecl MgOrbitdllStartLauncher(void *session, uint id, uint arg2, const char *language, const char *extra)
{
    (void)session;
    uplay_id = id;
    osi_stop();
    ubi_save_set_game(id);
    ubi_log("StartLauncher uplay_id=%u arg2=%u language=%s extra=%s -> attached (offline)", id, arg2,
            language ? language : "-", extra ? extra : "-");
    counter++;   /* the launcher's DLL spends one request id on its Init */
    return 0;
}

uint __cdecl MgOrbitdllGetRequestUniqueId(void *session)
{
    (void)session;
    return ++counter;
}

const WCHAR *__cdecl MgOrbitdllGetLocText(void *session, const WCHAR *key, const char *language)
{
    (void)session;
    (void)language;
    static const WCHAR empty[] = L"";
    char text[128] = "-";
    if (key) WideCharToMultiByte(CP_UTF8, 0, key, -1, text, sizeof(text) - 1, NULL, NULL);
    ubi_log("GetLocText key=%s -> empty", text);
    return empty;
}

void __cdecl MgOrbitdllGetLoginDetails(void *session, uint request, void *listener)
{
    (void)session;
    ubi_log("GetLoginDetails request=%u", request);
    push(K_LOGIN, request, listener, 0, -1);
}

void __cdecl MgOrbitdllGetNetworkTraffic(void *session, uint request, void *listener)
{
    (void)session;
    (void)listener;
    ubi_log("GetNetworkTraffic request=%u (no answer, as the launcher's DLL)", request);
}

void __cdecl MgOrbitdllGetOrbitServer(void *session, uint request, void *listener, uint unused, uint sub_id)
{
    (void)session;
    (void)unused;
    /* The Windows AC2 listener constructs a connection around a genuine
     * OVERLAPPED pipe server handle. Ownership passes to the game in Update.
     * No connected status is manufactured; osi_open must create both ends. */
    if (uplay_id == 4 && sub_id == 7) {
        ubi_log("GetOrbitServer request=%u sub_id=%u -> queued local", request, sub_id);
        if (listener) push(K_SERVER, request, listener, 0, -1);
        return;
    }
    ubi_log("GetOrbitServer request=%u sub_id=%u -> none", request, sub_id);
    if (listener) ((server_cb)slot0(listener))(listener, request, INVALID_HANDLE_VALUE);
}

void __cdecl MgOrbitdllStartProcess(void *session, const WCHAR *exe, const WCHAR *directory, const WCHAR *args)
{
    (void)session;
    (void)exe;
    (void)directory;
    (void)args;
    ubi_log("StartProcess (not started)");
}

void __cdecl MgOrbitdllGetSavegameList(void *session, uint request, void *listener, uint product)
{
    (void)session;
    ubi_log("GetSavegameList request=%u product=%u", request, product);
    push(K_LIST, request, listener, product, -1);
}

static void open_object(enum kind kind, uint request, void *listener, uint savegame)
{
    int handle = -1;
    const int result = ubi_save_open(savegame, kind == K_WRITER ? UBI_SAVE_WRITE : UBI_SAVE_READ, &handle);
    if (result != UBI_SAVE_OK) {
        if (listener) ((object_cb)slot0(listener))(listener, request, ORBIT_FAILED, NULL);
        return;
    }
    push(kind, request, listener, 0, handle);
}

void __cdecl MgOrbitdllGetSavegameReader(void *session, uint request, void *listener, uint product, uint savegame)
{
    (void)session;
    (void)product;
    open_object(K_READER, request, listener, savegame);
}

void __cdecl MgOrbitdllGetSavegameWriter(void *session, uint request, void *listener, uint product, uint savegame,
                                         int flag)
{
    (void)session;
    (void)product;
    (void)flag;
    open_object(K_WRITER, request, listener, savegame);
}

void __cdecl MgOrbitdllRemoveSavegame(void *session, uint request, void *listener, uint product, uint savegame)
{
    (void)session;
    (void)product;
    if (ubi_save_remove(savegame) != UBI_SAVE_OK) {
        if (listener) ((status_cb)slot0(listener))(listener, request, ORBIT_FAILED);
        return;
    }
    push(K_REMOVE, request, listener, ORBIT_OK, -1);
}

void __cdecl MgOrbitdllSaveGameReaderRead(orbit_object *reader, uint request, void *listener, uint offset, void *buffer,
                                          uint size)
{
    uint32_t done = 0;
    if (!reader || ubi_save_read(reader->handle, offset, buffer, size, &done) != UBI_SAVE_OK) {
        if (listener) ((status_cb)slot0(listener))(listener, request, 0);
        return;
    }
    push(K_READ, request, listener, done, -1);
}

void __cdecl MgOrbitdllSaveGameReaderClose(orbit_object *reader)
{
    if (!reader) return;
    ubi_save_close(reader->handle);
    free(reader);
}

void __cdecl MgOrbitdllSaveGameWriterWrite(orbit_object *writer, uint request, void *listener, void *buffer, uint size)
{
    uint32_t done = 0;
    if (!writer || ubi_save_write(writer->handle, buffer, size, &done) != UBI_SAVE_OK || done != size) {
        if (listener) ((status_cb)slot0(listener))(listener, request, 0);
        return;
    }
    push(K_WRITE, request, listener, size, -1);
}

int __cdecl MgOrbitdllSaveGameWriterSetName(orbit_object *writer, WCHAR *name)
{
    return writer && ubi_save_set_name(writer->handle, name) == UBI_SAVE_OK;
}

void __cdecl MgOrbitdllSaveGameWriterClose(orbit_object *writer, int flag)
{
    (void)flag;
    if (!writer) return;
    ubi_save_close(writer->handle);
    free(writer);
}

/* a SavegameInfo is the 4-byte element of the list's array: a pointer to its record */
static orbit_info *info_of(void *element) { return element ? *(orbit_info **)element : NULL; }

const WCHAR *__cdecl MgOrbitdllSaveGameInfoGetName(void *info)
{
    orbit_info *i = info_of(info);
    return i ? i->name : L"";
}

uint __cdecl MgOrbitdllSaveGameInfoGetProductId(void *info) { orbit_info *i = info_of(info); return i ? i->product : 0; }
uint __cdecl MgOrbitdllSaveGameInfoGetSavegameId(void *info) { orbit_info *i = info_of(info); return i ? i->id : 0; }
uint __cdecl MgOrbitdllSaveGameInfoGetSize(void *info) { orbit_info *i = info_of(info); return i ? i->size : 0; }

static void deliver_list(pending *p)
{
    static ubi_save_entry entries[UBI_SAVE_MAX];
    const int count = ubi_save_list(entries, UBI_SAVE_MAX);
    orbit_info *records = calloc(count ? count : 1, sizeof(*records));
    orbit_info **array = calloc(count ? count : 1, sizeof(*array));
    if (!records || !array) {
        free(records);
        free(array);
        if (p->listener) ((list_cb)slot0(p->listener))(p->listener, p->request, NULL, 0);
        return;
    }
    for (int i = 0; i < count; i++) {
        memcpy(records[i].name, entries[i].name, sizeof(records[i].name));
        records[i].product = uplay_id;
        records[i].id = entries[i].id;
        records[i].size = entries[i].size;
        array[i] = &records[i];
    }
    ubi_log("GetSavegameList request=%u -> %d saves", p->request, count);
    /* the game copies what it needs during the callback; the array is freed right after, as in the launcher's DLL */
    if (p->listener) ((list_cb)slot0(p->listener))(p->listener, p->request, array, (uint)count);
    free(array);
    free(records);
}

static void deliver(pending *p)
{
    switch (p->kind) {
    case K_SERVER: {
        HANDLE pipe = osi_open();
        if (p->listener) ((server_cb)slot0(p->listener))(p->listener, p->request, pipe);
        else if (pipe != INVALID_HANDLE_VALUE) CloseHandle(pipe);
        break;
    }
    case K_LOGIN:
        ubi_log("GetLoginDetails request=%u -> user=%s (offline)", p->request, ubi_user_name());
        if (p->listener) ((login_cb)slot0(p->listener))(p->listener, p->request, ubi_user_name(), L"", "");
        break;
    case K_READER:
    case K_WRITER: {
        orbit_object *object = calloc(1, sizeof(*object));
        if (!object) {
            ubi_save_close(p->handle);
            if (p->listener) ((object_cb)slot0(p->listener))(p->listener, p->request, ORBIT_FAILED, NULL);
            break;
        }
        object->handle = p->handle;
        if (p->listener) ((object_cb)slot0(p->listener))(p->listener, p->request, ORBIT_OK, object);
        break;
    }
    case K_LIST:
        deliver_list(p);
        break;
    case K_REMOVE:
    case K_READ:
    case K_WRITE:
        if (p->listener) ((status_cb)slot0(p->listener))(p->listener, p->request, p->value);
        break;
    }
}

void __cdecl MgOrbitdllUpdate(void *session)
{
    (void)session;
    osi_tick();
    /* only what was queued before this call: a callback may queue more for the next Update */
    EnterCriticalSection(&queue_lock);
    pending *p = queue_head;
    queue_head = queue_tail = NULL;
    LeaveCriticalSection(&queue_lock);
    while (p) {
        pending *next = p->next;
        deliver(p);
        free(p);
        p = next;
    }
    osi_tick();
}

int __cdecl MgOrbitdllCheckUpdate(void *session)
{
    MgOrbitdllUpdate(session);
    return 1;
}
