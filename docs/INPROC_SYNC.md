# In-process synchronization (events, semaphores, mutexes without the wineserver)

[English](INPROC_SYNC.md) | [Español](INPROC_SYNC-es.md)

**Status (2026-11-29):** implemented, checked on the host (semantics, ThreadSanitizer, stress) and each changed unit compiled for the console. It has not been linked into a package or run on the console. The build session integrates it after the 05.11 diagnostics; results belong in a hardware report.

## Why

Measured in 05.02/05.03:

- Every Windows wait or signal went to the wineserver. One request costs 30–40 µs on the console desktop: `SetEvent` took 30–40 µs and an already-signaled wait took 62–78 µs. In GTA IV, `NtSetEvent` took about 120 µs.
- The in-process server spent 28–50 % of its time handling 10–16 thousand wakes per second, while the GPU was busy only 7–14 % of the time.
- Waiting with kqueue ([server kqueue](SERVER_KQUEUE.md)) took about 15 % off `SetEvent` but left the round trip in place.
- Critical sections and condition variables do not use the server. They use thread-id alerts over kernel event flags, and their ping-pong took 15–22 µs.

## How

Wine 11 already has client-side synchronization: inproc syncs. When a Linux `ntsync` device exists, the server keeps the state of events, semaphores and mutexes in the driver. The same applies to its internal waitable state: threads, processes, message queues and APC alerts. Clients then set, release and wait on these objects without a server request. The console has no such driver. The wineserver, however, runs in the title's own process, so the objects can live in that process's memory.

- [platform/ps4/pw_ntsync.inc.c](../platform/ps4/pw_ntsync.inc.c) implements, in user space, the requests Wine sends to the driver ([pw_ntsync.h](../platform/ps4/pw_ntsync.h)):
  - creating events, semaphores and mutexes;
  - set, reset and pulse; release, read and kill;
  - wait-any and wait-all, with an alert.
- Its semantics follow the driver:
  - wait-any returns the lowest acquirable index;
  - wait-all takes every object at once or none;
  - a mutex is recursive by thread id, and an abandoned mutex is reported once (`EOWNERDEAD`);
  - the alert ends either kind of wait with `index == count`.
- One process-wide lock guards the objects. A change hands the object to its queued waiters in order, and only then wakes them. A waiting thread sleeps on its own kernel event flag with the lock released. Event flags are the same primitive Wine's thread alerts use on the console. A `SuspendThread` signal arriving during a wait therefore holds no lock the server needs.
- Object "descriptors" are ids starting at `0x40000000`, not kernel descriptors, so they take no descriptor slot.
- The device, object ids and the thread's alert id reach the client through a per-thread mailbox. Upstream sends a descriptor over the request socket instead.

[tools/wine_inproc_sync.py](../tools/wine_inproc_sync.py) holds the context-checked source changes:

- **Client** (`dlls/ntdll/unix/sync.c`, `server.c`, `thread.c`, applied by [prepare-wine-boot.py](../tools/prepare-wine-boot.py)):
  - requests go to the device;
  - ids come from the mailbox and are closed in it.
  - The implementation is compiled into ntdll's `sync.c`. The separate-process PRX has ntdll but no server, so it still links.
- **Server** (`server/inproc_sync.c`, `event.c`, `mutex.c`, `semaphore.c`, `thread.c`, applied by [build-wine-delete-server.py](../tools/build-wine-delete-server.py)):
  - the device exists unless `/data/orbisdesk/inproc-sync.txt` contains `0`;
  - it is handed only to clients in the server's own process, matched by Unix pid at `init_first_thread`.

## Experimental WoW64 timer and yield paths

An independent WoW64 experiment uses the native CPU clock for performance-counter reads after calibration and calls
the PS4 scheduler directly for yields and zero-duration non-alertable sleeps. For a controlled console comparison,
`/data/orbisdesk/wow64-fast-crossings.txt` containing `1` followed by a newline enables it on the next title start.
Use the launcher and WoW64 DLL from the same build. Object waits and releases still use the synchronization paths
described here. The experiment has no PS4 acceptance or measured frame rate result.

## Separate processes and mixed waits

Upstream assumes that every client of a server uses the device. The server's event, mutex and semaphore requests assert that they never see an inproc sync, and the server cannot wait on one. On the console, a separate process ([pop_wine_child.c](../native/pop_wine_child.c)) is a client of the same server. Its memory is not shared, so it never gets the device. For it, and for any wait that mixes in an object without an inproc sync:

- inproc syncs implement `add_queue`, `remove_queue`, `signaled` and `satisfied`, so the server can wait on them;
- `check_wait` runs under the device lock, so a server-side wait-all acquires atomically against client waits;
- the event, mutex and semaphore requests (`event_op`, `query_event`, `release_mutex`, `query_mutex`, `release_semaphore`, `query_semaphore`, and `SignalObjectAndWait` through `signal_object`) act on the device and then wake the server's waiters, as the server's own objects do. Internal syncs the server signals (thread or process exit, message queues, alerts) wake them too;
- while a server-side wait watches an object, a client change to it (set, pulse, release) fails with `ENOSYS`. ntdll then sends that change through the server, which wakes the watchers. Waits never take this path.

Named objects shared by guests of the title live in the same process and use the device directly. The 32-bit world uses the same 64-bit ntdll Unix side.

## Timeouts and the console clock

The deadline of a wait with a timeout is absolute: ntdll computes it from now plus the relative timeout, and the device compares it against the same clock. Upstream uses `CLOCK_MONOTONIC`. The OpenOrbis SDK carries Linux clock numbers, and the console's kernel reads them as FreeBSD's (W048, [pw_wine_posix.h](../platform/ps4/pw_wine_posix.h)). On the console, `CLOCK_MONOTONIC` (1) is FreeBSD's `CLOCK_VIRTUAL`, the process's CPU time. Through 05.15, a 30 s wait therefore ended only after 30 s of CPU time: in VF3 run-0098, the services start wait of `ps4_scm_start`, made while holding the loader lock, never ended. The device and ntdll's deadline now use `PW_NTSYNC_CLOCK` ([pw_ntsync.h](../platform/ps4/pw_ntsync.h)), which is 4 on the console (the SDK's `CLOCK_MONOTONIC_RAW`, FreeBSD's `CLOCK_MONOTONIC`), as Wine's own counters there do. The kernel parker's timeout is relative and was never affected.

## Threads that end inside a wait

Wine ends a thread from a signal handler: `NtTerminateThread`, or a guest's exit, sends `SIGQUIT`, and `quit_handler` goes through `abort_thread` to `pthread_exit_wrapper`. That can happen while the thread sleeps on the device or holds its lock. The kernel driver takes a waiter out when its ioctl is interrupted. Here, through 05.16, the wait, which lives on the thread's stack, stayed in the object and sleeper lists. A later grant went to the dead thread and was lost for the live ones, and the lists pointed into a freed stack. In run-0102, VF3's thread 013c died in a 200 ms wait when VF3 closed, and was reported as `overdue … parks=0 done=1` for 3 minutes. GTA IV's thread 0180 showed the same signature when the title closed.

Since 05.17, `pthread_exit_wrapper` calls `pw_ntsync_thread_exit`, with signals already blocked. It:

- takes the thread's wait out of the lists;
- hands a grant the thread never returned with back to its object and wakes the next waiter (a semaphore count, an auto-reset event, a mutex acquisition);
- gives back the lock levels the thread held.

The `PWSYNC objects` line counts these as `exit_waits`, `exit_grants` and `exit_unlocks`.

## Measured on the host

[tests/test_inproc_sync_host.py](../tests/test_inproc_sync_host.py) checks:

- auto and manual events and pulse;
- the semaphore maximum;
- mutex recursion, ownership and abandonment;
- the wait-any order and wait-all atomicity, and the alert;
- cross-thread wakes and timeouts;
- the server fallback, the mailbox and reference counts;
- a stress run with 4 producers and 4 consumers: 80 000 grants, none lost or duplicated.

It passes under ThreadSanitizer. On WSL2, `SetEvent` costs 0.02 µs and an already-signaled wait 0.06 µs. A two-thread ping-pong costs the same as a ping-pong over a pipe pair, because WSL2 thread wakes dominate both. The console figures to compare are syncbench's ([fixtures/win32/syncbench.c](../fixtures/win32/syncbench.c)): 30–40 µs for `SetEvent`, 62–78 µs for a signaled wait and 128–135 µs for the ping-pong on 05.03.

## What the log shows

- `PWSYNC inproc_sync=on` or `off (inproc-sync.txt)` appears once, at the server's first object.
- With traces or performance summaries on, `PWSYNC objects live=… peak=… creates=… waits=… fast=… sleeps=… wakes=… timeouts=… fallbacks=… server_ops=…` is reported every 5 s with the server loop line. `fallbacks` counts changes sent through the server because a server-side wait was watching.
- With that report, `PWSYNC long_wait tid=… asleep_ms=… left_ms=… parks=… park_rc=… done=… all=… objs=type:id:state,…` lists each wait with a timeout that has been asleep for 5 s or more (up to 8 per report). A wait still asleep more than 1 s past its deadline is reported as `PWSYNC overdue … past_deadline_ms=…`. `parks` counts the returns from the kernel parker, and `park_rc` is the last return code. A timed wait wakes up at least once a second to recheck its deadline. If `parks` keeps rising, the wait is looping. If it stays still, the thread is blocked in the kernel or stopped (for example, suspended). A thread blocked in a wait without a matching line never entered this path. Added after VF3 run-0085 of 05.07, whose 30 s wait for the services started event never ended.
- `PWSYNC stuck tid=… stage=… handle=… timeout_ms=… for_ms>=…` lists the threads that have not moved since the previous report in a stage of ntdll's in-process path (up to 8 lines):
  - `lookup`: finding the object of a handle, under `fd_cache_mutex` and with a `get_inproc_sync_fd` request on a cache miss. It takes microseconds, so it is listed from the first report.
  - `device_wait`: the wait on the device, including the alert id.
  - `server_wait`: the server wait that `NtWaitForSingleObject` and `NtWaitForMultipleObjects` fall back to when the in-process path answers `STATUS_NOT_IMPLEMENTED`.
  - The two waits are listed only with a relative timeout and once they have overstayed it. `timeout_ms=-1` is infinite and `-2` absolute; neither is listed, since idle threads sit in them.
  - A thread hung in a wait without any `PWSYNC` line is outside these stages. Added after VF3 run-0089 of 05.08, where the hung wait was not asleep in the device either.

## To check on the console

1. `PWSYNC inproc_sync=on`. Then syncbench: `set_event` and `wait_signaled` should drop to a few µs, and `event_pingpong` toward `cs_pingpong`.
2. GTA IV and the other games with the most waits (Alice, GTA VC, Portal 2, THAW). Compare against `/data/orbisdesk/inproc-sync.txt` containing `0` on the same build.
3. A program that runs through a separate process, for example a launcher in a separate process. Also the desktop, Explorer, WFM, Steam, and 32-bit and 64-bit programs.

## Not covered

- Keyed events, files, sockets and other objects without an inproc sync still use the server (as upstream).
- `PeekMessage` is unchanged. Message queue waits go through the device, but checking the queue still uses its shared-memory bits and server requests.
- Thread-id alerts (critical sections, `WaitOnAddress`) were already outside the server and are unchanged.
- Per-thread descriptors (request socket, wait pipe) are unchanged.
