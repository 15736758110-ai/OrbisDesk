# Aparcar archivos: juegos con muchos archivos abiertos

[English](FILE_PARKING.md) | [Español](FILE_PARKING-es.md)

Estado: 06.92, todavía sin probar en la consola. 2026-12-16.

## El problema

Todos los juegos de Windows, explorer, Steam y el wineserver integrado comparten un solo proceso de la PS4, y la consola rechaza las aperturas nuevas con `EMFILE` mucho antes de `RLIMIT_NOFILE` (13952). El punto cambia: se ha visto entre unos 580 y 960 descriptores abiertos ([SeaMonkey y los descriptores de archivo del título](SEAMONKEY_DESCRIPTORS-es.md)).

GTA IV: The Ballad of Gay Tony (run-0527, 06.89, GoldHEN) lo alcanzó con `open=606`. Los archivos eran el grupo más grande, con 304: unos 241 del servidor y 64 copias del cliente. El resto eran 157 extremos de tubería, 120 sockets, 9 carpetas y 16 otros. Después el juego se cerró con un fallo, y sus handles quedaban abiertos hasta la 06.91.

## El cambio

El servidor mantiene abierto el descriptor de un archivo mientras exista algún handle hacia él. Cuatro parches del wineserver de leolobato/prospero-win, el Wine que Playden usa en la PS5, cierran ("aparcan") los descriptores de los archivos que no se han usado últimamente, y los vuelven a abrir por su nombre cuando se usan de nuevo:

| Parche | Qué aparca |
|---|---|
| 0871 | carpetas, a partir de las primeras 64 |
| 0993 | archivos de solo lectura, por encima de un presupuesto: el cliente puede guardar 48 en caché, y unos 48 más siguen abiertos en el servidor |
| 1009 | archivos asociados a un puerto de finalización de E/S, como los demás |
| 1021 | archivos abiertos para escritura o bloqueados. Un descriptor prestado al cliente es un préstamo, que se devuelve con la nueva petición `release_fd_loan` cuando el cliente lo cierra, y un archivo con un préstamo pendiente nunca se aparca |

Un archivo solo se vuelve a abrir si su nombre lleva todavía al mismo dispositivo e inodo, y se restaura su posición. Si no, el handle falla con `STATUS_FILE_DELETED`. Cuando una apertura falla con `EMFILE`, se aparcan todos los archivos que se pueden aparcar y se intenta una vez más.

Los parches están en [patches/wine/prospero](../patches/wine/prospero). [prepare-wine-boot.py](../tools/prepare-wine-boot.py) los aplica después de los parches fijados de prospero-win, leyendo `__PROSPERO__` como `__ORBIS__`, igual que con esos.

**Qué cambió OrbisDesk:**
- 1021 se escribió sobre el parche 1019 (vigilar muchas carpetas), que OrbisDesk no incluye. Su parte de `server/fd.c` está adaptada para aplicarse sobre 0871, 0993 y 1009: no existen los campos `ps5_dir` y `ps5_watched`, y `ps5_file_writable` solo mira los modos de apertura. Dos fragmentos de ntdll tienen otras líneas de contexto, porque OrbisDesk no incluye el seguimiento de carpetas raíz de prospero-win. Sus cambios son los mismos.
- 1021 cambia cabeceras: `wine/server_protocol.h`, `server/request_handlers.h`, `server/request_trace.h` y `unix_private.h` de ntdll. [build-wine-ps4.py](../tools/build-wine-ps4.py) pone ahora primero en cada receta la carpeta `include` del overlay y su carpeta `server` o `dlls/ntdll/unix`. Los constructores que compilan copias con esas recetas reciben las mismas cabeceras. `server/trace.c` se compila desde el overlay para que incluya el nuevo `request_trace.h`. [build-wow64-world-ps4.py](../tools/build-wow64-world-ps4.py) parte de la copia de `unix_private.h` del overlay.
- `release_fd_loan` es la última petición, así que los números de las demás no cambian. La respuesta de `get_handle_fd` gana `loan` en su relleno y sigue ocupando 32 bytes.
- La caché de descriptores de nuestro cliente ([wine_fd_pressure.py](../tools/wine_fd_pressure.py): 64 archivos en caché, ninguno por encima del descriptor 512) sigue aplicándose. Cuando el servidor ofrece un archivo para la caché y el cliente no lo guarda, no hay préstamo. El servidor nunca aparca un archivo que ofreció para la caché, así que es seguro.

**Líneas de registro (nuevas):**
- `PWPARK parked=N live=N limit=N writable=0|1 name=…`: el primer archivo aparcado, y después cada 500.
- `PWPARK reopen_failed errno=N name=…`: un archivo aparcado no se pudo volver a abrir (las primeras 32).
- `PWPARK reopen_changed dev=…/… ino=…/… name=…`: se abrió, pero como otro archivo, así que el handle falló (las primeras 32). Esto señalaría un sistema de archivos cuyos números de inodo cambian entre aperturas, por ejemplo en una unidad USB o una imagen de disco.

## Comprobaciones

- El overlay se prepara con todos los parches sin fuzz, y todas las ediciones de texto posteriores de `tools/` siguen encontrando su texto (2619 comprobadas).
- `fd.c`, `request.c`, `trace.c`, `sock.c`, `process.c` y `thread.c` del servidor, y `file.c`, `server.c`, `process.c`, `virtual.c`, `socket.c`, `cdrom.c`, `serial.c` y `tape.c` de ntdll compilan para la consola, sin avisos nuevos. `server.c` de ntdll se detiene en `pthread_getthreadid_np` en esta comprobación en el host también con dev, así que no es por este cambio.
- `test_fd_budget_host`, `test_server_kqueue_host`, `test_file_dates_host` y `test_guest_launch_compat_host` pasan.
- Sin ejecutar: las pruebas propias de prospero-win (`tests/test_wine_file_handles.py`, `tests/test_wine_written_files.py`), que necesitan un Wine de host compilado con los parches.

## Prueba en la consola

1. GTA IV: The Ballad of Gay Tony, con GoldHEN, jugando más allá de la primera pantalla de carga. Se esperan líneas `PWPARK parked=` y ningún `PWFS open_failed errno=24`.
2. Un juego que escribe mientras se ejecuta (cualquier partida guardada), y después cargar esa partida.
3. Un juego desde una unidad USB. Buscar `PWPARK reopen_changed`.
4. En `PWFS descriptor_kinds` y `descriptor_growth`, `files=` debería quedarse cerca de 100 en vez de crecer con el juego.
