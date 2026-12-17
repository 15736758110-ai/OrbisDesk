# Aparcar archivos: juegos con muchos archivos abiertos

[English](FILE_PARKING.md) | [Español](FILE_PARKING-es.md)

Estado: la 06.92 se probó en la consola en run-0538 (GoldHEN): GTA IV: The Ballad of Gay Tony carga y se juega, con los archivos vivos en el presupuesto de 48, más de 500 aparcados, el descriptor más alto en 460 y ningún `EMFILE`. Falta probar un juego que escribe mientras se ejecuta y uno en una unidad USB. 2026-12-16.

Cambios de la revisión (2026-12-17, todavía sin probar en la consola): el cliente puede guardar en caché 64 archivos en vez de 48, el cliente del proceso separado habla el protocolo 963 y `tests/test_file_parking_host.py` comprueba el overlay preparado.

## El problema

Todos los juegos de Windows, explorer, Steam y el wineserver integrado comparten un solo proceso de la PS4, y la consola rechaza las aperturas nuevas con `EMFILE` mucho antes de `RLIMIT_NOFILE` (13952). El punto cambia: se ha visto entre unos 580 y 960 descriptores abiertos ([SeaMonkey y los descriptores de archivo del título](SEAMONKEY_DESCRIPTORS-es.md)).

GTA IV: The Ballad of Gay Tony (run-0527, 06.89, GoldHEN) lo alcanzó con `open=606`. Los archivos eran el grupo más grande, con 304: unos 241 del servidor y 64 copias del cliente. El resto eran 157 extremos de tubería, 120 sockets, 9 carpetas y 16 otros. Después el juego se cerró con un fallo, y sus handles quedaban abiertos hasta la 06.91.

## El cambio

El servidor mantiene abierto el descriptor de un archivo mientras exista algún handle hacia él. Cuatro parches del wineserver de leolobato/prospero-win, el Wine que Playden usa en la PS5, cierran ("aparcan") los descriptores de los archivos que no se han usado últimamente, y los vuelven a abrir por su nombre cuando se usan de nuevo:

| Parche | Qué aparca |
|---|---|
| 0871 | carpetas, a partir de las primeras 64 |
| 0993 | archivos de solo lectura, por encima de un presupuesto: el cliente puede guardar 48 en caché (64 en OrbisDesk, ver abajo), y unos 48 más siguen abiertos en el servidor |
| 1009 | archivos asociados a un puerto de finalización de E/S, como los demás |
| 1021 | archivos abiertos para escritura o bloqueados. Un descriptor prestado al cliente es un préstamo, que se devuelve con la nueva petición `release_fd_loan` cuando el cliente lo cierra, y un archivo con un préstamo pendiente nunca se aparca |

Un archivo solo se vuelve a abrir si su nombre lleva todavía al mismo dispositivo e inodo, y se restaura su posición. Si no, el handle falla con `STATUS_FILE_DELETED`. Cuando una apertura falla con `EMFILE`, se aparcan todos los archivos que se pueden aparcar y se intenta una vez más.

Los parches están en [patches/wine/prospero](../patches/wine/prospero). [prepare-wine-boot.py](../tools/prepare-wine-boot.py) los aplica después de los parches fijados de prospero-win, leyendo `__PROSPERO__` como `__ORBIS__`, igual que con esos.

**Qué cambió OrbisDesk:**
- 1021 se escribió sobre el parche 1019 (vigilar muchas carpetas), que OrbisDesk no incluye. Su parte de `server/fd.c` está adaptada para aplicarse sobre 0871, 0993 y 1009: no existen los campos `ps5_dir` y `ps5_watched`, y `ps5_file_writable` solo mira los modos de apertura. Dos fragmentos de ntdll tienen otras líneas de contexto, porque OrbisDesk no incluye el seguimiento de carpetas raíz de prospero-win. Sus cambios son los mismos.
- 1021 cambia cabeceras: `wine/server_protocol.h`, `server/request_handlers.h`, `server/request_trace.h` y `unix_private.h` de ntdll. [build-wine-ps4.py](../tools/build-wine-ps4.py) pone ahora primero en cada receta la carpeta `include` del overlay y su carpeta `server` o `dlls/ntdll/unix`. Los constructores que compilan copias con esas recetas reciben las mismas cabeceras. `server/trace.c` se compila desde el overlay para que incluya el nuevo `request_trace.h`. [build-wow64-world-ps4.py](../tools/build-wow64-world-ps4.py) parte de la copia de `unix_private.h` del overlay.
- `release_fd_loan` es la última petición, así que los números de las demás no cambian. La respuesta de `get_handle_fd` gana `loan` en su relleno y sigue ocupando 32 bytes.
- `SERVER_PROTOCOL_VERSION` pasa de 961 a 963. Un proceso separado ([procesos de Windows separados](POP_SEPARATE_PROCESS-es.md)) se une al servidor del título, que rechaza otra versión: `pop-wine-child.prx` tiene que salir de la misma build que el paquete. [build-wine-hardware.py](../tools/build-wine-hardware.py) lo construye con los mismos objetos y [upload-hardware.py](../tools/upload-hardware.py) lo sube; un delta del runtime hecho a mano tiene que incluir `orbisdesk/pop-wine-child.prx`. El pin del cliente mínimo ([pop_wine_proto.h](../native/pop_wine_proto.h)) es 963, y [check-wine-proto-pin.py](../tools/check-wine-proto-pin.py) ahora lee el `server_protocol.h` del overlay, que es con el que se compila la consola.
- La caché de descriptores de nuestro cliente ([wine_fd_pressure.py](../tools/wine_fd_pressure.py): 64 archivos en caché, ninguno por encima del descriptor 512) sigue aplicándose. El servidor le ofrece al cliente tantos archivos para la caché como ese presupuesto (`PS5_CACHED_FILES` 64; el de prospero es 48). Con 48, los archivos 49 a 64, que dev guardaba en caché, se entregaban para una llamada por vez, cada una seguida de una petición `release_fd_loan` al servidor integrado. Cuando el servidor ofrece un archivo para la caché y el cliente no lo guarda, no hay préstamo. El servidor nunca aparca un archivo que ofreció para la caché, así que es seguro.

**Líneas de registro (nuevas):**
- `PWPARK parked=N live=N limit=N writable=0|1 name=…`: el primer archivo aparcado, y después cada 500.
- `PWPARK reopen_failed errno=N name=…`: un archivo aparcado no se pudo volver a abrir (las primeras 32).
- `PWPARK reopen_changed dev=…/… ino=…/… name=…`: se abrió, pero como otro archivo, así que el handle falló (las primeras 32). `dev=0`/`ino=0` indica que falló `fstat`, y números iguales, que no se pudo restaurar la posición. Esto señalaría un sistema de archivos cuyos números de inodo cambian entre aperturas, por ejemplo en una unidad USB o una imagen de disco.

## Comprobaciones

- El overlay se prepara con todos los parches sin fuzz, y todas las ediciones de texto posteriores de `tools/` siguen encontrando su texto (2619 comprobadas).
- `fd.c`, `request.c`, `trace.c`, `sock.c`, `process.c` y `thread.c` del servidor, y `file.c`, `server.c`, `process.c`, `virtual.c`, `socket.c`, `cdrom.c`, `serial.c` y `tape.c` de ntdll compilan para la consola, sin avisos nuevos. `server.c` de ntdll se detiene en `pthread_getthreadid_np` en esta comprobación en el host también con dev, así que no es por este cambio.
- `test_fd_budget_host`, `test_server_kqueue_host`, `test_file_dates_host` y `test_guest_launch_compat_host` pasan.
- [test_file_parking_host.py](../tests/test_file_parking_host.py) lee el overlay preparado: cada unidad de ntdll que toma un descriptor de `server_get_unix_fd` lo cierra con `server_put_unix_fd`, la petición y su manejador son los últimos, el presupuesto de la caché del cliente coincide con el del servidor, y el pin del proceso separado coincide con la versión de protocolo del overlay. No ejecuta el código de aparcado.
- Sin ejecutar: las pruebas propias de prospero-win (`tests/test_wine_file_handles.py`, `tests/test_wine_written_files.py`), que necesitan un Wine de host compilado con los parches.

## Prueba en la consola

1. GTA IV: The Ballad of Gay Tony, con GoldHEN, jugando más allá de la primera pantalla de carga. Se esperan líneas `PWPARK parked=` y ningún `PWFS open_failed errno=24`.
2. Un juego que escribe mientras se ejecuta (cualquier partida guardada), y después cargar esa partida.
3. Un juego desde una unidad USB. Buscar `PWPARK reopen_changed`.
4. En `PWFS descriptor_kinds` y `descriptor_growth`, `files=` debería quedarse cerca de 100 en vez de crecer con el juego.
5. Un proceso separado: el launcher de Prince of Persia arrancando `POP.exe`, y GTA IV con `SocialClubHelper.exe`. Ningún `version mismatch` en `wine-child-*.jsonl`.
6. Regresiones, porque toda apertura, lectura, escritura y bloqueo de archivos pasa por esto: un juego de 32 bits (wined3d) y uno de 64 bits (DXVK) desde el escritorio, Big Picture y sus tiles, un juego de Steam, SeaMonkey con YouTube (bloqueos de SQLite) y una copia, renombrado y borrado en WFM de una carpeta con muchos archivos. Comparar cargas y tirones con dev.
