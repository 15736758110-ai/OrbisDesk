# El menú del overlay con L3+R3 (04.31)

[English](OVERLAY_MENU.md) | [Español](OVERLAY_MENU-es.md)

Al apretar L3 y R3 juntos se abre el menú de OrbisDesk sobre el programa en curso. El programa sigue corriendo, y el mando maneja sólo el menú hasta que se cierra. Desde 04.31 el menú es un menú de acceso rápido: una barra de íconos de secciones a la izquierda y los ajustes de la sección elegida a la derecha, que se cambian ahí mismo.

El código es `native/hw_overlay.c` (`draw_panel`, `panel_input`), con el selector de perfiles en `native/hw_overlay_profiles.inc.c`. Las claves existentes siguen siendo compatibles.

## Perfiles de ejecutables (04.57)

Todas las secciones tienen un encabezado seleccionable del EXE. Subí desde el primer ítem, o desde RENDIMIENTO en la barra, y apretá X sobre el nombre. Una lista nativa desplazable muestra los últimos ejecutables iniciados, incluidos programas cerrados o fallados, y los perfiles guardados del overlay. Se excluyen File Manager (`wfm.exe`), Explorer y los ejecutables internos de servicios y del host; los nombres se deduplican sin distinguir mayúsculas. No hay explorador de archivos.

**Agregar EXE** abre un campo local con teclado en pantalla: ingresá un nombre como `hl2.exe`, no una ruta, y apretá OPTIONS o Enter. Este teclado no envía teclas a la aplicación en ejecución. Círculo vuelve a la lista; L1/R1 mueven el cursor, Cuadrado borra, L2 cambia Shift y R2 cambia los símbolos.

Al abrirse, el editor elige el programa actual del runtime, o el último nombre elegible si está al frente el escritorio. El perfil permanece fijo hasta elegir otro o reabrir el menú, aunque arranque o cierre un programa. EN EJECUCIÓN refleja el seguimiento de inicios/cierres, no una detección independiente de la ventana al frente. Los hosts de servicios y dispositivos de Wine en segundo plano (`services.exe`, `winedevice.exe`, `plugplay.exe`, `rpcss.exe`, `svchost.exe`, `wineboot.exe`, `winemenubuilder.exe`, `conhost.exe`) no se siguen: cambiar el CONTROL reinicia el dispositivo del mando y arranca `services.exe`, que no debe quedarse con los ajustes en curso del juego (ALPHA-4 04.44, GTA III). El historial conserva 128 nombres y su arquitectura conocida como `profile.<exe>=0|32|64` en `overlay.ini`, separados de los 64 lugares de preferencias; las preferencias guardadas también aparecen si salen del historial. Los inicios anteriores a esta función necesitan una preferencia del overlay ya guardada o agregar el nombre manualmente. No se enumeran AppDefaults que sólo existan en el registro.

FPS, generación de cuadros, estirar, cursor, tipo de control y mapeo de teclas editan el EXE elegido. Los cambios se aplican de inmediato sólo si es dueño de los ajustes actuales del runtime; otro perfil aplica en su próximo inicio sin alterar los ajustes ni la entrada en curso. El pie indica este alcance. Renderer siempre aplica al próximo inicio, mediante el puente existente de Wine AppDefaults del escritorio; un EXE conocido como de 64 bits conserva la restricción de sólo 32 bits después de reiniciar. Un pedido de renderer en curso impide cambiar de perfil hasta completarse/vencer y sobrevive al cierre del programa. Si falla el guardado de preferencias, conserva los valores anteriores en memoria y en disco. Los mapeos se guardan de forma atómica.

Estadísticas, emulación de mouse de la sesión, teclado común y Cerrar el programa siguen actuando sobre la sesión/ventana actual, independientemente del perfil elegido; el idioma sigue siendo global. Para comparar renderers de Portal, elegí/agregá `hl2.exe`, guardá GRÁFICOS → RENDERER → WINED3D + OPENGL y volvé a iniciar el juego. Esto no establece la causa del cierre.

Validación: las pruebas de host ejercitan el aislamiento del overlay real, persistencia, fallos de guardado, respuestas del renderer para un EXE cerrado durante el cierre de otro, filtrado interno, conservación de arquitectura, navegación, teclado local de nombres y mapeo inactivo. Las vistas previas en cada idioma del overlay usan las funciones nativas reales de dibujo y la compilación para PS4 pasa. La interacción física y la compatibilidad de Portal quedan pendientes de pruebas en consola.

### Inicio y recuperación del renderer (04.58)

La corrida física de la 04.57 mostró una dependencia de inicio: el consumidor del registro recién arrancaba al intentar abrir el primer programa, dejando un GET desde el escritorio en LEYENDO indefinidamente. Explorer ahora inicia un worker de registro independiente al inicializar el escritorio. Usa el protocolo nativo existente y las reglas de lectura/escritura de Wine AppDefaults; la marca nativa de pedido tomado admite un solo consumidor, incluso si también corre el cerrador anterior del juego. No hace falta abrir un juego para inicializarlo.

Todos los pedidos GET y SET tienen ahora un límite de tres segundos, incluso un GET que ningún worker haya tomado. Si falla la lectura aparece **SIN RESPUESTA; X: REINTENTAR**, en vez de un renderer predeterminado; X vuelve a leer. Los errores de lectura son visibles y un reintento exitoso permite editar. Un SET fallido conserva el aviso de error al guardar; no informa éxito. Las pruebas de host cubren timeouts con/sin consumidor, reintento, errores, un único consumidor y el parser del worker. Compilan el PE de Explorer y el overlay nativo; falta validar físicamente esta corrección.

### Intercambios del control

CONTROLES suma dos interruptores independientes, apagados por defecto y guardados para el EXE elegido: **INTERCAMBIAR STICKS** (`swapsticks.<exe>=on`) intercambia los dos ejes de los sticks izquierdo/derecho y L3/R3; **INVERTIR A/B Y X/Y** (`swapbuttons.<exe>=on`) intercambia Cruz/Círculo y Cuadrado/Triángulo. Intercambiar sticks pasa una función de mouse del stick izquierdo al stick físico derecho y viceversa, sin reescribir el perfil de teclas.

**MOUSE STICK DERECHO** (05.22) reemplaza el interruptor MOUSE de toda la sesión. Viene apagado y se guarda por EXE como `rstickmouse.<exe>=on`. Encendido, el stick derecho mueve el mouse con movimiento relativo, también en modo juego, y eso pisa el uso que el juego hace de ese stick: XInput, DirectInput y el reporte DualSense lo ven centrado, y R3 sigue siendo un botón. Sin él, un juego que lee XInput (modo juego, por ejemplo GTA III) no tiene puntero por stick y sólo el touchpad mueve el mouse. El touchpad sigue siendo mouse en ambos casos. Con INTERCAMBIAR STICKS también encendido, primero se aplica el intercambio, así que cada stick conserva el rol que se le dio: el stick físico izquierdo es el mouse y el físico derecho es el stick izquierdo del juego.

Ambos usan el mismo alcance inmediato/al próximo inicio que los demás ajustes del perfil. La entrada se transforma una sola vez, después de que el overlay y los menús nativos de Steam lean el mando físico y antes de publicar el estado del control o generar eventos de mouse/teclas. Así XInput, las rutas HID/DualSense y los perfiles de teclas/mouse comparten la misma disposición lógica. Los botones de confirmar/volver y la navegación del overlay no cambian; el teclado/mouse USB tampoco. No se agregan lecturas de configuración durante el sondeo de entrada. Las pruebas de host cubren todas las combinaciones de botones frontales/clics, direcciones de ejes, ambos interruptores juntos, persistencia, reversión ante fallos y aislamiento de perfiles inactivos; falta probar el comportamiento en consola.

## Disposición

- **Barra.** Un ícono por sección: RENDIMIENTO (rayo), GRÁFICOS (monitor), CONTROLES (mando), SISTEMA (engranaje). SALIR es el ícono de encendido al pie de la barra, en rojo. La sección elegida lleva una barra de acento a su izquierda.
- **Sección.**
  - El título de la sección, y `ORBISDESK L3+R3` a la derecha.
  - Todas las secciones muestran el encabezado seleccionable `PERFIL DE EXE` descrito arriba, con el perfil a editar y un indicador EN EJECUCIÓN/CERRADO.
  - Después vienen los ítems, cada uno en una de tres formas:
    - un interruptor: sí o no, con la perilla a la derecha y la pista en color de acento cuando está en sí;
    - un deslizador de pasos para una elección. El paso vigente se nombra en color de acento, y la perilla queda en el paso pendiente. El nombre completo del valor pendiente va a la derecha del nombre del ítem, en color de acento mientras difiere del vigente;
    - una acción, con `>` a la derecha.
- **Franja de abajo**, como en las páginas del cliente nativo de Steam (`native/steam/steam_ui.c`):
  - una línea de acento;
  - la ayuda del ítem elegido (en la barra, la del primer ítem de la sección);
  - los botones en la última línea, con la forma del cliente de Steam (`X: GUARDAR     O: VOLVER`).

Los colores son los del cliente de Steam: página `#1b2838`, franja `#171a21`, resaltado `#2a475e`, acento `#66c0f4`. El panel ocupa 540 de los 1280 píxeles de la salida.

## Secciones e ítems

| Sección | Ítem | Forma | Se guarda |
| --- | --- | --- | --- |
| RENDIMIENTO | LÍMITE FPS: no, 30, 60, auto | deslizador | por programa, `fpslimit.<exe>=` |
| | GENERAR CUADROS | interruptor | por programa, `framegen.<exe>=on` |
| | ESTADÍSTICAS: la lectura propia, o la tecla de MangoHud | interruptor, o `MANGOHUD` | no se guarda |
| GRÁFICOS | ESTIRAR | interruptor | por programa, `stretch.<exe>=on` |
| | RENDERIZADO: DXVK o wined3d, Vulkan u OpenGL | deslizador | por programa de 32 bits, registro de Wine (desde el próximo arranque) |
| | RESOLUCION: 960x540, la del escritorio (predeterminada), 1920x1080, el modo de pantalla con el que arranca el juego ([escalado](SCALING-es.md#resolución)) | deslizador | por programa, `resolution.<exe>=`, próximo arranque |
| | ESCALADO: nítido (vecino más cercano, como antes), suave (bilineal), FSR, FSR+ ([escalado](SCALING-es.md)) | deslizador | por programa, `scaler.<exe>=` |
| | VERSIÓN DE DXVK: 2.7.1 (predeterminada), 3.1.1 (experimental), 2.7.1 ASYNC o 3.1.1 ASYNC | desplegable | por programa, `dxvk.<exe>=`, desde el próximo arranque |
| CONTROLES | CONTROL: genérico, Xbox 360, Xbox One, DualSense | deslizador | por programa, `pad.<exe>=` |
| | INTERCAMBIAR STICKS | interruptor | por programa, `swapsticks.<exe>=on` |
| | INVERTIR A/B Y X/Y | interruptor | por programa, `swapbuttons.<exe>=on` |
| | MOUSE STICK DERECHO (05.22) | interruptor, apagado por defecto | por programa, `rstickmouse.<exe>=on` |
| | CURSOR: juego, siempre, oculto | deslizador | por programa, `cursor.<exe>=` |
| | MAPEO DE TECLAS (04.36) | acción: una pantalla con los botones del mando y sus teclas | por programa, `C:\orbis\padmaps\<exe>.ini` |
| | TECLADO | acción: el teclado en pantalla | no |
| SISTEMA | MODO DE EJECUCIÓN: automático, en el escritorio, procesos separados, exclusivo, exclusivo x86 | deslizador | por programa, registro de Wine, como winecfg (desde su próximo inicio) |
| | DLL OVERRIDES: un preset y cada DLL en Wine o nativa | acción: una pantalla con las DLL del programa | por programa, `AppDefaults\<exe>\DllOverrides`, como winecfg (desde su próximo inicio) |
| | CURSOR AL BOTÓN DEL DIÁLOGO: al abrirse un mensaje o diálogo, el cursor salta a su botón predeterminado (Aceptar, Sí; si no, el primer botón) y uno modal lo devuelve al cerrarse, si sigue sobre el diálogo. Encendido por defecto, para todos los programas, por encima del SPI_SETSNAPTODEFBUTTON de cada programa; se lee al abrirse cada diálogo (#215) | interruptor | `snaptobutton=off` (encendido no escribe línea) |
| | MODO PS4 PRO: en una PS4 Pro, los juegos y programas usan la GPU completa de la Pro (4 motores de shaders, 36 CU); apagado, 2 motores como en una PS4 base, mientras la consola sigue en modo Neo. Encendido por defecto en una Pro; gris y apagado en una PS4 base. Se lee al crearse el dispositivo Vulkan de cada programa ([modo PS4 Pro](PS4_PRO_NEO-es.md)) (#354) | interruptor | `ps4pro=off` (encendido no escribe línea) |
| | COMPARTIR AJUSTES | acción: un código QR con los ajustes del perfil elegido para un reporte de compatibilidad | `C:\orbis\compat\<exe>.txt` (solo lectura) |
| | IDIOMA: español, inglés, portugués, francés, alemán, italiano, turco, al pie de la sección | deslizador | `lang=` |
| STEAM (05.83) | MODO DE INICIO: directo, emulador de Steam API, emulación completa, ColdClient + SteamStub, Steam de Valve (Online) | deslizador | por juego de Steam, `.orbisdesk-launch-mode.txt` en su carpeta, que escribe el cliente de Steam al cerrar el juego |
| | STEAM BIG PICTURE (05.86: solo acá) | acción | no |
| SALIR | CERRAR EL PROGRAMA (VOLVER AL ESCRITORIO para un programa que corre solo) | acción | no |

Las versiones alternativas de DXVK se eligen antes de que el proceso raíz de Wine cargue sus DLL gráficas, así que solo
se aplican a un juego que corre solo (**Exclusivo**); el escritorio compartido sigue con 2.7.1. Elegir una alternativa
guarda el modo de ejecución del juego y lo pasa a Exclusivo; volver a 2.7.1 restaura el modo guardado
(`dxvkmode.<exe>=` en `overlay.ini`). Pasar de una alternativa a otra deja el modo como está. Las opciones ASYNC son
dxvk-gplasync, iniciado con `DXVK_ASYNC=1`: un pipeline que todavía no se compiló se salta en ese dibujo en lugar de
frenar el cuadro. El loader registra `PWDXVK selected=<versión>`.

Un programa que inicia un juego que corre solo, y que está configurado para correr en un proceso separado (por ejemplo
`gta4Browser.exe`), arranca como proceso propio en lugar de reemplazar al juego (`PWSEP alone_started`).

En una PS4 Pro (12.50), GTA IV arrancó con cada opción y la generación de cuadros produjo cuadros con las cuatro. 2.7.1
mantuvo los tiempos de cuadro más parejos; 3.1.1 y las dos ASYNC no fueron más rápidas. Con la 06.37 las alternativas
cargan la capa de MangoHud, así que su fila de FPS dice FG; esa build todavía no se probó en la consola.

`overlay.ini`, `padtype.txt` y los valores del registro se escriben igual que antes. Los archivos existentes no necesitan cambios.

El ítem de GRÁFICOS ahora se llama RENDERIZADO, para no repetir el nombre de la sección; sus mensajes también dicen RENDERIZADO. CONFIG ahora es SISTEMA → IDIOMA. Desde 05.81 IDIOMA va al pie de SISTEMA, después de un espacio vacío, y STEAM BIG PICTURE pasó de SISTEMA a SALIR, debajo de CERRAR EL PROGRAMA. Desde 05.86 STEAM BIG PICTURE está solo
en STEAM, debajo de MODO DE INICIO, y ya no en SALIR. En 05.84 y 05.85 no estaba en ninguna de las dos.

RENDERIZADO sólo se aplica a programas de 32 bits, así que queda en gris para uno de 64:

- Muestra `SOLO 32 BITS`, sin deslizador. La línea de botones es `O: VOLVER`, y X sólo muestra el aviso `RENDERIZADO: SOLO PROGRAMAS DE 32 BITS`.
- Cómo sabe el menú de qué mundo es un programa: el lanzamiento de invitados de kernelbase avisa de cada programa por la biblioteca Unix de xinput. Un invitado de 64 bits llama por su tabla de 64 bits y uno de 32 por la de WoW64 (`tools/build-xinput-hw.py`). El overlay guarda la respuesta de los últimos 16 programas y registra `PWOVERLAY program <exe> bits=64|32`.
- Un programa del que no se sabe el mundo mantiene RENDERIZADO habilitado, como antes.

## Idiomas

SISTEMA → IDIOMA ofrece español (`lang=es`), inglés (`en`), portugués (`pt`, con redacción de Brasil), francés
(`fr`), alemán (`de`), italiano (`it`) y turco (`tr`). Se aplica en el momento y se guarda en `C:\orbis\overlay.ini`; sin una línea
`lang=` el menú está en inglés. El valor del ítem muestra el nombre completo del idioma pendiente (`ESPAÑOL`,
`PORTUGUÊS`, `FRANÇAIS`...), y el deslizador de abajo muestra un código corto por posición: `ES EN PT FR DE IT TR`.

Los diálogos propios de OrbisDesk en el escritorio, los que preguntan antes de reiniciarse para ejecutar solo un
programa o avisan que un programa ya está abierto (`tools/build-guest-hw.py`), siguen el mismo ajuste en los siete
idiomas; sin una línea `lang=` están en inglés. Leen `overlay.ini` cada vez que se abre uno.

Todos los textos del menú, los nombres de los botones de MAPEO DE TECLAS y la etiqueta `SALIDA` de las estadísticas
salen de una tabla por idioma. La fuente de 5×7 dibuja las letras acentuadas que necesitan estos idiomas como una letra
base más una marca: agudo, grave, circunflejo, tilde y diéresis arriba de la letra, y la cedilla (`Ç`, `ç`) debajo de
la línea base. La `ß` alemana tiene su propio glifo; en mayúsculas se escribe `SS`. El turco suma `Ğ ğ` (breve), `İ` (punto), `Ş ş` (cedilla) y la `ı` sin punto. Cada traducción mantiene cada texto
dentro del largo de la más larga de sus versiones en español e inglés, y cada aviso dentro de su búfer de 47 bytes,
así entran en los diseños existentes.

## Navegación

| Dónde | Arriba / abajo | Derecha | Izquierda | X | O |
| --- | --- | --- | --- | --- | --- |
| Barra | la sección (SALIR incluida, en ciclo) | entra a la sección | — | entra a la sección | cierra el menú |
| Sección, una elección | el ítem (en ciclo) | el valor siguiente (se detiene en el último) | el anterior (se detiene en el primero) | guarda el valor pendiente | vuelve a la barra |
| Sección, un interruptor o una acción | el ítem | — | vuelve a la barra | lo cambia, o la hace | vuelve a la barra |

- Una elección sólo se guarda con X, como antes.
- Al salir de su ítem, de la sección o del menú, el valor pendiente vuelve al vigente.
- El menú se abre en la barra, en RENDIMIENTO. Desde 04.36 lo hace siempre: 04.31 lo reabría en la última sección usada, que después de cerrar un juego casi siempre era SALIR.
- L3+R3 lo cierra desde cualquier lugar.
- El teclado y sus botones no cambian. O en el teclado sigue cerrando todo el menú.

SALIR pide dos pulsaciones: X en la barra entra a la sección, y X en CERRAR EL PROGRAMA lo cierra. La ayuda avisa que el programa no pregunta y que lo no guardado se pierde.

## MODO DE EJECUCIÓN y DLL OVERRIDES

SISTEMA → MODO DE EJECUCIÓN y SISTEMA → DLL OVERRIDES cambian, para el perfil de EXE elegido, los mismos ajustes que
winecfg: Applications → Execution mode, y Libraries. Se aplican en el próximo inicio del programa, así que la banda dice
`PERFIL ELEGIDO: PRÓXIMO INICIO`. Los lee y escribe el worker de registro de Explorer, el mismo que usan RENDERIZADO y
COMPARTIR AJUSTES; mientras responde los ítems dicen `LEYENDO...`, y si no responde en 3 segundos, `SIN RESPUESTA; X:
REINTENTAR`.
Desde 05.84 también responde un programa que corre solo (una tile del Home de PS4, un programa de 32 bits relanzado
solo): no tiene Explorer, así que ntdll carga `pwregworker.dll` al iniciarlo, el mismo worker compilado para las dos
arquitecturas (`native/pwregworker.c`, `tools/build-pwregworker.py`, `platform/ps4/pw_regworker_start.inc.c`). En
05.83 Titan Quest solo (32 bits) mostraba `SIN RESPUESTA`.

- **La ruta del programa.** Si el programa arrancó en esta sesión, el menú pasa su ruta completa y el worker la
  guarda en `HKCU\Software\OrbisDesk\Programs\<exe>`. Si no, el worker usa la ruta guardada, o la del único perfil
  de ejecución cuya ruta termina en ese nombre. Sin ruta se usa solo el nombre: el modo va a `AppDefaults\<exe>`, y
  DLL OVERRIDES lista solo los overrides que el programa ya tiene.
- **MODO DE EJECUCIÓN** escribe `OrbisExecutionMode` en `AppDefaults\<exe>`, el `Mode` de cada perfil de ejecución
  cuya ruta termina en ese nombre, y el perfil de la ruta del programa. Automático y en el escritorio se rechazan
  (`MODO: SUS DLL NECESITAN PROCESOS SEPARADOS`) mientras el programa tenga overrides de DLL que el escritorio
  compartido no puede respetar, como en winecfg.
- **DLL OVERRIDES** es una acción. Su valor es el preset con el que coinciden los overrides (`DIRECTDRAW POR
  HARDWARE`), o `PERSONALIZADO` seguido de las DLL nativas cuando entran. X abre una pantalla sobre toda la salida,
  con el estilo de COMPARTIR AJUSTES, que vuelve a leer el programa:
  - una fila **PRESET**: izquierda y derecha recorren los presets que el programa puede usar y llenan toda la lista de
    una vez; una lista que no coincide con ninguno muestra `PERSONALIZADO`. Una flecha aparece solo hacia un preset que
    existe; un programa que no usa ninguna DLL con preset solo tiene `WINE, SIN OVERRIDES`, sin flechas y con `O: VOLVER`
    solo (05.82). Los presets son los valores de Wine y los
    que tienen una API que importa el programa (su EXE o una DLL a su lado) y cuyas DLL de reemplazo están instaladas:
    DXVK D3D11, VKD3D-Proton D3D12, DirectDraw por hardware, DirectInput de OrbisDesk, el proveedor OpenGL nativo y el
    DInput8 propio del juego primero ([la lista que usa winecfg](../platform/ps4/pw_dll_presets.h));
  - **juegos conocidos** (05.88, issue 216): presets de juegos cuya configuración que funciona ya se conoce, cada uno
    con el nombre de su EXE, sus DLL y su modo de ejecución ([la tabla](../platform/ps4/pw_dll_preset_table.h)): Titan
    Quest (`TQ.exe`, `dxgi` nativa, Exclusivo) y MDK (`MDKD3D.EXE`, `dxgi` nativa, Exclusivo x86). El juego conocido
    del propio programa viene justo después de `WINE, SIN OVERRIDES`, con el nombre `TITAN QUEST (CONOCIDO)` y una
    línea bajo PRESET que dice qué modo elige; los otros juegos conocidos van al final, para un EXE con otro nombre.
    Elegir uno también elige su modo: la línea del modo de ejecución lo muestra, y X guarda la lista y el modo juntos
    (el worker del registro escribe primero el modo). Los presets de TQ y de MDK tienen las mismas DLL; se muestra el
    que se eligió en la pantalla y, si no, el del propio programa. Son los mismos valores que una instalación nueva
    siembra en `user.reg` (`tools/build-wine-hardware.py` los compara con la tabla);
  - X en la fila PRESET, sin nada cambiado, abre la **lista de presets**: primero los juegos conocidos (el del propio
    programa marcado `(RECOMENDADO)`), después `WINE, SIN OVERRIDES` y los presets que permiten sus imports, y al final
    `PERSONALIZADO` (la lista actual). X aplica uno y O vuelve; nada se guarda hasta X en la pantalla de DLL;
  - una fila por DLL de esos presets, y después los otros overrides del programa (12 como máximo), cada una `WINE`
    (sin override) o `NATIVA` (`native,builtin`, o el orden nativo primero ya guardado). Un orden que dejó winecfg y
    no es ninguno de los dos, como `builtin`, queda como tercera opción. Un `*` marca una DLL distinta de lo guardado;
  - **+ AGREGAR DLL** (05.83), mientras la lista tiene lugar: X abre una lista de las DLL que importa el EXE y de las
    que están a su lado con su arquitectura que todavía no son filas, y después `ESCRIBIR UN NOMBRE...`, que abre el
    teclado en pantalla (OPTIONS agrega; `.dll` es opcional). La fila nueva entra como `NATIVA` y la X de la lista la
    guarda, como "New override for library" de winecfg. D3D8 y D3D9 se rechazan ahí: son de RENDERIZADO. Desde 05.84
    `ESCRIBIR UN NOMBRE...` va primero, y después de las sugerencias propias del EXE la lista ofrece, atenuadas, las
    que ofrece el combo de winecfg (las DLL de la carpeta builtin de Wine, `wine/lib/wine/<arch>-windows`) y las DLL
    de sistema del prefijo de la arquitectura del programa (`system32`, `syswow64`), filtradas como las filtra winecfg
    (sin `wine*`, sin las de 16 bits, ninguna de su lista solo-builtin); izquierda y derecha pasan de página. En el
    teclado, la línea bajo el nombre lista las coincidencias, y R1 al final del nombre lo completa con la primera. En
    05.83 Titan Quest no recibía ninguna sugerencia mientras winecfg listaba 17;
  - el modo de ejecución, y si respeta los overrides elegidos.

  D3D8 y D3D9 quedan en RENDERIZADO: no se listan, y al guardar se conservan sus overrides. X guarda toda la lista
  (solo si algo cambió) y vuelve a SISTEMA; O la descarta. Arriba y abajo recorren las filas.
- **Procesos separados.** Los overrides que el escritorio compartido no puede respetar pasan un programa automático o
  en el escritorio a procesos separados al guardar, como hace winecfg; uno exclusivo sigue exclusivo solo si su
  reinicio respeta todos los overrides. La pantalla lo avisa antes de X (`EXCLUSIVO X86 NO RESPETA ESTOS OVERRIDES: AL
  GUARDAR, EL EXE PASA A PROCESOS SEPARADOS.`), y el aviso después (`OVERRIDES OK. MODO: PROCESOS SEPARADOS`).
  Desde 05.83 winecfg escribe ese modo en el registro cuando cambia su lista de Bibliotecas, como hace con la lista;
  antes esperaba a OK o Aplicar, y Cancelar dejaba los overrides guardados con el modo anterior.
- **Juegos conocidos en winecfg (05.88).** El Preset de Bibliotecas en winecfg lista los mismos juegos conocidos: el
  del propio programa como `Titan Quest (TQ.exe), recommended` justo después de Wine defaults, y los otros al final como
  `Known game: MDK (MDKD3D.EXE)`. Elegir uno escribe primero su modo de ejecución y después sus overrides, los dos en el
  registro en el momento, y la nota bajo la lista lo dice (`Known preset for Titan Quest (TQ.exe). It also sets
  Applications > Execution mode to exclusive.`).

## STEAM (05.83)

Una sección entre SISTEMA y SALIR, con un ícono de play en un círculo. **MODO DE INICIO** es el modo que elige
Triángulo en la página del juego en Big Picture ([modos de inicio](STEAM_BIG_PICTURE-es.md#modos-de-arranque)), para un
juego de la biblioteca de Steam que está abierto, lo haya iniciado Big Picture, su acceso directo o su tile del Home de
PS4. Big Picture le pasa al overlay el modo del juego, el
recomendado y los que no puede usar cuando Play lo inicia (`pw_hw_steam_modes`); izquierda y derecha saltean los que
no puede usar. X guarda la elección; nada cambia en la carpeta del juego mientras corre, porque sus archivos de Steam
pueden estar en uso. Al cerrar el juego, Big Picture toma la elección (`pw_hw_steam_mode_take`) y la aplica con el
mismo código que Triángulo (`ApplyLaunchMode`: el emulador restaurado o instalado, el estado y el perfil de ColdClient,
el archivo del modo, el plan de inicio y los accesos directos), así la carpeta del juego sigue siendo el único
registro del modo. Elegir de nuevo el modo en uso descarta la elección guardada. La banda explica el modo del cursor y
si es el recomendado.

Desde 05.84 también cuenta un juego que inició su tile o su acceso directo. El cliente de Steam escribe
`<app>.modes` junto al plan de inicio de cada juego instalado (`Z:\orbisdesk\steam\launch`): el nombre del juego, sus
modos como los ofrece Triángulo y sus ejecutables. El overlay encuentra el juego por el programa que se abre (no si dos
juegos comparten ese nombre). X escribe la elección en `<app>.next`; se aplica, con el mismo código, al cerrarse ese
programa (con el cliente de Steam cerrado: `pw_hw_steam_apply_pending`, sus pantallas solo van al registro), al elegir
la tile del juego o en Play de Big Picture, lo que pase primero.

Desde 05.86 la pestaña sigue al programa que muestra PERFIL DE EXE, no al juego que esté corriendo. Si ese programa es
el juego de Steam que corre, la pestaña funciona como arriba. Si es otro programa, busca un juego instalado de la
biblioteca cuyo `<app>.modes` liste ese programa. Un programa que no es de ningún juego (speed2.exe mientras corría
Balatro) muestra `--`. Antes mostraba los modos del juego que corría. Un juego cerrado (el perfil de Balatro con su
página de Big Picture abierta) ofrece sus modos desde el mismo archivo, con la elección guardada en `<app>.next` si la
hay. X escribe ese archivo, y el cliente de Steam lo aplica en el momento si está cerrado. Si no, lo aplica el próximo
inicio del juego: Play en Big Picture o su tile.

En 05.86, con Big Picture abierto en la página del juego, la página seguía mostrando el modo en uso mientras el
overlay mostraba la elección pendiente en `<app>.next`. Desde 05.87 la página del juego toma esa elección en menos de
un segundo, si no corre ningún programa del juego, y el overlay la despierta (`steam_ui_poke`). Una elección hecha con
Triángulo borra un `<app>.next` anterior, así el próximo Play no vuelve a poner la elección del overlay. Registro:
`PWSTEAM launch_mode overlay page app=... applied=...`.

Sin un juego de la biblioteca de Steam (un programa que no es de Steam en PERFIL DE EXE) el ítem muestra `--` y solo `O: VOLVER`. El
registro tiene `PWOVERLAY steam mode app=… next=… now=… live=…`, `PWOVERLAY steam found app=…`, `PWOVERLAY steam pending
app=… applied=…`, `PWOVERLAY steam mode taken app=… mode=…`, `PWSTEAM launch_mode overlay app=… mode=… applied=…` y
`PWSTEAM launch_mode pending app=… mode=… applied=…`.

## COMPARTIR AJUSTES

SISTEMA → COMPARTIR AJUSTES (X) abre una pantalla sobre toda la salida para el perfil de EXE elegido, como MAPEO DE
TECLAS. Le pide al worker de registro de Explorer el modo de ejecución y los DLL overrides, espera hasta tres segundos
(`LEYENDO EL REGISTRO...`) y después muestra:

- a la izquierda, un código QR sobre blanco del formulario de reporte de compatibilidad de la consola con todos los
  campos completos ([reportes de compatibilidad](COMPATIBILITY_REPORTS-es.md#exportar-la-configuración-compartir-ajustes));
- a la derecha, RESULTADO, la única elección de la pantalla (`SIN ELEGIR` hasta que izquierda o derecha elige
  FUNCIONA, JUGABLE CON PROBLEMAS, SOLO MENÚS o NO ARRANCA; se mantiene para el programa hasta que se comparte otro),
  y después los valores que contiene: juego, origen, consola (modelo y firmware), versión, arquitectura, modo de
  ejecución, renderizado, límite de FPS, generación de cuadros, estirar, control, app del layout de Steam, cursor, los
  intercambios, mouse en el stick derecho, mapeo de teclas y los DLL overrides, y después dónde se guardó el archivo
  de texto, `C:\orbis\compat\<exe>.txt`.

Mientras corre un juego que inició Steam Big Picture, Big Picture le pasa al overlay su programa, su nombre y su origen
(`pw_hw_share_game`), y el app id y el modo de inicio de un juego de Steam (`pw_hw_share_steam`); los borra cuando el
juego termina. Van solo al reporte de ese programa. Sin ellos, el origen sale de la carpeta desde la que arrancó el
programa. El modelo sale del control de PS4 Pro del lanzador (`pw_neo_pro`) y el firmware de
`sceKernelGetSystemSwVersion` (`pw_hw_firmware`, native/wine_hardware.c).

Izquierda y derecha cambian RESULTADO y rearman el código y el archivo en el momento; X vuelve a leer todo y reescribe
el archivo; O vuelve a SISTEMA. Solo lee ajustes, así que la banda dice
`PERFIL ELEGIDO: SOLO LECTURA`. Sin respuesta del registro, la pantalla lo dice y deja afuera el modo y los DLL
overrides. El intercambio con el registro es `<overlay-share-poll>` / `<overlay-share-result>` (native/hw_pad.c,
platform/ps4/pw_overlay_registry_guest.inc.c); la línea de configuración, el link y el texto del archivo los arma
[hw_share.h](../native/hw_share.h). Log: `PWOVERLAY share exe=… registry=0|1 mode=… dlls=… render=… source=…
status=<-1..3> game=0|1 layout=<app> url=… qr=<versión> saved=0|1`.

Validación: `tests/test_overlay_share_host.py` maneja el overlay real en el host (el ítem, un pedido, su respuesta,
una respuesta equivocada o tardía, el vencimiento, el archivo, la elección del resultado, un juego que inició Big
Picture, un perfil de 64 bits, sin perfil), decodifica el QR con un lector independiente y manda los campos del link,
como lo haría el formulario de la consola, a `tools/compat_report.py`. Todavía no está en un
paquete ni se probó en una consola.

## MAPEO DE TECLAS (04.36)

CONTROLES → MAPEO DE TECLAS le da a cada botón y dirección de stick una tecla o un clic del mouse para el perfil de EXE elegido. Es para juegos que sólo leen el teclado y el mouse. X abre una pantalla sobre toda la salida, incluso con ese programa cerrado; primero elegí/agregá un EXE si no hay un perfil seleccionado.

**Qué edita.** El perfil de teclas del mando para ese programa, `C:\orbis\padmaps\<exe>.ini`, que `native/hw_pad.c` ya lee al arrancar el programa (W181, W213). La pantalla escribe líneas `fuente = tecla` y deja igual todas las demás: los comentarios, `stick = mouse`, `rstick = mouse` y los valores `rstick_speed` / `rstick_deadzone`.

- **Al guardar.** OPTIONS escribe el archivo de forma atómica. Si el EXE elegido es dueño de la entrada actual del runtime, el hilo del mando lo recarga en su próxima lectura (`pw_hw_pad_profile_reload`); los otros perfiles aplican en su próximo inicio.
- **Un archivo sin ninguna línea de tecla se borra.** El mando funciona entonces como sin perfil.
- **Un archivo nuevo** empieza con un comentario que nombra el programa y esta pantalla.

**Lanzadores compartidos (issue 386).** Muchos juegos corren con un mismo EXE: todo juego DOS de GOG es `DOSBOX\DOSBox.exe`. Para esos lanzadores, el mapa se guarda por instalación, como `C:\orbis\padmaps\<exe>@<instalación>.ini`. Los lanzadores compartidos son `DOSBox.exe`, `dosbox-x.exe` y `scummvm.exe` (incluidos en `native/hw_install_key.h`), y cualquier EXE iniciado desde una segunda carpeta de juego: el mando anota en `C:\orbis\launchers.txt` la primera carpeta desde la que corre un EXE (`<exe> <hash de la carpeta>`), y una segunda añade `<exe> shared`. `C:\windows\` no cuenta. El nombre de la instalación:

| La ruta del programa | Instalación |
| --- | --- |
| `Z:\orbisdesk\gog-games\<id de producto>\…` | `gog-<id de producto>` |
| `Z:\orbisdesk\epic-games\<carpeta>\…`, `<unidad>:\Epic Games\<carpeta>\…` | `epic-<carpeta>`, en minúsculas |
| cualquier otra | 8 dígitos hexadecimales de la ruta de la carpeta del juego; la subcarpeta propia del lanzador (`DOSBOX\`) cuenta como su carpeta padre |

- Una instalación sin mapa propio usa el del lanzador (`DOSBox.exe.ini`), así que los mapas existentes siguen funcionando.
- KEY MAPPING abre el mapa de la instalación, o el del lanzador si no tiene, y OPTIONS guarda el propio de la instalación. Un mapa de instalación guardado sin líneas de teclas se queda como archivo, para que el del lanzador no se aplique a esa instalación.
- El título nombra la instalación: el nombre del juego de GOG (`goggame-<id>.info`) o, si no, la carpeta del juego, p. ej. `PROGRAMA: DOSBox.exe (Duke Nukem 3D)`.
- El `<stem>.padmap.ini` propio de un juego se copia con el nombre de la instalación.
- Los archivos de diseños de Steam (`C:\orbis\steam-layouts\`) siguen la misma regla: el `.app` y el `.vdf` de la instalación, o si no los del lanzador.
- Cualquier otro programa conserva el nombre de su EXE.
- **Los ajustes propios de la superposición también son por instalación.** LÍMITE DE FPS, la generación de fotogramas, el cursor, el estirado, el escalado, CONTROL, los intercambios de sticks y botones y RIGHT STICK MOUSE se guardan como `<ajuste>.<exe>@<instalación>` en `C:\orbis\overlay.ini`. Una instalación sin ellos usa los del lanzador (`<ajuste>.<exe>`). El primero que se guarda para una instalación copia los del lanzador y luego cambia ese.
- **Lo que Wine lee por el nombre del EXE sigue siendo del lanzador:** DXVK, RESOLUCIÓN, el perfil de CPU, el renderizador, EXECUTION MODE y DLL OVERRIDES. Para una instalación, esas filas editan los valores del lanzador.
- EXE PROFILE muestra una instalación como su EXE, con la instalación en la línea de abajo (p. ej. `DOSBox.exe` y luego `EN EJECUCIÓN  32-bit  Duke Nukem 3D`). El panel la muestra igual.

**APP DE STEAM.** L1 edita el id de la app de Steam con el que R1 y Jugar piden diseños. Mientras se edita, CUADRADO quita el id mostrado, con el diseño que Steam dio para él: el de la instalación o, si no, el del lanzador. Esos archivos los escribió el cliente de Steam, así que él los borra (el servidor FTP de la consola no puede). Jugar usa entonces el id de la app del juego, o el que encuentra su nombre.

**La pantalla.**

- **A la izquierda:** un DualShock 4 dibujado: L1/L2/R1/R2, la cruceta, los cuatro botones de acción, SHARE, OPTIONS, el touchpad, los dos sticks y el botón PS.
  - Cada botón va en gris claro cuando tiene tecla y apagado cuando no tiene.
  - La fila elegida se ilumina en color de acento.
- **A la derecha:** la lista de todos los botones y direcciones, con su tecla a la derecha:
  - CRUZ, CÍRCULO, CUADRADO, TRIÁNGULO;
  - CRUCETA ARRIBA, ABAJO, IZQUIERDA y DERECHA;
  - L1, R1, L2, R2, L3, R3;
  - STICK IZQ. ARRIBA, ABAJO, IZQUIERDA y DERECHA;
  - STICK DER. ARRIBA, ABAJO, IZQUIERDA y DERECHA;
  - OPTIONS, CLIC DEL TOUCHPAD, SHARE.
- **La línea entre ambos.** Una línea une la fila elegida con su lugar en el dibujo, como en las páginas de mando de la configuración de los juegos de PC.
- **El valor a la derecha de una fila** es uno de estos:
  - su tecla, en color de acento mientras difiere del archivo guardado;
  - `--`, si no tiene tecla. Va en color de acento cuando se está quitando una tecla guardada;
  - `AUTO: W`, `AUTO: S`, `AUTO: A` o `AUTO: D`, apagado, en una dirección del stick izquierdo sin asignación. Cuando un perfil tiene teclas, `hw_pad.c` asigna WASD al stick izquierdo; las líneas explícitas `stick_up/down/left/right` reemplazan esos valores predeterminados;
  - `PUNTERO`, apagado, en un stick que `stick = mouse` o `rstick = mouse` deja como puntero o como vista con el mouse;
  - `SISTEMA`, en SHARE. El sistema se queda con ese botón: el estado del mando del SDK no tiene un bit para él, así que no se puede mapear. X sobre él sólo muestra un aviso.
- **La franja de abajo, como en el menú.** Lleva la ayuda y la línea de botones:
  - `X: ASIGNAR    CUADRADO: QUITAR    TRIÁNGULO: PREDETERMINADO    O: VOLVER`;
  - con cambios sin guardar se agrega `OPTIONS: GUARDAR`, y O dice `CANCELAR`.

**El selector de teclas.** X sobre una fila lo abre sobre la lista.

- Es un teclado de 13 columnas: ESC y F1–F12; los dígitos y BORRAR; TAB, las letras y SUPR; L CTRL y ENTER; L SHIFT y R SHIFT; L ALT, ESPACIO, R ALT y R CTRL; las teclas de puntuación `` ` - = [ ]  ; ' , . / `` (distribución de EE. UU.) y CAPS; INS, INICIO, FIN, REPÁG y AVPÁG; y las cuatro flechas.
  - Cada modificador está de su lado del teclado. Un `ctrl`, `shift` o `alt` sin lado en el mapa sirve para cualquiera de los dos y se envía como la tecla izquierda, así que se ve como L CTRL, L SHIFT o L ALT.
  - Una tecla de puntuación se puede escribir en el mapa por su nombre (`grave`, `minus`, `equals`, `bracket_left`, `bracket_right`, `backslash`, `semicolon`, `quote`, `comma`, `period`, `slash`) o con el carácter mismo (`r1 = ]`); las dos formas se ven como la misma tecla. Bloq Mayús es `capslock`, y los modificadores con lado son `lctrl`, `rctrl`, `lshift`, `rshift`, `lalt` y `ralt`.
  - CAPS activa y desactiva Bloq Mayús, igual que la tecla del teclado. Si el mapa de un juego lo dejó activado (un número impar de pulsaciones), se desactiva cuando se va el perfil del juego, para que el escritorio no escriba en mayúsculas (`PWPAD profile caps lock restored`).
- Sus dos últimas filas son el mouse: CLIC IZQUIERDO, CLIC DERECHO, CLIC CENTRAL, RUEDA ARRIBA y RUEDA ABAJO.
  - Un botón del mouse queda apretado mientras se mantiene el botón del mando, y hace clic donde está la flecha. Por ejemplo, CLIC DEL TOUCHPAD = CLIC IZQUIERDO.
  - Un destino de rueda la gira un paso por pulsación.
- Son exactamente los nombres de destino que acepta `profile_vk` de `hw_pad.c`.
- Se abre en la tecla actual de la fila, que lleva un marco de acento.
- Las direcciones se mueven por las teclas. Arriba y abajo mantienen la columna.
- X le da a la fila esa tecla, CUADRADO la deja sin tecla y O cierra el selector.

| Dónde | Arriba / abajo | Izquierda / derecha | X | CUADRADO | TRIÁNGULO | OPTIONS | O |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Lista | la fila (en ciclo) | — | abre el selector | quita la tecla de la fila | el perfil predeterminado | guarda, si hubo cambios | vuelve a CONTROLES; se descartan los cambios sin guardar |
| Selector | la fila de teclas, misma columna | la tecla (en ciclo) | esa tecla | sin tecla | — | — | cierra el selector |

L3+R3 cierra todo desde cualquiera de los dos lugares, y se descartan los cambios sin guardar.

**PREDETERMINADO** carga el perfil que OrbisDesk trae para el programa, desde `C:\orbis\padmaps-default\<exe>.ini`. Si no hay ninguno, no carga ninguna tecla. Queda pendiente hasta OPTIONS.

**Las actualizaciones conservan los perfiles del usuario.**

- `tools/build-wine-hardware.py` también copia `fixtures/padmaps` a `C:\orbis\padmaps-default`, que cada actualización renueva.
- `tools/console_state.py` lista los perfiles incluidos en `padmaps` como archivos de la consola. `upload-hardware.py` y el instalador del lanzador sólo los copian si faltan, así que un perfil incluido que se editó no se reemplaza.
- Un perfil incluido que cambia en una build posterior llega a la consola con PREDETERMINADO.
- El instalador conserva como mucho 16 archivos de la consola (`HW_INSTALL_MAX_ROOTS`). `console_state.py` rechaza más.

**El lado de hw_pad.c.**

- `rstick_up`, `rstick_down`, `rstick_left` y `rstick_right` son fuentes nuevas del perfil: las direcciones del stick derecho como teclas, pasado el mismo umbral que las del izquierdo.
- Un destino también puede ser `mouse_left`, `mouse_right`, `mouse_middle`, `wheel_up` o `wheel_down`:
  - un botón del mouse baja en la flecha al apretar su primera fuente y sube al soltar la última, como las teclas desde W182;
  - un destino de rueda manda un paso al apretar.
- Las direcciones del stick derecho no valen con `rstick = mouse`. La pantalla quita esa línea, y lo mismo `stick = mouse`, cuando una dirección de ese stick recibe una tecla.
- Las reglas de W181 no cambian:
  - cuando un perfil tiene una tecla, los botones sin tecla no mandan nada;
  - el stick izquierdo manda W/S/A/D salvo que se lo nombre o haya `stick = mouse`;
  - mientras un programa lee el mando por XInput (modo juego), las direcciones de los sticks no mandan teclas y el juego lee los sticks.
- 05.23: un botón con tecla manda su tecla también en modo juego (en GTA III, OPTIONS = escape antes no hacía nada). XInput, DirectInput y el reporte DualSense ven ese botón suelto, y L2/R2 también como gatillos, así el juego no recibe dos veces la misma pulsación; los botones sin tecla y los sticks llegan al juego como antes.
- La ayuda de la pantalla lo dice.

Límites:

- Una tecla por fuente. Un archivo que nombra dos veces una fuente muestra su última línea, y al guardar sólo queda ésa.
- Un archivo con más de 4 KiB de otras líneas se muestra pero no se guarda; el log lo dice.
- No se pueden mapear combinaciones (Shift+tecla), como en los perfiles de W181.

## MangoHud

Sin cambios, y lo dice la ayuda:

- ESTADÍSTICAS envía la tecla de MangoHud (Shift+F12) mientras MangoHud dibuja sobre el programa al frente, así que mostrarlo u ocultarlo funciona igual en programas de 32 y de 64 bits.
- Lo que se edita en MangoJuice vale para todo HUD: el overlay lee `MangoHud.conf` para su lectura propia y para el rectángulo de MangoHud de la generación de cuadros.

## Sin cambios

- Los avisos y su lugar.
- La lectura de estadísticas y el rectángulo de MangoHud de la generación de cuadros.
- El teclado.
- Lo que hace cada ajuste y las reglas por programa: el último programa abierto que sigue abierto, y lo que hace X sin ningún programa abierto.

## Comprobaciones

- Un arnés en el host que incluye `hw_overlay.c`, con sustitutos para las llamadas de la consola, dibuja el menú sobre un cuadro de 1280x720. También maneja `pw_hw_overlay_pad` con botones simulados y cubre cada fila de la tabla de navegación.
- 04.36: el mismo arnés comprueba:
  - que el menú se abre en RENDIMIENTO;
  - la navegación de MAPEO DE TECLAS;
  - sus archivos, a partir de copias de `fixtures/padmaps`: el perfil de SuperMarioKart editado conservando sus comentarios, `stick = mouse` quitado para vlc, un archivo nuevo con su encabezado y un archivo borrado al vaciarlo;
  - PREDETERMINADO;
  - que cada nombre de fuente y de tecla que escribe la pantalla lo aceptan `profile_sources` y `profile_vk` del propio `hw_pad.c`. Se extraen del archivo parcheado.
- También dibuja las maquetas de la pantalla.
- La prueba en consola de 04.31 (run-0263) mostró el menú funcionando. Falta la prueba en consola de MAPEO DE TECLAS.
