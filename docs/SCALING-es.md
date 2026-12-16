# Escalado (experimental)

[English](SCALING.md) | [Español](SCALING-es.md)

OrbisDesk siempre muestra una imagen de 1280x720: los dos buffers de VideoOut tienen ese tamaño ([pw_wine_sink_ps4.c](../platform/ps4/pw_wine_sink_ps4.c)), y la consola la escala al televisor. Hasta ahora el compositor tomaba cada píxel del escritorio del píxel de origen más cercano ([screen.frag](../native/hw_sink_gpu/screen.frag)). Un juego a 1024x768 o 1366x768 se achicaba a 720p descartando filas y columnas, y uno a 960x540 se agrandaba en bloques. La entrada **ESCALADO** del overlay (`SCALING` en inglés, sección GRÁFICOS, después de ESTIRAR) elige, por programa, cómo se escala la imagen de un programa Vulkan.

| Valor | Palabra en `overlay.ini` | Qué hace |
| --- | --- | --- |
| NITIDO (`SHARP`) | ninguna (sin línea) | Píxel más cercano, como antes. Es el valor por defecto |
| SUAVE (`SMOOTH`) | `bilinear` | Bilineal: 4 píxeles de origen por píxel de salida |
| FSR | `fsr` | EASU de FSR 1 de AMD: 12 píxeles de origen, un núcleo tipo Lanczos estirado a lo largo de los bordes y limitado a los 4 píxeles más cercanos para que no haga halos |
| FSR+ | `fsrsharp` | EASU sobre píxeles de origen afilados antes con el RCAS de FSR 1 (a la mitad de su fuerza) |

La elección se guarda como `scaler.<exe>=<palabra>` en `C:\orbis\overlay.ini` y se aplica enseguida al programa en primer plano, como ESTIRAR (`PWOVERLAY scaler=<palabra> program=<exe> why=<motivo>`).

## Dónde se aplica

## RESOLUCIÓN

GRÁFICOS > RESOLUCION, por programa, elige el modo de pantalla con el que arranca el juego: 960X540, el del escritorio en el medio (se muestra con su tamaño, como `1280X720`; sin línea, el modo queda como está; es el predeterminado) o 1920X1080. Se guarda como `resolution.<exe>=960x540|1920x1080` en `C:\orbis\overlay.ini` y kernelbase lo lee la próxima vez que el programa arranca como guest (`ps4_guest_set_resolution`, tools/build-guest-hw.py): después de que W248 anota el modo del escritorio, fija el elegido (`PWSINK mode resolution guest=<exe> 1280x720 -> <an>x<al> result=<r>`), y W248 vuelve a poner el del escritorio cuando el guest termina. La ventana a pantalla completa en ese modo se muestra sobre toda la salida (W248, W265), así que 960X540 se agranda y 1920X1080 se achica, con el filtro de ESCALADO.

- Un juego que después fija un modo propio (su propia opción de resolución) lo sigue haciendo: manda la elección del juego.
- Solo guests (lanzamientos desde el escritorio, Big Picture y tile en los mundos compartidos, 32 y 64 bits). Los procesos separados y exclusivos todavía no.
- win32u (tools/build-win32u-ps4.py) acepta 960x540 como el modo de 1280x720 a ese tamaño sin ofrecerlo: la lista de modos sigue siendo la de W265. Ofrecido (06.40), corría un lugar cada modo más grande en la lista ordenada, y GTA IV, que guarda su modo por posición, arrancaba en 1152x864 en vez de 1280x720 (06.42 run-0054). Un juego no puede elegir 960x540 en sus propias opciones.
- FSR está pensado para agrandar, así que 960X540 con FSR o FSR+ es la combinación para ganar FPS.


- **Solo a las capas de imagen:** la imagen que presenta un programa Vulkan, leída donde la dejó el WSI headless de Mesa. Los juegos DXVK, vkd3d y Vulkan son capas de imagen, y también los caminos Vulkan y Zink de wined3d. Las ventanas GDI, el escritorio, el puntero, el overlay de título y la página de Steam siguen con el píxel más cercano.
- **A cualquier escala.** En el centro de un píxel (una imagen mostrada 1:1) FSR devuelve el píxel tal cual y FSR+ solo afila. FSR está pensado para agrandar; en una reducción chica (de 1366x768 a 1280x720) actúa como un filtro suavizante.
- **Generación de cuadros:** el cuadro generado es una pila con la imagen del juego reemplazada, así que se escala igual.
- **MangoHud** dibuja dentro de la imagen del juego, así que su texto se escala con ella.

## Cómo se construye

- `screen.frag` se compila una tercera vez con `-DFILTERS` ([build-wine-hardware.py](../tools/build-wine-hardware.py), `screen_frag_filter.h`).
- El build sin FILTERS no cambia: su SPIR-V es byte por byte el de origin/dev antes de este cambio, tanto en el build con imágenes como en el `POOL_ONLY`. NITIDO usa ese build, así que no cuesta nada nuevo.
- [hw_sink_gpu.c](../native/hw_sink_gpu/hw_sink_gpu.c) crea el pipeline filtrado después de que el pipeline de imágenes pasa su chequeo de FLAT (W153), y revisa el filtrado por su cuenta. Si falla o usa FLAT, solo se apagan los filtros y todos los valores dibujan como NITIDO. Líneas esperadas:

```text
PWSINK gpu_images shader=address flat=0
PWSINK gpu_filters on flat=0                 (o: gpu_filters off: the compiled shader uses FLAT | could not be checked | no pipeline)
PWSINK filter=<0..3> available=<0|1>         (cuando cambia la elección del programa en primer plano)
```

- El filtro es una décima constante push. La rama que la lee depende solo de esa constante y de las banderas de la capa, así que es uniforme en todo el wave (W149). Cada muestra se lee en una posición acotada, como la base uniforme más un desplazamiento de 32 bits, la forma que compila a MUBUF en GFX7 (W153).
- El sink pasa la elección del programa en primer plano antes de cada dibujo en la GPU (`pw_sink_gpu_set_filter`).

## Chequeo en el host

```sh
python3 tests/test_scaler_host.py
```

Dibuja [screen.frag](../native/hw_sink_gpu/screen.frag) en sus dos builds sobre lavapipe de Mesa, con una capa de imagen leída por su dirección de buffer como la arma el sink ([scaler_host_check.c](../tests/scaler_host_check.c)). Resultado del 2026-12-14 (llvmpipe, LLVM 15.0.7):

| Chequeo | Resultado |
| --- | --- |
| NITIDO con el build FILTERS es igual al build común, palabras BGRA y RGBA | idénticos |
| 1:1, SUAVE y FSR | exactamente el origen (peor diferencia 0) |
| Una rampa agrandada 4x, SUAVE y FSR | a 1 nivel de la rampa real |
| Un borde duro agrandado 4x | FSR queda dentro de los colores del borde (40..200); 2 píxeles intermedios contra 4 del bilineal. FSR+ 36..204 |
| Textura agrandada 4x | desvío estándar FSR 31,4, FSR+ 36,9 |
| Una capa sobre parte del escritorio | negro afuera, su color adentro, con todos los valores |

Esto es solo el comportamiento de referencia del shader en el host. No dice nada de la GPU de la PS4: FLAT, costo ni cómo se ve en un televisor.

## Lo que todavía no se sabe (hace falta la consola)

- Si ACO compila el build FILTERS sin FLAT en la PS4 (línea `PWSINK gpu_filters`).
- El costo por cuadro. El filtro corre una vez por píxel de salida del rectángulo del juego: como mucho 1280x720 píxeles, con 12 lecturas cada uno en FSR. El tiempo de dibujo del compositor está en las líneas de tiempos del sink.
- Cómo se ve. La prueba sugerida: un juego a 960x540 o 1280x720 con cada valor, y uno a 1024x768.

## Próximos pasos

1. Prueba en consola: `PWSINK gpu_filters on`, cada valor en un juego DXVK a 960x540 y a 1366x768, un juego wined3d de 32 bits, GENERAR CUADROS con FSR, y el escritorio, una ventana GDI y el puntero sin cambios.
2. Si FSR+ queda demasiado fuerte o demasiado suave, la fuerza es una constante (`sharpness` en `filtered`) y podría pasar a ser una opción.
3. Un preset que fije la resolución del propio juego (960x540 o 1280x720) es un cambio aparte. Le corresponde al juego o al escritorio virtual de Wine, no al compositor.
