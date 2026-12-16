# Modo PS4 Pro (Neo)

[English](PS4_PRO_NEO.md) | [Español](PS4_PRO_NEO-es.md)

Estado: **el paquete lleva el bit Neo; en la Pro de prueba, el modo Neo corre los invitados con Vulkan en los 4 motores de shaders** ([#354](https://github.com/jl-casella/OrbisDesk/issues/354)). MODO PS4 PRO del overlay (encendido por defecto en una Pro) elige 4 o 2 motores; ver "El ajuste MODO PS4 PRO". Una PS4 base no tiene modo Neo y debería ignorar el bit; no se probó en una PS4 base. No se afirma ninguna mejora de rendimiento: la comparación de FPS no se hizo.

Los resultados son de una sola consola: PS4 Pro (Baikal), firmware 12.50, GoldHEN, builds de prueba 06.52–06.76 (locales, basados en `dev`).

## Qué cambió

- `tools/orbis_package.py` recibe un argumento `attribute` para el campo `ATTRIBUTE` de `param.sfo` y define `SFO_ATTRIBUTE_NEO = 0x00800000` (bit 23). El valor por defecto sigue siendo `0`.
- `tools/build-wine-hardware.py` pone ese bit salvo con `--no-neo`. El manifiesto registra `sfo_neo`.
- `native/wine_hardware.c` escribe una línea `PWNEO` por arranque en el log de la corrida, después de la prueba de Vulkan:

```text
W303 PWNEO model=pro authentic_neo=1 has_neo=1 neo_mode=1 soc=0x740f10 cpu_hz=2100000000 gpu_hz=911000000 dmem=5368709120 cu=unread radv_cu=36 radv_se=4
```

| Campo | Origen | Significado |
| --- | --- | --- |
| `model` / `authentic_neo` | `sceKernelIsAuthenticNeo()` | `pro` (1) en hardware PS4 Pro, `base` (0) en una PS4 base |
| `has_neo` | `sceKernelHasNeoMode()` | Valor crudo; se registra, no se interpreta |
| `neo_mode` | `sceKernelIsNeoMode()` | 1 cuando este proceso corre en modo Neo |
| `soc` | `sceKernelGetMainSocId()` | Id crudo del SoC |
| `cpu_hz` | `sceKernelGetCpuFrequency()` | Frecuencia de CPU informada |
| `gpu_hz` | `sceGnmGetGpuCoreClockFrequency()`, buscada en el módulo GNM que cargó RADV | Reloj de GPU; `-1` si no se encontró el módulo o el símbolo |
| `dmem` | `sceKernelGetDirectMemorySize()` | Memoria directa que recibe el título |
| `cu` | — | Una aplicación no puede leer cuántas CU están activas, así que vale `unread` |
| `radv_cu`, `radv_se` | `neo_mode` | Lo que se le dice a RADV: 36 y 4 en modo Neo, 18 y 2 si no (ver abajo) |

- `tools/vk-h0/patch-crema-neo.py`, que corre `tools/vk-h0/build-mesa.sh`: solo en modo Neo, RADV aplica los arreglos de dibujo para cuatro motores y, con MODO PS4 PRO encendido, describe la GPU de la Pro (ver "El cuelgue de la GPU", "Píxeles en cuatro motores" y "El ajuste MODO PS4 PRO").
- `native/hw_overlay.c`: SISTEMA > MODO PS4 PRO.
- `native/hw_sink_gpu/hw_sink_gpu.c` y `platform/ps4/pw_wine_sink_ps4.c`: solo en modo Neo, el escritorio se sigue componiendo a 1280x720 y la GPU escala cada cuadro terminado a un buffer de VideoOut del tamaño de la salida antes del flip (ver "Imagen").

## Medido en la Pro

| Build | Bit Neo | PWNEO | Resultado |
| --- | --- | --- | --- |
| 06.52 | sí | `model=pro neo_mode=1 gpu_hz=911000000 dmem=5368709120` | Pantalla negra: fallaba cada flip |
| 06.55 | sí | igual | Escritorio, Steam y overlay bien; **NFS Most Wanted desde Big Picture colgó la GPU** |
| 06.56 | no | `model=pro neo_mode=0 gpu_hz=800000000 dmem=4831838208` | El mismo arranque de NFS Most Wanted desde Big Picture anduvo |
| 06.61 | sí | `model=pro neo_mode=1` | Escritorio, WFM, un juego de DOS, Buscaminas y SeaMonkey reproduciendo un video de YouTube bien; **vkcube colgó la GPU** |
| 06.64 | sí | igual | El arreglo de IA de abajo: vkcube y NFS Most Wanted corren; franjas negras verticales y mosaicos faltantes |
| 06.67 | sí | igual | RADV con la descripción base de 2 motores, más el arreglo de IA: NFS Most Wanted correcto |
| 06.73 | sí | igual | 4 motores, 36 CU, configuración de rasterizado `0x16000012`/`0x2a`: NFS Most Wanted correcto, píxeles en las dos parejas de motores |

El bit solo pone a una Pro en modo Neo: reloj de GPU de 911 MHz en vez de 800 MHz y 512 MiB más de memoria directa.

### Imagen

En modo Neo la salida era de 1920x1080, y `sceVideoOutSubmitFlip` de un buffer de 1280x720 falló con `0x8029001C` en todos los formatos probados (`A8R8G8B8_SRGB`, `A8B8G8R8_SRGB`, `A2R10G10B10`). Los mismos formatos a 1920x1080 sí se mostraron. En modo base la consola escala sola un buffer de 720p; en modo Neo no. Por eso, en modo Neo, el sink registra dos buffers lineales de 1920x1080 y copia escalando (`vkCmdBlitImage`, filtro lineal) el cuadro de 720p terminado, con el cursor y el overlay incluidos, al buffer que muestra.

RADV arma sus shaders de copia en la primera copia. Armados en el hilo del sink que presenta los cuadros, su compilador desbordó el stack chico de ese hilo (SIGSEGV en `nir_opt_varyings`, 06.54), así que se hace una copia al crear los buffers, en el hilo que arma los otros pipelines del sink (`PWSINK neo scanout_warm rc=0`).

Límite conocido: si falla el camino por GPU (`PWSINK gpu_draw_failed: CPU copy from now on`), la copia por CPU dibuja solo en los buffers de 720p, así que en modo Neo la pantalla queda congelada en su último cuadro. Eso pasó después del cuelgue de abajo.

### El cuelgue de la GPU (arreglado)

Con el bit Neo, NFS Most Wanted (32 bits, DXVK) iniciado desde Big Picture colgó la GPU en sus primeros dibujos (`radv/ps4: GPU hang? waiting for 4, completed 3, submitted 5`), y vkcube se colgó igual, mientras el escritorio seguía andando. Los builds 06.58–06.63 descartaron `RADV_DEBUG=nohiz`, `nofastclears`, la cantidad de motores, CU y render backends, la configuración de rasterizado y el tiling de color (06.60 mostró además que una aplicación no puede leer `GB_TILE_MODE`/`GB_ADDR_CONFIG` con `COPY_DATA`: la consola la cerró).

La causa es la que encontró PS4 Multiboot para Linux en la Pro ([blue0x1/PS4-Multiboot](https://github.com/blue0x1/PS4-Multiboot), `patches/mesa/0004-gladius-4se-ia-multi-vgt-param.patch`): con los cuatro motores encendidos, todo dibujo con pixel shader se cuelga si `IA_MULTI_VGT_PARAM` se escribe solo en su registro de contexto (`0x28AA8`). La inicialización de Sony para el modo Neo escribe la copia uconfig (`SET_UCONFIG_REG 0x40000258`, registro `0x30960`; shadPS4 `gnmdriver_init.h`, `InitSequence350Neo`). Ahora, en modo Neo, RADV escribe las dos copias, más los arreglos de Hawaii para cuatro motores (`WD_SWITCH_ON_EOP` en dibujos instanciados e indirectos, olas parciales de VS, el flush del VGT con `SWITCH_ON_EOI`, la sincronización de streamout). El reporte de cuelgue de 06.64 muestra la escritura uconfig; desde entonces no hubo cuelgues.

### Píxeles en cuatro motores

Después del arreglo del cuelgue, describirle la Pro a RADV como hace ps4-linux para `CHIP_GLADIUS` (configuración de rasterizado `0x2a00161a`/`0x2e`, la de Hawaii) dibujó en negro una de cada dos columnas de 64 píxeles, con mosaicos faltantes (06.64). Pruebas en 06.67–06.73, cada una con NFS Most Wanted desde Big Picture y una captura o el informe del usuario:

| Configuración de rasterizado (`PA_SC_RASTER_CONFIG`/`_1`) | Resultado |
| --- | --- |
| `0x16000012`/`0x0` (píxeles en los motores 0–1) | Correcto |
| `0x16000012`/`0x3` (píxeles solo en los motores 2–3) | Correcto |
| `0x2a00161a`/`0x0` (motores 0–1, los dos packers) | Correcto |
| `0x2a00161a`/`0x2e` (las dos parejas de motores) | Franjas; también con `nohiz,nofastclears`, tiling 1D, `syncshaders`, los registros de contexto `0xEB`/`0xEC` de Sony, el valor `0x6d007f` de Sony para `IA_MULTI_VGT_PARAM` y la configuración escrita en cada motor a través de `GRBM_GFX_INDEX` |
| `0x16000012`/`0x2e` (las dos parejas, `SE_PAIR_XSEL` 3) | Faltan mosaicos de 64 píxeles |
| `0x16000012`/`0x2a` (las dos parejas, `SE_PAIR_XSEL` 2) | **Correcto**, también sin las escrituras por motor ni los registros `0xEB`/`0xEC` |

`0x16000012`/`0x2a` es el valor de AMD para cuatro motores de dos render backends cada uno (Tonga, Polaris10 en `ac_gpu_info.c`); el kernel de ps4-linux también le da a Gladius dos render backends por motor (`max_backends_per_se = 2`). Su configuración de rasterizado, la de Hawaii, supone cuatro. Así que `patch-crema-neo.py` informa, solo en modo Neo, 4 motores de 9 CU (36) y esa configuración de rasterizado. Mantiene 16 render backends para las consultas de oclusión (shadPS4 le da al modo Neo 16 pares de contadores de profundidad); las consultas de oclusión no se probaron.

### No se puede pedir el modo base

`sceKernelSwitchToBaseMode` (exportada por el stub `libkernel` del SDK, sin documentar) devolvió `0x80020001` (EPERM) al arrancar, y el proceso siguió en modo Neo. Así que el modo base no se puede pedir desde un título que ya corre.

### El ajuste MODO PS4 PRO

El modo de la consola no puede cambiar mientras el título corre: `sceKernelSwitchToBaseMode` devuelve EPERM, y la consola verifica su copia del `param.sfo` del título (`/system_data/priv/appmeta/<id del título>/`). Los builds de prueba 06.75–06.76 borraban el bit Neo de esa copia para el próximo inicio; la consola después no dejó iniciar OrbisDesk, diciendo que la aplicación estaba dañada, hasta volver a instalar el paquete. Así que nada escribe esa copia.

En cambio, el paquete lleva el bit Neo y, en una Pro, el ajuste elige qué usa RADV. SISTEMA > MODO PS4 PRO, debajo de CURSOR AL BOTÓN DEL DIÁLOGO:

- **Encendido** (por defecto en una Pro): a RADV se le dicen 4 motores de shaders, 36 CU y 16 render backends, con la configuración de rasterizado de arriba.
- **Apagado** (`ps4pro=off` en `overlay.ini`): RADV mantiene los 2 motores, 18 CU y 8 render backends de la PS4 base. La consola sigue en modo Neo, con su reloj de 911 MHz, 5 GiB de memoria directa y salida a 1080p, y los arreglos de dibujo siguen, porque el hardware sigue corriendo 4 motores. En 06.67 esta combinación dibujó bien NFS Most Wanted.
- RADV lee el ajuste al crearse cada dispositivo Vulkan, así que vale para los juegos y programas que se abran después del cambio; el escritorio mantiene el dispositivo con el que arrancó.
- En una PS4 base, o con un paquete armado con `--no-neo`, la opción aparece en gris y apagada.

## Fuentes

- La posición del bit sale de `PSFAttributes` de shadPS4 (`src/common/elf_info.h`: `BitField<23, 1, u32> support_neo_mode`). Su `sceKernelIsNeoMode` devuelve verdadero solo cuando la consola es una Pro **y** el bit está puesto (`src/core/libraries/kernel/process.cpp`). La corrida en hardware de arriba lo confirma.
- El SDK OpenOrbis (v0.5.4) declara `sceKernelIsNeoMode`, `sceKernelHasNeoMode` y `sceKernelIsAuthenticNeo` en `include/orbis/libkernel.h`, y su stub `libkernel` las exporta junto con `sceKernelGetMainSocId`, `sceKernelGetCpuFrequency` y `sceKernelSwitchToBaseMode`.
- Sin confirmar: las páginas de psdevwiki sobre `param.sfo` y la PS4 Pro rechazaron el acceso automatizado (HTTP 403), así que no se revisó ahí la descripción oficial del bit ni algún bit relacionado de `ATTRIBUTE2`.

## Gráficos: lo que se le dice a RADV

RADV corre sobre la GPU de la consola a través del winsys de PS4 (`src/amd/common/ac_ps4_drm.c`, la copia de Crema, armada por `tools/vk-h0/build-mesa.sh`). Sus respuestas a las consultas de amdgpu son constantes de la GPU base: `CHIP_BONAIRE` (GFX7), 2 motores de shaders, 9 CU por motor (18 en total), 8 render backends, 800 MHz y tablas fijas de `GB_TILE_MODE`/`GB_ADDR_CONFIG`. En modo Neo `patch-crema-neo.py` cambia la cantidad de motores, CU y render backends y la configuración de rasterizado (arriba).

- **Tiling**: el modo Neo agrega un tiling alternativo que se aplica solo a recursos cuyo descriptor pone el bit `alt_tile_mode` (shadPS4 `image_info.cpp`). RADV nunca lo pone.
- **Sin cambiar**: las tablas de tiling y el reloj de 800 MHz que se le dice a RADV; la línea `PWNEO` registra los 911 MHz reales.

## Prueba en consola

1. Iniciar OrbisDesk. La línea `PWNEO` del log en una Pro: `model=pro neo_mode=1`; `PWSINK neo output rc=0 1920x1080 scanout=1920x1080` y `PWSINK neo scanout_warm rc=0`. En una PS4 base, `model=base neo_mode=0` y ninguna línea `PWSINK neo`.
2. Escritorio: menú Inicio, Explorer, WFM, cerrar y volver a abrir. Buscar `radv/ps4: GPU hang?`, `VK_ERROR_DEVICE_LOST` y mosaicos mal dibujados o faltantes.
3. NFS Most Wanted desde Big Picture (donde estaban el cuelgue y las franjas), y después el mismo juego desde el escritorio y desde su tile de inicio. El log de la corrida tiene `radv/ps4: neo mode: 4 shader engines, 36 CUs, 16 render backends, raster config 0x16000012/0x2a`.
4. Juegos, cada uno desde el escritorio, Big Picture y su tile: un juego DXVK de 64 bits, uno DXVK de 32 bits, uno wined3d de 32 bits, uno wined3d de 64 bits si hay alguno instalado, y un juego con dos mandos si se puede.
5. Cierre de gráficos, dos veces: vkcube, glxgears y vkspin, cerrando vkcube primero.
6. Comparación de FPS: la misma escena del mismo juego, misma configuración, MangoHud activo, un minuto cada una, con y sin `--neo`. Anotar FPS promedio, 1% low, ocupación de GPU y carga de CPU. Usar un juego limitado por GPU y uno limitado por CPU.

7. MODO PS4 PRO apagado, y después un juego: el log tiene `radv/ps4: neo mode, PS4 PRO MODE off: 2 shader engines, 18 CUs, 8 render backends` para el dispositivo de ese juego, y la imagen se ve bien; encendido de nuevo, y un juego: la línea de 4 motores. En una PS4 base la opción aparece en gris.

Con `--no-neo` el paquete es el de antes de este cambio más la línea `PWNEO`; el código del sink y de RADV de arriba corre solo en modo Neo.
