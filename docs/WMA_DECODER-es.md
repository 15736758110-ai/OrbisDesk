# Decodificación WMA: wmadmod.dll con FFmpeg

[English](WMA_DECODER.md) | [Español](WMA_DECODER-es.md)

Issue #226. Los juegos que reproducen audio WMA, xWMA o XMA2 quedaban en silencio: por ejemplo, la música y las voces de Skyrim Special Edition (05.38 run-0097: `Failed to load module L"wmadmod.dll"; status=c0000135`, 177 veces).

## Por qué no sonaba

- XAudio2 es FAudio de Wine. Para una voz xWMA o XMA2, FAudio carga `wmadmod.dll`, llama a su `DllGetClassObject` y decodifica con el `IMFTransform` que obtiene (`libs/faudio/src/FAudio_platform_win32_wmadec.c`). El WMA de DirectShow usa el mismo objeto como DMO, y Media Foundation lo usa como MFT.
- El `wmadmod.dll` de Wine solo reenvía a `winegstreamer`. El runtime de la PS4 no tiene GStreamer, así que `wmadmod.dll` queda fuera del runtime (`tools/stage-wine-i386.py`, W225). Sin él, la voz no tiene decodificador y no reproduce nada.

## Qué incluye OrbisDesk

`tools/build-wmadmod-hw.py` construye `wmadmod.dll` para i386 y x86_64:

- **FFmpeg 9.1** (`tools/ffmpeg.lock.json`, comprobado por SHA-256; `--fetch` lo descarga). FFmpeg se configura solo LGPL, únicamente con los decodificadores `wmav1`, `wmav2`, `wmapro`, `wmalossless` y `xma2`, sin ensamblador y sin bibliotecas externas. Se construye como `avcodec-pw-63.dll` y `avutil-pw-61.dll`. El sufijo `-pw` hace que las DLL de FFmpeg propias de un juego nunca se carguen en su lugar, y que estas nunca reemplacen las del juego.
- **`native/wmadmod/pw_wma_ffmpeg.c`**: el núcleo de decodificación, compilado solo con las cabeceras de FFmpeg. Divide la entrada en paquetes, los decodifica y convierte la salida a muestras intercaladas en float o de 16 bits. Al final del stream, saca el último frame que el decodificador retiene.
- **`native/wmadmod/wma_decoder.c`**: el `dlls/winegstreamer/wma_decoder.c` de Wine con las llamadas a `wg_transform` cambiadas por el núcleo. Las interfaces (`IMFTransform`, `IMediaObject`, `IPropertyBag`), los tipos de medio y los tamaños del stream son los de Wine. También acepta XMA2 (`MFAudioFormat_XMAudio2`), que FAudio también envía a este decodificador. Sus mensajes de log empiezan con `PWWMA`.
- **`dlls/wmadmod/wmadmod.c` de Wine**: la fábrica de clases y el registro, con un solo cambio: la fábrica crea el decodificador anterior. La fuente se fija por SHA-256.

`tools/build-wine-hardware.py` instala `wmadmod.dll` en `system32`/`syswow64` y en las carpetas builtin de Wine, y las dos DLL de FFmpeg en `system32`/`syswow64`.

## Comprobado

- **Wine del host, x86_64:** se decodificó un stream WMA 2 (65 paquetes de 743 bytes, estéreo, 44,1 kHz) a través del `IMFTransform`, tal como lo usa FAudio. Las 131.072 muestras coinciden con la decodificación del propio FFmpeg dentro del redondeo de float (6e-8), y los tiempos de las muestras son correctos.
- **Wine del host, ruta DMO:** el mismo stream decodificado con `IMediaObject` a PCM de 16 bits queda a 1 paso como máximo de la referencia.
- **Wine del host, i386:** la misma salida que en x86_64, dentro de 2,4e-7.
- **Importaciones:** todas las importaciones de las seis DLL nuevas se resuelven en el runtime de la 05.38 (`tools/check-web-closure.py` con las carpetas de salida como programas extra).
- **Consola, 05.40 run-0103:** las voces de Skyrim Special Edition suenan, sin fallos de carga de `wmadmod.dll` ni errores `PWWMA` en el log. En esa ejecución `wmadmod.dll` se copió a mano a `system32`/`syswow64`. La 05.40 solo tenía la copia de la carpeta builtin, porque la limpieza de módulos excluidos de la W303 en `tools/build-wine-hardware.py` quitó las copias del prefijo. Igual que con `dwrite.dll` (run-0061), una copia solo en la carpeta builtin no se carga: la run-0100 registró `c0000135` 56 veces y quedó en silencio. Ahora `wmadmod.dll` está en la lista de lo que esa limpieza conserva.

## Licencias

libavcodec y libavutil de FFmpeg son LGPL-2.1-or-later. Se distribuyen sin modificar como DLL separadas, y su tarball de fuentes figura en `third-party-sources.lock.json` para cada release. Ver [terceros](../THIRD_PARTY-es.md) y [licencias del release](RELEASE_LICENSES-es.md).
