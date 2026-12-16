# Sincronización dentro del proceso (eventos, semáforos y mutex sin el wineserver)

[English](INPROC_SYNC.md) | [Español](INPROC_SYNC-es.md)

**Estado (2026-11-29):** implementado, probado en el host (semántica, ThreadSanitizer, estrés) y con cada unidad modificada compilada para la consola. Todavía no se enlazó en un paquete ni se ejecutó en la consola. La sesión de builds lo integra después de los diagnósticos de la 05.11; los resultados van en un informe de hardware.

## Por qué

Medido en 05.02/05.03:

- Cada espera o señal de Windows iba al wineserver. Una petición cuesta 30–40 µs en el escritorio de la consola: `SetEvent` tardaba 30–40 µs y una espera sobre un objeto ya señalado, 62–78 µs. En GTA IV, `NtSetEvent` tardaba unos 120 µs.
- El server en proceso pasaba un 28–50 % de su tiempo atendiendo entre 10 y 16 mil despertares por segundo, mientras la GPU estaba ocupada solo un 7–14 % del tiempo.
- Esperar con kqueue ([kqueue del server](SERVER_KQUEUE-es.md)) le sacó alrededor de un 15 % a `SetEvent`, pero la ida y vuelta quedó.
- Las critical sections y las condition variables no pasan por el server. Usan alertas por id de hilo sobre event flags del kernel, y su ping-pong tardaba 15–22 µs.

## Cómo

Wine 11 ya trae sincronización del lado del cliente: los inproc syncs. Cuando existe un dispositivo `ntsync` de Linux, el server guarda en el driver el estado de eventos, semáforos y mutex. Lo mismo hace con su estado esperable interno: hilos, procesos, colas de mensajes y alertas de APC. Los clientes entonces señalan, liberan y esperan sobre esos objetos sin pedirle nada al server. La consola no tiene ese driver. El wineserver, en cambio, corre dentro del proceso del título, así que los objetos pueden vivir en la memoria de ese mismo proceso.

- [platform/ps4/pw_ntsync.inc.c](../platform/ps4/pw_ntsync.inc.c) implementa en espacio de usuario las peticiones que Wine le hace al driver ([pw_ntsync.h](../platform/ps4/pw_ntsync.h)):
  - crear eventos, semáforos y mutex;
  - set, reset y pulse; release, read y kill;
  - espera de cualquiera o de todos, con alerta.
- Su semántica sigue la del driver:
  - la espera de cualquiera devuelve el índice adquirible más bajo;
  - la espera de todos toma todos los objetos juntos o ninguno;
  - un mutex es recursivo por id de hilo, y uno abandonado se informa una sola vez (`EOWNERDEAD`);
  - la alerta termina cualquiera de las dos esperas con `index == count`.
- Un lock de todo el proceso protege los objetos. Quien cambia un objeto se lo entrega en orden a los que esperan en cola, y recién después los despierta. Un hilo que espera duerme sobre su propio event flag del kernel, sin el lock. Los event flags son la misma primitiva que ya usan en la consola las alertas de hilo de Wine. Por eso, una señal de `SuspendThread` que llegue durante una espera no retiene ningún lock que el server necesite.
- Los "descriptores" de los objetos son ids a partir de `0x40000000`, no descriptores del kernel, así que no ocupan lugar en la tabla de descriptores.
- El dispositivo, los ids de los objetos y el id de la alerta del hilo le llegan al cliente por un buzón por hilo. Upstream, en cambio, manda un descriptor por el socket de peticiones.

[tools/wine_inproc_sync.py](../tools/wine_inproc_sync.py) tiene los cambios al código, con chequeo de contexto:

- **Cliente** (`dlls/ntdll/unix/sync.c`, `server.c`, `thread.c`, aplicados desde [prepare-wine-boot.py](../tools/prepare-wine-boot.py)):
  - las peticiones van al dispositivo;
  - los ids vienen del buzón y se cierran ahí.
  - La implementación se compila dentro del `sync.c` de ntdll. El PRX de proceso separado tiene ntdll pero no tiene server, así que igual enlaza.
- **Server** (`server/inproc_sync.c`, `event.c`, `mutex.c`, `semaphore.c`, `thread.c`, aplicados desde [build-wine-delete-server.py](../tools/build-wine-delete-server.py)):
  - el dispositivo existe salvo que `/data/orbisdesk/inproc-sync.txt` contenga `0`;
  - solo se les da a los clientes del mismo proceso que el server, reconocidos por el pid de Unix en `init_first_thread`.

## Rutas experimentales de reloj y yield en WoW64

Un experimento independiente en WoW64 usa el reloj de la CPU para leer el contador de rendimiento después de
calibrarlo. Llama al planificador de PS4 directamente para ceder la CPU o dormir cero segundos en modo no alertable.
Para una prueba controlada, `/data/orbisdesk/wow64-fast-crossings.txt` con `1` y un salto de línea lo activa al
próximo inicio. Usá el launcher y la DLL de WoW64 del mismo build. Las esperas y liberaciones de objetos siguen por
las rutas de sincronización de este documento. Falta validar el experimento en PS4 y medir su impacto en FPS.

## Procesos separados y esperas mixtas

Upstream da por hecho que todos los clientes de un server usan el dispositivo. Las peticiones de eventos, mutex y semáforos del server afirman (assert) que nunca les llega un inproc sync, y el server no puede esperar sobre uno. En la consola, un proceso separado ([pop_wine_child.c](../native/pop_wine_child.c)) es cliente del mismo server. Su memoria no se comparte, así que nunca recibe el dispositivo. Para él, y para cualquier espera que mezcle un objeto sin inproc sync:

- los inproc syncs implementan `add_queue`, `remove_queue`, `signaled` y `satisfied`, así el server puede esperar sobre ellos;
- `check_wait` corre bajo el lock del dispositivo, así una espera de todos del lado del server adquiere en forma atómica frente a las esperas de los clientes;
- las peticiones de eventos, mutex y semáforos (`event_op`, `query_event`, `release_mutex`, `query_mutex`, `release_semaphore`, `query_semaphore`, y `SignalObjectAndWait` vía `signal_object`) actúan sobre el dispositivo y después despiertan a los que esperan en el server, como hacen los objetos propios del server. Los syncs internos que señala el server (fin de hilo o de proceso, colas de mensajes, alertas) también los despiertan;
- mientras una espera del lado del server vigila un objeto, un cambio del cliente sobre ese objeto (set, pulse, release) falla con `ENOSYS`. Entonces ntdll manda ese cambio por el server, que despierta a quienes lo vigilan. Las esperas nunca toman ese camino.

Los objetos con nombre que comparten los guests del título viven en el mismo proceso y usan el dispositivo directamente. El mundo de 32 bits usa el mismo lado Unix de ntdll de 64 bits.

## Los timeouts y el reloj de la consola

El plazo de una espera con timeout es absoluto: ntdll lo calcula como el momento actual más el timeout relativo, y el dispositivo lo compara contra el mismo reloj. Upstream usa `CLOCK_MONOTONIC`. El SDK de OpenOrbis trae los números de reloj de Linux, y el kernel de la consola los interpreta como los de FreeBSD (W048, [pw_wine_posix.h](../platform/ps4/pw_wine_posix.h)). En la consola, `CLOCK_MONOTONIC` (1) es el `CLOCK_VIRTUAL` de FreeBSD, el tiempo de CPU del proceso. Hasta la 05.15, entonces, una espera de 30 s terminaba recién después de 30 s de CPU: en la run-0098 de VF3, la espera por el arranque de services de `ps4_scm_start`, hecha con el loader lock tomado, nunca terminó. El dispositivo y el plazo de ntdll ahora usan `PW_NTSYNC_CLOCK` ([pw_ntsync.h](../platform/ps4/pw_ntsync.h)), que vale 4 en la consola (el `CLOCK_MONOTONIC_RAW` del SDK, el `CLOCK_MONOTONIC` de FreeBSD), como los contadores del propio Wine ahí. El timeout del parker del kernel es relativo y nunca estuvo afectado.

## Hilos que terminan dentro de una espera

Wine termina un hilo desde un manejador de señal: `NtTerminateThread`, o el cierre de un guest, manda `SIGQUIT`, y `quit_handler` pasa por `abort_thread` hasta `pthread_exit_wrapper`. Eso puede pasar mientras el hilo duerme en el dispositivo o tiene su lock tomado. El driver del kernel saca a quien espera cuando su ioctl se interrumpe. Acá, hasta la 05.16, la espera, que vive en la pila del hilo, quedaba en las listas del objeto y de los que duermen. Una concesión posterior iba al hilo muerto y se perdía para los vivos, y las listas apuntaban a una pila liberada. En la run-0102, el hilo 013c de VF3 murió en una espera de 200 ms al cerrarse VF3, y se informó como `overdue … parks=0 done=1` durante 3 minutos. El hilo 0180 de GTA IV mostró la misma firma al cerrarse el título.

Desde la 05.17, `pthread_exit_wrapper` llama a `pw_ntsync_thread_exit`, con las señales ya bloqueadas. Esa función:

- saca la espera del hilo de las listas;
- devuelve a su objeto una concesión con la que el hilo nunca volvió y despierta al siguiente que espera (el contador de un semáforo, un evento automático, la adquisición de un mutex);
- devuelve los niveles del lock que el hilo tenía tomados.

La línea `PWSYNC objects` los cuenta como `exit_waits`, `exit_grants` y `exit_unlocks`.

## Medido en el host

[tests/test_inproc_sync_host.py](../tests/test_inproc_sync_host.py) comprueba:

- eventos automáticos y manuales, y pulse;
- el máximo de los semáforos;
- la recursión, la pertenencia y el abandono de los mutex;
- el orden de la espera de cualquiera y la atomicidad de la espera de todos, y la alerta;
- despertares entre hilos y timeouts;
- el desvío al server, el buzón y las referencias;
- un estrés con 4 productores y 4 consumidores: 80 000 entregas, ninguna perdida ni duplicada.

Pasa bajo ThreadSanitizer. En WSL2, `SetEvent` cuesta 0,02 µs y una espera sobre un objeto ya señalado, 0,06 µs. Un ping-pong entre dos hilos cuesta lo mismo que uno por un par de pipes, porque en los dos dominan los despertares de hilos de WSL2. Las cifras de consola contra las que comparar son las de syncbench ([fixtures/win32/syncbench.c](../fixtures/win32/syncbench.c)): 30–40 µs para `SetEvent`, 62–78 µs para una espera sobre un objeto señalado y 128–135 µs para el ping-pong en 05.03.

## Qué muestra el log

- `PWSYNC inproc_sync=on` u `off (inproc-sync.txt)` aparece una vez, con el primer objeto del server.
- Con trazas o resúmenes de rendimiento activos, `PWSYNC objects live=… peak=… creates=… waits=… fast=… sleeps=… wakes=… timeouts=… fallbacks=… server_ops=…` se informa cada 5 s junto con la línea del loop del server. `fallbacks` cuenta los cambios que se mandaron por el server porque una espera del lado del server estaba vigilando.
- Con ese informe, `PWSYNC long_wait tid=… asleep_ms=… left_ms=… parks=… park_rc=… done=… all=… objs=tipo:id:estado,…` lista cada espera con timeout que lleva 5 s o más dormida (hasta 8 por informe). Una espera que sigue dormida más de 1 s después de su plazo se informa como `PWSYNC overdue … past_deadline_ms=…`. `parks` cuenta las vueltas del parker del kernel y `park_rc` es su último código de retorno. Una espera con timeout se despierta al menos una vez por segundo para revisar su plazo. Si `parks` sigue subiendo, la espera está dando vueltas. Si queda quieto, el hilo está bloqueado en el kernel o detenido (por ejemplo, suspendido). Un hilo trabado en una espera sin la línea correspondiente nunca entró por este camino. Se agregó después de la run-0085 de VF3 en 05.07, cuya espera de 30 s por el evento de arranque de services nunca terminó.
- `PWSYNC stuck tid=… stage=… handle=… timeout_ms=… for_ms>=…` lista los hilos que no se movieron desde el informe anterior en una etapa del camino dentro del proceso de ntdll (hasta 8 líneas):
  - `lookup`: buscar el objeto de un handle, bajo `fd_cache_mutex` y, si no está en la caché, con una petición `get_inproc_sync_fd`. Tarda microsegundos, así que se lista desde el primer informe.
  - `device_wait`: la espera sobre el dispositivo, incluido el id de alerta.
  - `server_wait`: la espera en el server a la que recurren `NtWaitForSingleObject` y `NtWaitForMultipleObjects` cuando el camino dentro del proceso responde `STATUS_NOT_IMPLEMENTED`.
  - Las dos esperas se listan solo con un timeout relativo y una vez que lo superaron. `timeout_ms=-1` es infinito y `-2` absoluto; ninguno de los dos se lista, porque los hilos ociosos esperan así.
  - Un hilo trabado en una espera sin ninguna línea `PWSYNC` está fuera de estas etapas. Se agregó después de la run-0089 de VF3 en 05.08, donde la espera trabada tampoco estaba dormida en el dispositivo.

## A comprobar en la consola

1. `PWSYNC inproc_sync=on`. Después syncbench: `set_event` y `wait_signaled` deberían bajar a pocos µs, y `event_pingpong` acercarse a `cs_pingpong`.
2. GTA IV y los otros juegos con más esperas (Alice, GTA VC, Portal 2, THAW). Comparar contra `/data/orbisdesk/inproc-sync.txt` con `0` en el mismo build.
3. Un programa que corra con proceso separado, por ejemplo un launcher en proceso aparte. También el escritorio, Explorer, WFM, Steam y programas de 32 y 64 bits.

## Lo que no cubre

- Los keyed events, los archivos, los sockets y otros objetos sin inproc sync siguen usando el server (como upstream).
- `PeekMessage` no cambia. Las esperas sobre la cola de mensajes pasan por el dispositivo, pero revisar la cola sigue usando sus bits en memoria compartida y peticiones al server.
- Las alertas por id de hilo (critical sections, `WaitOnAddress`) ya estaban fuera del server y no cambian.
- Los descriptores por hilo (socket de peticiones, pipe de espera) no cambian.
