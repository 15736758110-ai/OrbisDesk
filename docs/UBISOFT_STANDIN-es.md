# Launcher de Ubisoft: reemplazos sin conexión

[English](UBISOFT_STANDIN.md) | [Español](UBISOFT_STANDIN-es.md)

**Estado:** el candidato instrumentado del resolvedor de misiones de AC2 superó la primera transición al Animus en una PS4 Pro Baikal física, firmware 12.50, y el usuario siguió jugando (06.02 / run 0199). La DLL de producción limpia todavía requiere su propia aceptación en hardware. El candidato de API de productos de FC3 llegó al logo, y se verificó y corrigió en una sesión la falta de inicialización del nombre del equipo; un cierre posterior del título completo sigue sin resolver. Son resultados parciales, no aceptación del juego completo. Blood Dragon sigue sin verificar.

## Por qué, y el límite

Algunos juegos de Steam también necesitan el launcher de Ubisoft (Uplay, hoy Ubisoft Connect). En OrbisDesk el launcher no corre: su versión vieja rechazó la forma del stub de llamadas al sistema de Wine, y su pantalla de inicio de sesión necesita un proceso de navegador con GPU que el proceso separado no tiene (consola, 2026-11-25: "Error at hooking API NtProtectVirtualMemory", y después el launcher sale con 0xdeadc0de). Las DLLs de la API de Ubisoft solas tampoco sirven: sin el canal del launcher nunca confirman el inicio de sesión.

El 2026-12-03 el usuario aprobó una excepción a la regla del proyecto de "no saltear DRM" para esto, con este alcance:

- **Solo estos juegos de Steam:** Assassin's Creed II (33230), Far Cry 3 (220240) y Far Cry 3 Blood Dragon (233270). Steam sigue verificando la propiedad: AC2 corre en modo Valve Steam (Online) ([STEAM_ONLINE-es.md](STEAM_ONLINE-es.md)), que usa el cliente propio de Valve.
- **Reemplazos compilados desde fuentes:** las dos DLLs implementan las interfaces documentadas del launcher; el resolvedor de misiones de AC2 incluye una adaptación MIT con sus créditos. No se copia ni se descarga código de Ubisoft ni binarios de terceros. Los reemplazos le contestan al juego como lo haría el launcher después de un inicio de sesión sin conexión.
- **Ningún otro juego los ve:** cualquier otro juego no encuentra ningún launcher, como antes.

Playden para PS5 (0.13.0-beta.2) hace lo mismo con Far Cry 3 usando un paquete cerrado. OrbisDesk no usa ese paquete.

## Qué se instala

`tools/build-steam-hosted.py` compila dos DLLs de 32 bits con `i686-w64-mingw32-gcc` en `C:\orbis\ubisoft`:

| Archivo | Fuente | Lo usa |
| --- | --- | --- |
| `ubiorbitapi_r2.dll` | [native/ubisoft/orbit_r2.c](../native/ubisoft/orbit_r2.c) | AC2, que busca por nombre las exportaciones en C `MgOrbitdll*` en `<InstallDir>\ubiorbitapi_r2.dll` |
| `uplay_r1.dll` | [native/ubisoft/uplay_r1.c](../native/ubisoft/uplay_r1.c) | Far Cry 3 y Blood Dragon: las 113 exportaciones `UPLAY_*`, con los mismos nombres que la DLL del launcher |

Las dos comparten [native/ubisoft/ubi_common.c](../native/ubisoft/ubi_common.c): el log, los nombres de la cuenta y los archivos de partida.

## Cómo los encuentra un juego

Un juego busca el launcher en `HKLM\SOFTWARE\Ubisoft\Launcher` `InstallDir`; un juego de 32 bits lo lee desde `Wow6432Node`. `C:\orbis\steam-open.exe` escribe ese valor justo antes de cada Play ([orbis_steam_open.c](../native/steam/orbis_steam_open.c), `register_ubisoft`):

- **Un juego de la lista:** `InstallDir` = `C:\orbis\ubisoft\` en las dos vistas del registro.
- **Cualquier otro juego, o ningún juego:** el valor se borra si apunta a `C:\orbis\ubisoft\`. El valor de un Ubisoft Connect real queda como está.
- **Si faltan las DLLs:** no se escribe nada, y el resultado dice `missing`.

`--register <app>` (los otros modos, que corre antes de cada Play y al abrir el cliente) lo hace junto con el resto del registro de Steam. Los juegos en Valve Steam (Online) conservan el registro de Steam que escribe el host de Valve, así que para ellos Big Picture corre `--ubisoft <app>` (`ClaimSteamRegistration(app, true, true)` en [steam_bigpicture.inc.cpp](../native/steam/steam_bigpicture.inc.cpp)). La línea del log del cliente `PWSTEAM registry ...` termina con `ubisoft=standin|cleared|none|missing|failed`.

## Qué contestan los reemplazos

**Orbit API r2 (AC2):**

- Todas las exportaciones son `__cdecl`. Un listener es un objeto del juego cuyo slot 0 de la vtable es su único callback (`__thiscall`, el llamado saca los argumentos).
- `StartLauncher` devuelve false, que significa conectado, seguí corriendo. Toma el id de Uplay del juego para la carpeta de partidas.
- `GetLoginDetails` contesta en el `Update` siguiente con el nombre del usuario de Windows, contraseña vacía y sin clave de producto.
- Para el producto Uplay 4 de AC2 y el subservicio 7, `GetOrbitServer` encola una conexión local real por named pipe, entregada desde el siguiente `Update`. El juego es dueño del extremo servidor con E/S superpuesta; la DLL posee el otro extremo y lo atiende desde `Update`, sin un worker ni un servidor remoto. El analizador acotado de bytes procesa tramas fragmentadas y agrupadas, y cierra ante entradas inválidas. Los pedidos conocidos de misión AC2 de tipo 1 resuelven pasos activos y devuelven tipo 2 más la confirmación de tipo 4 del par original; los demás pedidos siguen sin implementar. Los demás productos y subservicios siguen recibiendo `INVALID_HANDLE_VALUE` enseguida. `GetNetworkTraffic` nunca contesta, como la DLL del launcher. `GetLocText` devuelve una cadena vacía.
- Las partidas funcionan como en el launcher: los éxitos se entregan desde `Update`, los fallos enseguida con error 3. El array `SavegameInfo` de la lista tiene elementos de 4 bytes y se libera justo después del callback.

**Uplay API r1 (Far Cry 3):**

- `UPLAY_Start` y `UPLAY_Startup` devuelven 0 (iniciado), y `UPLAY_Init` devuelve 1.
- `UPLAY_USER_IsOwned` devuelve 1 e `IsInOfflineMode` devuelve 1. `IsConnected` devuelve 0.
- El usuario es el de Windows. El id de cuenta es un valor fijo de relleno, y el e-mail, la contraseña, el ticket y las claves de producto están vacíos.
- Las partidas se completan enseguida (la DLL del launcher también las hace localmente). Se escribe el resultado del overlapped y después la marca de completado.
- Se exportan `UPLAY_PRODUCT_GetProductList` y `UPLAY_PRODUCT_ReleaseProductList` para el cargador del FC3 instalado. El catálogo sigue sin implementar: la consulta limpia el resultado, devuelve 0 y completa con error de conexión 2, o error de argumento inválido 1 si falta el puntero de salida. No inventa una lista exitosa de productos.
- **Lo que necesita los servidores de Ubisoft** (amigos, grupo, overlay, lista de logros, avatares, chat, tienda, partes del instalador): se contesta como la DLL del launcher cuando no llega al launcher. El overlapped termina con 2 y la llamada devuelve 0.
- **Lo que no espera respuesta** (ganar un logro, metadatos, presencia): sale bien y queda en el log.

## Partidas

Las partidas están en `%APPDATA%\OrbisDesk\Ubisoft\savegames\<id de uplay>\<slot>.save`, en el formato de archivo del launcher:

1. un `uint32` con el largo del encabezado (se escribe 0x224; se leen 0x204 y 0x404);
2. un `uint32` en 0;
3. 32 bytes opacos, que se conservan al reescribir;
4. el nombre, como 256 caracteres UTF-16;
5. los bytes del juego desde el offset 0x228.

Una escritura va a `<slot>.save.tmp`, que reemplaza a `<slot>.save` cuando el juego lo cierra. No hay sincronización en la nube: las partidas quedan en la consola.

## Diagnóstico

Los reemplazos agregan una línea por cada llamada de interés a `Z:\orbisdesk\ubisoft-standin.log` (`/data/orbisdesk/ubisoft-standin.log` en la consola), hasta 1 MiB: `PWUBI orbit_r2 StartLauncher uplay_id=... -> attached (offline)`, `PWUBI uplay_r1 Start ...`, `save open ...`, y cada llamada que solo funciona con conexión, por nombre. Nunca se escriben datos de la cuenta.

El transporte de AC2 registra IDs de misión y estados elegidos, sin volcar paquetes completos ni memoria del ejecutable. Este arreglo no incluye probes gráficos, DLL proxy ni cambios al volcado de hilos.

El 2026-12-04, el usuario informó que pudo entrar a Historia, ver el laboratorio y llegar al Animus con el candidato de transporte en OrbisDesk W303/05.64. El SHA-256 de la DLL Orbit probada fue `44fe2d648352ff280519294e6200fd119956d590ed53b48af63e01518e9fe5ef`; los logs correspondientes también registraron lecturas y escrituras de partidas locales. Ese candidato incluía capturas de diagnóstico, retiradas del cambio de producción. La implementación limpia requiere su propia aceptación del paquete y en consola; el resultado anterior no demuestra que supere la transición al Animus, el cierre ni otros juegos.

## Requisitos de arranque de FC3

La copia de Steam probada inicia `bin/FC3UpdaterSteam.exe` por defecto; ese actualizador no puede cargar porque falta `mfc100.dll`. En el [ajuste EXECUTABLE del juego](STEAM_BIG_PICTURE-es.md#elegir-el-ejecutable), elegir `bin/farcry3.exe`, iniciar en `bin` y dejar vacías las opciones de lanzamiento. Es una preferencia del usuario, no un reemplazo automático del ejecutable. El `upc_r1_loader.dll` del juego carga entonces `uplay_r1.dll` desde el directorio de Ubisoft registrado. La evidencia física identifica el producto Uplay 46 y una llamada nula a la exportación de lista de productos que faltaba. Agregar esas dos exportaciones permitió avanzar hasta el logo del juego.

`GetComputerNameW` de Wine lee `ActiveComputerName`, una clave volátil que wineboot normalmente inicializa desde el `ComputerName` configurado. El prefix empaquetado no conserva esa clave volátil. En consola, la API falló con error 2 y la inicialización de DxDiag falló con `E_FAIL`, sin devolver un contenedor raíz. Copiar el nombre ya configurado a una nueva clave activa volátil hizo que funcionaran la llamada real al nombre del equipo y las consultas de inicialización y contenedor raíz de DxDiag. No se inventaron valores de hardware ni resultados exitosos de APIs.

`steam-open.exe` ahora realiza esa inicialización antes de despachar sus comandos, incluidos el registro del escritorio y el registro previo al juego. El [inicializador](../native/steam/steam_computer_name.h) conserva un nombre activo existente, valida el valor configurado y no reemplaza un cambio de nombre pendiente. El header fuente está incluido en el manifiesto del build de Steam. Esto integra la inicialización sin un programa de diagnóstico separado; sigue pendiente la aceptación de un paquete con la integración final de arranque. FC3 después cerró el título completo con `0xc0000005` durante un arranque posterior; ese fallo no se corrige aquí. El soporte de MP3 sin GStreamer es un [cambio separado](OBLIVION_MP3-es.md) ya presente en el código de `dev`, no evidencia de que el runtime de esta consola esté actualizado ni de que FC3 sea jugable.

### Transiciones de misión de AC2

Los pedidos ServerBox de tipo 1 identifican una escena/coordinador y un pin de salida, no el paso de misión activo. [El resolvedor](../native/ubisoft/orbit_osi_resolve.h) recorre los suscriptores activos de `ServerBoxManager` y relaciona las salidas de escenas, coordinadores y activadores de la sala blanca con su `MissionStep::GetID()`. El tipo 2 lleva ese ID y el estado `3` (completado) o `4` (fallido). Se excluyen las salidas locales de checkpoint/inicio y se eliminan pasos duplicados. El tipo 4 confirma después el par original del pedido. Cuando los datos conocidos de PC no tienen un paso coincidente, la alternativa del código de origen envía el ID de salida recibido con estado `3`; se registra como `matched=0`, no como un suscriptor resuelto.

La relación se adapta del [runtime público de AC2 de zwaetschge](https://github.com/zwaetschge/assassins-creed-2-android/commit/6c43065147e54043e8d3e34c9f61a84bee4a274d), copyright 2026 zwaetschge, bajo MIT. Se conserva el aviso en el código, [AC2-Orbit-MIT.txt](../LICENSES/AC2-Orbit-MIT.txt), el runtime de Steam y la carpeta de licencias del paquete. No se incluyen binarios de Ubisoft ni datos del juego.

La estructura específica corresponde al EXE de Steam con SHA-256 `a4ba454b0e2a9190a42db631574b694cc0dbdcec750106c1b0364b70a6e4d17e`. Las direcciones son relativas al módulo cargado; se comprueban la arquitectura PE, los límites de la imagen y las firmas de código antes de resolver, y los rangos de memoria antes de leer objetos y arrays. Estas comprobaciones identifican la estructura compatible, no un hash completo en ejecución. Otro ejecutable no recibe respuestas de misión. Solo se atiende el tipo 1 con flags cero y cuerpo de 16 bytes; las demás operaciones siguen sin implementar.

Las respuestas usan una cola acotada de buffers overlapped persistentes, con hasta 16 pasos por pedido y 32 pedidos en cola. Un juego que deje de leer no puede bloquear `Update` en una escritura síncrona; si se llena la cola o falla la E/S se cierra el extremo cliente y se cancela su escritura pendiente antes de liberar el almacenamiento. La implementación de producción no parchea instrucciones, no envuelve registros de callbacks ni captura memoria del ejecutable.

El 2026-12-10, en PS4 Pro Baikal física con firmware **12.50**, OrbisDesk **06.02**, run **0199**, el usuario informó que superó la transición al Animus y siguió jugando. La lectura por FTP identificó el candidato instrumentado `c4f636c4dbae7d401e4cbfc86d4a4a672ef8b9273fb56cc348ba521d710eed25`. Sus logs relacionan `70D4E505/70D4E546` con el paso activo `70D4E55F`, estado `3`, seguido por el paso de sala blanca `D97D1560` y más actividad de misiones y partidas. El observador temporal registró 59 entradas y retornos del receptor original de tipo 2 y 2596 bytes consumidos, sin bytes en cola al recogerlos. Esto acredita ese candidato y el juego informado por el usuario, no la campaña completa ni un cierre seguro.

El run anterior 0198 consumió cuatro respuestas que repetían los IDs recibidos con estado `1`, pero siguió en blanco. El cambio de producción elimina esa política y el observador temporal de callbacks. La DLL limpia y un paquete compilado desde el código final todavía requieren su propia aceptación en hardware.

[tests/ubisoft_osi_resolve_test.c](../tests/ubisoft_osi_resolve_test.c) comprueba suscriptores activos sintéticos, salidas de completado/fallo/checkpoint, duplicados, salidas ausentes, almacenamiento copy-on-write, firmas reubicadas e imágenes no compatibles. [tests/ubisoft_osi_mission_test.c](../tests/ubisoft_osi_mission_test.c) comprueba respuestas por pipes reales, tramas cortadas y agrupadas, varios pasos, confirmación del par original, contrapresión, cancelación y reconexión. Son pruebas de referencia de la PC, no ejecución del juego.

[tools/analyze-ac2-osi.py](../tools/analyze-ac2-osi.py) analiza los diagnósticos antiguos guardados (incluido el run 0193), calcula hashes de entradas y compara volcados completos usando la base registrada de la imagen. Requiere `--run-log`, `--ubi-log` y un archivo `--output` nuevo; nunca contacta la consola y no interpreta el formato nuevo de logs de misiones. Sus regresiones están en [tests/test_ac2_osi_analysis.py](../tests/test_ac2_osi_analysis.py).

`python3 tools/test-ubisoft-standin.py` (en WSL; `--wine` indica el Wine de la PC cuando el `.deps` del checkout no lo tiene):

1. compila las dos DLLs como lo hace el builder del paquete;
2. comprueba que sus exportaciones coincidan con los `.def` (24 nombres de Orbit y 115 de Uplay);
3. corre [la prueba de la API Orbit](../tests/ubisoft_orbit_test.c), [la API Uplay](../tests/ubisoft_uplay_test.c), [el transporte local](../tests/ubisoft_osi_test.c), [la prueba de respuestas de misión](../tests/ubisoft_osi_mission_test.c), [la del resolvedor de pasos activos](../tests/ubisoft_osi_resolve_test.c) y las [pruebas del registro del nombre del equipo](../tests/steam_computer_name.c) en 32 y 64 bits bajo Wine.

Las pruebas cubren el momento de los callbacks, el inicio de sesión, la ida y vuelta de una partida con offset, el encabezado del archivo, la lista, el borrado, las reglas de slots y una llamada que solo funciona con conexión. También comprueban el extremo servidor real, los productos y subservicios no compatibles, las tramas cortadas en cada posición, los límites del contenido, 32 ciclos de conexión y desconexión y el cierre, sin responder a operaciones no admitidas. Las respuestas de misión y las comprobaciones del ejecutable tienen pruebas enfocadas separadas.

La regresión de la lista de productos comprueba que se limpie el resultado y se complete con un error real. Las pruebas del registro usan solo un subárbol de prueba único en HKCU; verifican la inicialización, la conservación del nombre activo cuando cambia el configurado, datos configurados inválidos y claves ausentes. Nunca modifican las claves del nombre del equipo de la PC.

El comportamiento del registro con `--ubisoft` / `--register` se probó a mano con Wine en la PC: se escribe para 33230, se borra para otro juego, se conserva el valor de un launcher real y no se escribe nada sin las DLLs.

## Seguimiento de la topología de CPU para FC3

El avance local de topología de CPU del worktree fc3-dev-current se trasladó al commit `6bfad18` de dev en una rama separada. Agrega una implementación PS4 de la topología de procesadores lógicos de Wine, usando la cantidad de procesadores visibles para el título y los descriptores de caché CPUID de AMD Jaguar. Informa núcleos, paquete, nodo NUMA, grupo de procesadores y cachés compartidas mediante los constructores de registros existentes de Wine. Las distribuciones de CPU desconocidas devuelven `STATUS_NOT_SUPPORTED`; no inventa resultados exitosos de API para ellas.

La implementación canónica es `platform/ps4/pw_cpu_topology.inc.c`, insertada por `tools/wine_cpu_topology.py` mediante `tools/prepare-wine-boot.py`. La prueba host `tools/test-cpu-topology.py` compila los constructores reales de registros de Wine con entradas CPUID sintéticas en 32 y 64 bits, comprobando máscaras, cachés compartidas, tamaños ABI y entradas no admitidas.

Los probes físicos anteriores de la investigación 05.71 fallaron en ambas APIs de topología lógica antes del cambio; después los probes de 32 y 64 bits devolvieron seis registros de núcleo y resultados correctos al consultar el tamaño y el buffer. Los hashes de la implementación y del transformador coinciden con el manifiesto de fuentes de ese candidato. Esto sólo acredita esas observaciones de API: el nuevo árbol basado en dev no se empaquetó ni desplegó, y el menú, juego y cierre de FC3 siguen sin verificarse.

## Falta verificar

- La campaña completa de AC2, el cierre seguro y la reapertura. El candidato instrumentado superó la primera transición al Animus y el usuario siguió jugando.
- La DLL de producción limpia y un paquete compilado desde la revisión final del PR en consola. El candidato instrumentado anterior solo demuestra el avance limitado descrito arriba.
- FC3 llegando al menú, juego y cierre seguro después de los requisitos de arranque. Blood Dragon no está instalado en la consola de prueba y sigue sin verificar.
- Un arranque Online desde un tile de PS4 corre un `steam-open.exe` más (`--ubisoft`) por los pedidos de lanzamiento del título, como ya hace `--prepare-steam-host`.
