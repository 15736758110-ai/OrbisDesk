# Hollow Knight: vídeo y guardados en la nube — 2026-12-12

[English](HOLLOW_KNIGHT_MEDIA-AND-CLOUD-2026-12-12.md) | [Español](HOLLOW_KNIGHT_MEDIA-AND-CLOUD-2026-12-12-es.md)

## Diagnóstico del vídeo

Los registros de W303 y los registros del reproductor de Unity provienen de OrbisDesk. Unity informa
`MF_E_UNEXPECTED` al abrir `sharedassets5.resource` y `sharedassets8.resource` mediante
`CreateObjectFromByteStream`, y después omite la secuencia de vídeo. Los metadatos de los recursos de Unity
identifican clips MP4 H.264/AAC, entre ellos `Intro.mp4`, `Prologue.mp4` y `StagTunnelRun.mp4`.

El controlador `mfmp4srcsnk` de Wine en OrbisDesk delega el demultiplexado MP4 en `winedmo`, pero la
compilación de FFmpeg para PS4 solo habilitaba el demultiplexor ASF y los decodificadores WMV/VC-1. Por eso el
controlador MP4 rechaza el flujo de bytes y recurriría al controlador GStreamer de Wine, cuyo backend Unix no
existe en este entorno. Esto explica los clips ausentes sin recurrir a las rutas de GPU o de carga de escenas,
que no tienen relación.

La corrección en `codex/hollow-knight-mp4-h264-20261212`:

- Habilita el demultiplexor MOV/MP4 de FFmpeg, el decodificador H.264 y el filtro de flujo de bits MP4 a
  Annex-B en `tools/build-winedmo-ps4.py`.
- Amplía la ruta `winedmo` de PS4 para decodificar H.264 a fotogramas I420, junto con WMV/VC-1, con un solo
  parche combinado sobre el código fuente fijado de Wine.
- Mantiene el cambio en la superposición de la biblioteca Unix estática de PS4, de modo que Wine del host y el
  bloque Wine precompilado no cambian.
- Conserva el ajuste del prefijo `DisableGstByteStreamHandler`, que dirige MP4 a `winedmo`.

El parche H.264 se aplica sin errores a una copia limpia del código fuente fijado de Wine. La primera compilación
completa de 06.49 se detuvo en el paso de la biblioteca Unix porque la secuencia anterior de dos parches no se
aplicaba en el espacio de compilación. Tras unificar el parche, la segunda compilación completa de 06.49 terminó
desde el commit `22d0d23a`, reutilizando las instantáneas de dependencias de gráficos y de Wine. El informe de
compilación de `winedmo` incluye `mov`, H.264 y `h264_mp4toannexb`; el objeto Unix compilado contiene la ruta
del decodificador MP4/H.264. El paquete informa 3.844 archivos de ejecución.

Artefacto de prueba: `/mnt/obd-scratch/packages/OrbisDesk-06.49-HK-MP4.pkg` (nombre de archivo del paquete
`OrbisDesk.pkg`, ID de contenido `IV0000-ORBW00002_00-ORBISWINW0010000`), 1.830.354.944 bytes, SHA-256
`3d9f137eef998cd30a6d458efb673e4f97e05c5b28c0e10debd6f1dcee929612`. `PkgTool.Core.dll pkg_validate` superó
todas las comprobaciones. El registro del contenedor de compilación no recibió su línea habitual
`BUILD-EXIT=0`, pero el informe del producto indica `status=built`, las fases de paquete y de cierre web
pasaron, y el paquete se validó por separado después de la compilación.

## Observación sobre los guardados en la nube

La ejecución 0363 termina con un aborto del proceso de Wine `0xc0000005`. Antes del siguiente inicio del juego,
la comprobación de CloudSync de la ejecución 0364 encontró dos subidas locales y subió ambas automáticamente
antes de iniciar Hollow Knight. Más tarde Unity informa que la ranura 1 está truncada y la borra. Los registros
no identifican esas dos rutas subidas ni prueban cuándo se truncó el archivo local, así que la subida es un
punto de propagación plausible, no una fuente de corrupción demostrada. Las ejecuciones 0366 y 0368 intentaron
sincronizar con la nube, pero fallaron en la fase de copia de seguridad/descarga antes de subir o cambiar ningún
archivo. La interfaz informa una descarga dañada; el llamador descartaba `CloudOutcome.detail`, por lo que los
registros no pueden indicar qué archivo ni si el rechazo se debió a la descompresión o a una diferencia de
tamaño/SHA-1. Este cambio registra ese detalle existente sin debilitar las comprobaciones de integridad.

El código también tenía otro fallo de seguridad: elegir «PLAY WITHOUT SYNC» iniciaba el juego sin la
sincronización previa, pero `AfterPlay` seguía sincronizando sin condiciones al terminar el juego. El cambio
lleva la elección previa del jugador a lo largo de la sesión y omite la sincronización posterior cuando eligió
jugar sin conexión. Esto podría haber subido guardados locales modificados pese a la elección explícita; es una
vía plausible de corrupción de guardados, aunque los registros no prueban que causara la ranura truncada ni
identifican los archivos subidos en la ejecución 0364.

El usuario borró el guardado afectado y no necesita recuperarlo. Ningún guardado ni dato de la nube cambió en las
ejecuciones 0366, 0368 o 0369; la ejecución 0364 sí subió dos archivos locales. En 0369 la API de la nube sigue
listando tres archivos en cada lado, pero el remoto `user1_1.5.12620.dat` tiene 90.694 bytes con
`sha1_match=0`; el cliente se negó a aplicarlo. El usuario eligió PLAY WITHOUT SYNC y el juego se cerró por un
fallo antes de su gestor normal posterior a la partida, así que esta ejecución no validó el registro de la
omisión posterior. No restaure ni sobrescriba el guardado de la nube durante las pruebas.

## Compilación de prueba 06.51

El paquete de prueba 06.49 llegó a la secuencia inicial, pero Unity omitió el clip. Su registro identificó la
pista de audio no admitida como AAC (`%10%16`) e informó `0xc00d5212`, «Codec was not found»; el flujo de vídeo
ya se decodificaba a I420. La compilación de FFmpeg para PS4 no tenía decodificador AAC y la alternativa AAC de
GStreamer en Wine no existe. El parche actual añade la decodificación AAC de FFmpeg y la salida PCM S16 en
`winedmo`, y registra en el registro de W303 el detalle seguro de fallo que CloudSync ya tenía.

La compilación completa 06.51 terminó desde el commit `c8c43c8` en `codex/hollow-knight-mp4-h264-20261212`,
reutilizando las instantáneas de gráficos y de Wine. Su `winedmo-ps4/manifest.json` habilita el demultiplexado
MOV y los decodificadores H.264/AAC. El entorno preparado contiene 3.844 archivos; cada uno coincidió con el hash
del manifiesto del producto, incluidos los `winedmo.dll` de 32 y 64 bits. Los metadatos del paquete indican la
versión 06.51, el ID de título `ORBW00002` y 1.574.926.362 bytes de entorno incrustados.
`PkgTool.Core.dll pkg_validate` superó todas las comprobaciones.

Artefacto de prueba: `/mnt/obd-scratch/packages/OrbisDesk-06.51-HK-AAC-cloud-safety.pkg`, nombre de archivo del
paquete `IV0000-ORBW00002_00-ORBISWINW0010000.pkg`, 1.831.469.056 bytes, SHA-256
`3380d32726aeb36c22aed648083ffba8c8ff310b0b0149389c36650883a522f0`. Se subió e instaló en la PS4. La ejecución
0369 llegó a la pantalla de título; al empezar una partida nueva se agotó la memoria directa de RADV y se produjo
un fallo en D3D11 antes de poder probar un viaje en ciervo. W303 informó repetidamente
`VK_KHR_EXTERNAL_MEMORY_WIN32 not supported`, asignaciones directas de RADV fallidas de 32 MiB a 8 MiB, después
un fallo de asignación de memoria de DXVK y un fallo de lectura de D3D11 en `d3d11.dll+0x84e3b`. Es un bloqueo
distinto de gráficos/memoria; no muestra que el decodificador causara el fallo.

El `Player.log` de Unity para 06.51 muestra los módulos multimedia cargados y la pista AAC expuesta ya como PCM
(`%01`), pero repite `0xc00d36c8` en `sharedassets5.resource`: `IMFSample::GetSampleTime` informa que la marca
de tiempo de la muestra no está establecida. El registro del viaje en ciervo capturado antes identifica
`Cinematic_Stag_travel` y después falla al abrir `sharedassets8.resource` con `MF_E_UNEXPECTED`. Por tanto, el
paquete 06.51 no arregló la reproducción: las muestras decodificadas por FFmpeg aún pueden llegar a Media
Foundation sin marcas de tiempo.

El parche siguiente pasa de `AVFrame.pts` a `best_effort_timestamp` de FFmpeg y al DTS del paquete. Si faltan
todas las marcas, sintetiza una línea de tiempo de 100 ns por flujo a partir de la duración de la muestra
anterior, con la duración del audio derivada del número de muestras y la frecuencia, y la del vídeo de la tasa de
fotogramas del flujo. Una búsqueda reinicia esa línea de tiempo al tiempo de Media Foundation solicitado. Es el
cambio de código actual que se debe compilar y validar.

## Siguiente validación

Tras compilar e instalar la corrección de marcas de tiempo, inicie Hollow Knight con PLAY WITHOUT SYNC y
compruebe que el Player.log ya no informa `0xc00d36c8`/marca de tiempo ausente y que los clips de introducción y
del ciervo se reproducen con audio. Pruebe después un viaje en ciervo solo si el juego sigue estable. Evite el
archivo dañado de la nube; la ejecución sin sincronización elegida no cambió guardados locales ni remotos.
Confirme `PWSTEAM cloud post-play skipped` solo después de una ejecución que termine normalmente; la ejecución
0369 falló antes de esa ruta de código.

## Nueva prueba de 06.52 y siguiente traspaso multimedia

La compilación 06.52 incluye el parche alternativo de marcas de tiempo de FFmpeg y se probó en la ejecución 0370.
CloudSync ofreció la ruta explícita sin sincronización; el usuario la eligió. El registro indica
`downloaded=0 uploaded=0 removed_local=0 removed_remote=0`, así que esta prueba no cambió la nube. El juego siguió
fallando antes de llegar a un viaje en ciervo: el `Player.log` de Unity contiene 2.831 casos de `0xc00d36c8` /
`IMFSample::GetSampleTime` / «Timestamp is not set for the sample» en `sharedassets5.resource`. Los clips siguen
fallando en la secuencia inicial; esta ejecución no prueba `Cinematic_Stag_travel`.

Tras unos 8,38 minutos con la pantalla en negro, el proceso falló por separado en una asignación de RADV
(8.294.400 bytes), seguida de un fallo de asignación de DXVK y un fallo de lectura en `d3d11.dll+0x84e3b`. Es el
patrón ya conocido del fallo de memoria gráfica, independiente del error de marcas de tiempo.

La revisión del código confirma que `unix_demuxer.c` ya da PTS/DTS a los fotogramas decodificados y una línea de
tiempo sintética cuando FFmpeg no informa ninguna. El envoltorio de Wine llama a `IMFSample_SetSampleTime`, pero
ignora su resultado, y la ruta de retorno del lector de origen no verifica que la muestra de Unity tenga marca de
tiempo. El nuevo parche sin confirmar `patches/wine/0007-mfsrcsnk-preserve-demuxer-sample-time.patch` vuelve a
aplicar la marca de tiempo de salida del DMO directamente a la muestra que pone en cola `mfsrcsnk` y emite como
máximo ocho errores si la muestra devuelta sigue sin tiempo. El parche se aplica sin errores al código fuente
fijado de Wine. No se ha compilado ni probado; un parche del código fuente de Wine requiere una compilación
completa de OrbisDesk, no una compilación rápida.

La observación de la nube sigue siendo aparte: la API lista tres archivos en cada lado, mientras que el remoto
`user1_1.5.12620.dat` tiene 90.694 bytes y no supera la comprobación SHA-1 informada. OrbisDesk se negó a
aplicarlo. Ningún dato de la nube cambió en la ejecución 0370. No restaure ni sobrescriba ese archivo durante las
pruebas multimedia.

Los artefactos de la ejecución 0370 están en `/mnt/obd-scratch/logs/hollow-knight-20261212/`:
`run-0370-after-opening.log`, `remote-Player.log` y las capturas de MCP. El paquete más reciente es
`/mnt/obd-scratch/packages/OrbisDesk-06.52-hk-timestamps.pkg` (SHA-256
`9e4e268cbf7c3e4c0f63ba322f3f3c8fc7cded8227cc293e13355cb07ea2ca2d`).

## Nueva prueba de 06.53 y pérdida de marcas de tiempo en el lector

Las ejecuciones 0371–0373 usaron el paquete 06.53. La sincronización con la nube volvió a rechazar el remoto
`user1_1.5.12620.dat` porque su SHA-1 no coincidía. La ruta **PLAY WITHOUT SYNC** elegida no cambió la nube
(`downloaded=0 uploaded=0 removed_local=0 removed_remote=0`). El guardado remoto dañado no se restauró ni se
sobrescribió; el usuario borró su guardado local y aceptó perderlo.

El nuevo `0007-mfsrcsnk-preserve-demuxer-sample-time.patch` estaba presente y su diagnóstico limitado
`winedmo stream ... returned sample without time` no se activó. Sin embargo, el registro de Wine de 06.53 anota
2.832 avisos `source_reader_queue_sample Sample time wasn't set`, que coinciden con 2.831 errores
`0xc00d36c8` de Unity en `sharedassets5.resource`. Esto desplaza el límite del fallo aguas abajo del origen
MP4/FFmpeg: una muestra llega al lector de origen de Media Foundation sin marca de tiempo. La secuencia inicial
sigue en negro, sin vídeo. El fallo aparte de asignación RADV/DXVK y el fallo de lectura de D3D11 vistos en la
ejecución 0371 siguen siendo un problema distinto de memoria gráfica.

El aviso del lector de origen ocultaba antes el tipo de flujo y la duración. El nuevo parche de Wine
`0008-mfreadwrite-synthesize-missing-video-sample-time.patch` conserva las marcas de tiempo válidas y, solo para
las muestras de vídeo a las que les falta, sintetiza una línea de tiempo a partir de la muestra anterior usando
la duración de la muestra o la tasa de fotogramas negociada (30 fps solo si faltan ambas). También sintetiza la
duración cuando falta, reinicia su línea de tiempo al buscar o cambiar la selección y no toca el audio ni las
marcas de vídeo válidas. Es una alternativa defensiva en el punto donde la traza demuestra que se pierde la marca
de tiempo; no modifica archivos del juego ni datos guardados. El parche se aplica sin errores al código fuente
fijado de Wine y está registrado como entrada de la receta de Wine, así que la siguiente validación requiere una
compilación completa de OrbisDesk.

Los artefactos de las ejecuciones 0371–0373 están en `/mnt/obd-scratch/logs/hollow-knight-20261212/`; el
espacio de trabajo del parche está en `/mnt/obd-scratch/logs/hollow-knight-20261213/patch-work/`.

## Prueba de 06.54: las marcas de tiempo que faltan son del audio PCM

El paquete 06.54 se compiló desde el commit `c38f3f2` y se instaló. La secuencia inicial seguía sin
reproducirse. Los registros de la ejecución 0374 muestran exactamente 2.832 avisos
`source_reader_queue_sample Sample time wasn't set on non-video stream 0` y 2.831 errores de Unity
`0xc00d36c8` / `Timestamp is not set for the sample`. Unity identifica el flujo 0 como audio PCM; el flujo de
vídeo es I420 a 1920x1080. El parche anterior solo sintetizaba marcas de vídeo, así que no tocaba las muestras que
fallaban. La hipótesis de solo vídeo estaba incompleta.

La misma ejecución falló por separado en una asignación de memoria directa de RADV (de 32 MiB a 8 MiB), después
en una asignación de DXVK para un recurso de 8.294.400 bytes y un fallo de lectura en `d3d11.dll+0x84e3b`. El
proceso terminó con `0xc0000005` tras unos 8,3 minutos; la consola siguió respondiendo. Es un fallo aparte de
memoria gráfica, no una prueba de que la reparación de marcas de tiempo lo causara.

El fallo de la nube también es anterior a esta prueba multimedia. OrbisDesk volvió a informar el remoto
`user1_1.5.12620.dat` con 90.694 bytes y un SHA-1 que no coincide, y se negó a aplicarlo. El usuario eligió
**PLAY WITHOUT SYNC**. Esta ejecución no cambió archivos de la nube; no active la sincronización ni sobrescriba
ninguna copia durante la validación multimedia.

El parche actual se llama ahora `0008-mfreadwrite-synthesize-missing-sample-time.patch`. Mantiene la alternativa
de vídeo y añade la síntesis de marcas de tiempo para audio PCM a partir de la duración de la muestra anterior, o
de la longitud en bytes de la muestra, la alineación de bloque y la frecuencia de muestreo negociada. Limita los
diagnósticos a ocho mensajes. El parche y su entrada en la caché de la receta están registrados con el nuevo
nombre. Se aplica sin errores al código fuente fijado de Wine; como cambia Wine, la validación requiere una
compilación completa.

Los artefactos de la ejecución 0374 están en `/mnt/obd-scratch/logs/hollow-knight-20261213/`: `run-0374.log`,
`Player-0374.log` y las capturas de MCP. Los registros de la nube y los detalles del fallo gráfico están en el
mismo registro de ejecución. No se llegó a ningún viaje en ciervo, así que ese síntoma aún no está validado.

## Siguiente validación

Compile la rama actual con el script de compilación completa como 06.55. Inicie Hollow Knight y elija **PLAY
WITHOUT SYNC**. Confirme que el registro informa marcas de tiempo de audio sintetizadas y que Unity deja de emitir
`0xc00d36c8`; después verifique que la cinemática inicial se reproduce. Si llega a Dirtmouth, pruebe un viaje en
ciervo por separado. Mantenga desactivada la sincronización con la nube. Trate cualquier fallo de asignación
RADV/DXVK como un problema aparte; la ejecución 0374 muestra que el agotamiento de memoria gráfica aún puede
cerrar el juego después de resolver los errores multimedia.

## Resultado: el vídeo inicial se reproduce (06.56, ejecución 0377, 2026-12-13)

Con el trabajo multimedia anterior, la ejecución 0375 seguía mostrando el vídeo en negro: el registro del
reproductor de Unity tenía 906 líneas `Got null handle from IDXGIResource::GetSharedHandle` y DXVK informaba
`VK_KHR_EXTERNAL_MEMORY_WIN32 not supported`. Unity decodifica el vídeo en un segundo dispositivo D3D11 creado
con `D3D11_CREATE_DEVICE_VIDEO_SUPPORT` y abre cada fotograma en el dispositivo principal mediante un
identificador compartido; el RADV de la PS4 no tiene `VK_KHR_external_memory_win32`, así que no puede darse
ningún identificador.

`patches/dxvk/d3d11-video-device-without-sharing.patch` rechaza ese dispositivo cuando no hay recursos
compartidos, como propone la solicitud de fusión 11398 de Wine para el fallo 50277 de Wine. Unity decodifica
entonces en la CPU. `tools/stage-dxvk.py` recompila el `d3d11.dll` x64 con el parche.

La ejecución 0377 (06.56, PLAY WITHOUT SYNC) registró el rechazo una vez, ningún identificador nulo, ningún error
de recursos compartidos y ningún `0xc00d36c8`; Unity abrió la cinemática y el vídeo de introducción se reprodujo
en la consola. Unity avisa de que los colores primarios del vídeo son desconocidos, lo que puede desplazar
ligeramente los colores. No se ha probado ningún viaje en ciervo.

## Seguimiento de la revisión (#316)

- `0008` marca la primera muestra tras una búsqueda con la posición buscada, no con cero, cuando esa muestra no
  tiene marca de tiempo (la posición dada a `SetCurrentPosition` en unidades de 100 ns; cualquier otro formato
  se reanuda en cero como antes). Las marcas de tiempo que da el demultiplexor se conservan tal cual.
- `0008` ya no escribe la duración cero o negativa de la propia muestra encima de la calculada: la duración
  informada se lee en su propia variable.
- DXVK rechaza `D3D11_CREATE_DEVICE_VIDEO_SUPPORT` solo en reproductores de Unity (con `UnityPlayer.dll`
  cargado), de modo que un programa que pide soporte de vídeo en el dispositivo con el que dibuja sigue
  obteniéndolo.
- Pendiente de probar: una búsqueda a una posición distinta de cero y la reproducción WMV en DMC HD Collection,
  que usa el mismo decodificador `winedmo`.
