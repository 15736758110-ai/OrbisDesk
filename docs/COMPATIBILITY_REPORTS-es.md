# Reportes y sitio de compatibilidad

[English](COMPATIBILITY_REPORTS.md) | [Español](COMPATIBILITY_REPORTS-es.md)

**Estado, 2026-12-05: desplegado.** El sitio está en <https://jl-casella.github.io/OrbisDesk/>, publicado por GitHub
Pages desde GitHub Actions. Todavía no hay reportes aceptados. Los tests de abajo pasan en el host.

Los jugadores reportan qué juegos de Windows funcionan en OrbisDesk y con qué configuración. Los reportes llegan como
issues de GitHub, un maintainer los acepta y una página estática en GitHub Pages los lista con la versión en que se
probó cada uno. Para reportar hace falta una cuenta de GitHub, pero no saber git.

## Mandar un reporte

Abrí un issue nuevo con el formulario **Compatibility report** (`.github/ISSUE_TEMPLATE/compat-report.yml`), o usá
**Reportar un juego** en el sitio. El código QR de [COMPARTIR AJUSTES](#exportar-la-configuración-compartir-ajustes)
de OrbisDesk abre un segundo formulario, **Compatibility report (from the console)** (`compat-report-console.yml`), ya
completo. Tiene las mismas etiquetas, pero sus campos son de texto, porque GitHub no completa listas desplegables
desde un link. Los dos se leen igual, así que las etiquetas de ambos formularios tienen que ser idénticas. El
formulario pide:

- El juego: nombre, nombre del ejecutable (sin carpeta), app id de Steam para juegos de Steam, y de dónde viene
  (`steam`, `gog`, `epic`, `retail-disc`, `other`).
- El resultado: `works`, `playable-issues`, `menus-only` o `does-not-start`.
- La versión de OrbisDesk (se ve en la pantalla de carga, `NN.NN`) y la etiqueta de release, el modelo de consola
  (`ps4`, `ps4-slim`, `ps4-pro`) y el firmware.
- La configuración usada, con las palabras que guarda OrbisDesk:

| Opción | Dónde se cambia | Valores |
| --- | --- | --- |
| Arquitectura | el programa | `32`, `64`, `dos`, `unknown` |
| Modo de ejecución | winecfg → Applications → Execution mode; L3+R3 → SISTEMA → MODO DE EJECUCIÓN ([pw_execution_mode.h](../platform/ps4/pw_execution_mode.h)) | `auto`, `guest`, `separate`, `exclusive`, `translator` |
| Modo de lanzamiento de Steam | Big Picture → Triángulo → Launch mode ([STEAM_BIG_PICTURE-es.md](STEAM_BIG_PICTURE-es.md)) | `direct`, `api`, `coldclient`, `compat`, `online` |
| Ejecutable de Steam | Big Picture → EXECUTABLE | una ruta dentro de la carpeta del juego |
| DLL overrides | winecfg → Libraries (programa a la izquierda, preset y overrides a la derecha); L3+R3 → SISTEMA → DLL OVERRIDES (`AppDefaults\<exe>\DllOverrides`) | `dll=orden`, orden `native`, `builtin`, `native,builtin`, `builtin,native`, `disabled` |
| Renderer | L3+R3 → GRAPHICS → RENDERER ([OVERLAY_MENU-es.md](OVERLAY_MENU-es.md)) | `default`, `dxvk-vulkan`, `dxvk-gl`, `wined3d-vulkan`, `wined3d-gl` |
| Límite de FPS | L3+R3 → PERFORMANCE | `30` (predeterminado), `off`, `60`, `auto` |
| Generación de cuadros, estirar, intercambiar sticks, intercambiar A/B y X/Y, mouse en el stick derecho | L3+R3 | activado o no |
| Control | L3+R3 → CONTROLS | `generic`, `x360`, `xone`, `dualsense` |
| App id de Steam del layout del control | L3+R3 → CONTROLS → KEY MAPPING → STEAM APP | un número; vacío si no hay |
| Cursor | L3+R3 → CONTROLS | `game`, `always`, `hidden` |
| Mapeo de teclas | L3+R3 → CONTROLS → KEY MAPPING | `none`, `default`, `custom` |
| Entradas de registry seed | `registry.seed` en la carpeta del juego | solo la sección y el nombre del valor |

- Un video de gameplay opcional: un link de YouTube (`youtube.com/watch`, `youtu.be`, `/shorts/` o `/live/`). Solo se
  guarda el id del video, como `https://www.youtube.com/watch?v=<id>`; el sitio lo enlaza y no incrusta nada.

Una entrada de registry seed guarda **dónde** va un valor, nunca el valor. Algunos valores son claves de CD (el
`HKCU\Software\Valve\Half-Life\Settings "Key"` de Half-Life); una línea con un valor se rechaza.

En el formulario de la consola las opciones se escriben: las palabras de las listas o las guardadas, en mayúsculas o
minúsculas (`GOG`, `retail-disc`, `Playable with issues`), y los interruptores como una lista de los que están
activados (`frame_gen, stretch`) o `none`.

El campo **OrbisDesk settings snippet** acepta una línea como
`odc1;exe=mdk.exe;bits=32;mode=translator;dll=dxgi:native,builtin;fps=30;fg=0` y reemplaza los campos que coinciden.
La generan el botón **Copiar configuración** del sitio y [COMPARTIR AJUSTES](#exportar-la-configuración-compartir-ajustes)
de OrbisDesk.

## Qué se controla

[compat_report.py](../tools/compat_report.py) interpreta el issue y hace los mismos controles en cada paso:

- cada opción tiene que ser uno de los valores de arriba; versiones `NN.NN`, firmware como `12.50`, nombres de
  ejecutable sin carpeta, nombres y órdenes de DLL, como máximo 16 DLL overrides y 16 entradas de seed;
- la casilla de privacidad tiene que estar marcada;
- el texto libre no puede tener una dirección de mail, una IP o MAC, un id de cuenta de Steam, una ruta de carpeta de
  usuario (`\Users\`, `/home/`), algo con forma de clave de producto o un token largo, ni palabras como PSN, console id
  o account id. La respuesta nombra el campo, nunca el texto encontrado;
- el comentario tiene que ser texto plano, sin HTML.

El reporte guardado conserva el número de issue, no el nombre de quien lo mandó. El issue queda en GitHub como rastro
público.

## Flujo de revisión

1. **Compatibility report check** ([compat-validate.yml](../.github/workflows/compat-validate.yml)) corre cuando se
   abre, edita o reabre un issue de reporte. Le pone `compat:valid` o `compat:needs-fix` y mantiene un solo comentario
   con los problemas. Editar el issue lo vuelve a controlar.
2. Un maintainer lo lee y agrega `compat:accepted`.
3. **Compatibility report ingest** ([compat-ingest.yml](../.github/workflows/compat-ingest.yml)) controla que quien
   puso la etiqueta tenga permiso de escritura, vuelve a validar el reporte, escribe
   `compat/reports/<slug>/<issue>.json` (`<slug>` es `steam-<app id>` o el nombre del ejecutable), lo commitea en la
   rama `compat-data`, arranca la construcción del sitio y cierra el issue. El primer reporte aceptado crea la rama.
4. **Compatibility site** ([compat-pages.yml](../.github/workflows/compat-pages.yml)) toma la página y sus
   herramientas de `dev` y los reportes de `compat-data`, prueba, construye y despliega.

### Dónde viven los datos

Los reportes aceptados viven solo en `compat-data`, una rama que no comparte historia con el código. No se commitea
nada en `dev` ni se abre ningún pull request, así que los controles de PR y la matriz de plataforma nunca corren por un
reporte, y las builds que siguen `dev` conservan su revisión de source. Un push a `compat-data` no dispara ningún
workflow.

Para corregir o borrar un reporte, commiteá el cambio en su archivo en `compat-data` y después corré **Compatibility
site** a mano (Actions → Compatibility site → Run workflow). La construcción vuelve a validar cada archivo y falla si
uno es inválido, y la página anterior queda publicada.

El texto del issue nunca llega a un comando de shell: los workflows le pasan el archivo del evento a la herramienta de
Python.

### El board de compatibilidad

Los reportes se siguen en su propio board público, [OrbisDesk compatibility](https://github.com/users/jl-casella/projects/2),
aparte del board de desarrollo. El board es para ordenar (nuevo, revisado, aceptado); el sitio sigue leyendo los
reportes aceptados de `compat-data`.

- El `projects: ["jl-casella/2"]` del formulario agrega un reporte nuevo al board solo cuando quien lo manda tiene
  permiso de escritura en él: la regla de GitHub es que quien abre el issue tiene que tener permiso de escritura en los
  proyectos indicados.
- Los reportes de todos los demás llegan al board por el workflow **Auto-add** del board, con el filtro
  `is:issue label:compatibility` en `jl-casella/OrbisDesk`. GitHub Free permite un workflow de auto-add por proyecto,
  no necesita token y no agrega los issues que existían antes de activarlo (esos se agregan a mano). Se configura en
  los ajustes del board, no por la API.
- Que el sitio lea el board en vez de `compat-data` necesitaría un token personal fine-grained con lectura de
  Projects, guardado como secret del repo, y una consulta GraphQL en la construcción del sitio. El board tendría
  además texto de issues sin validar; `compat-data` guarda solo reportes que pasaron los controles. No está hecho.

## El sitio

[site/](../site/) es HTML, CSS y JavaScript plano, sin bibliotecas externas.
[build-compat-site.py](../tools/build-compat-site.py) lo copia, dibuja el ícono del PKG de la app con [make-app-icon.py](../tools/make-app-icon.py) como `icon.png` (así no se commitea ninguna imagen) y escribe `compat.json`. La página tiene textos en inglés
y español, búsqueda y filtros por estado y fuente. El texto de los reportes se inserta como texto, nunca como HTML.
Cada juego abre su configuración, tomada del reporte más nuevo que funciona (así un reporte de regresión no tapa la
configuración que andaba), y su historial por versión con enlaces a los issues.

### Portadas

Cada juego muestra una portada a su izquierda, resuelta al construir el sitio (`--covers steam`,
[compat_covers.py](../tools/compat_covers.py)), en este orden:

1. el app id de Steam que da un reporte (el campo **Steam app id** del formulario, o `app=` en la línea de
   configuración);
2. si no, el nombre del juego buscado en la tienda de Steam como Big Picture busca un juego que no es de Steam
   ([steam_nonsteam.cpp](../native/steam/steam_nonsteam.cpp)): sin palabras de edición ni partes entre paréntesis,
   solo un juego completo cuyo nombre en la tienda es el mismo juego (los números de secuela tienen que coincidir).
   Cuando ningún nombre de la tienda es el mismo juego, el sitio (no Big Picture) también toma un título numerado que
   se vende con subtítulo: "Max Payne 2" encuentra "Max Payne 2: The Fall of Max Payne". El nombre tiene que terminar
   en su número de secuela y el nombre de la tienda antes de `:` o ` - ` tiene que ser exactamente ese nombre, así
   "Half-Life" nunca toma "Half-Life: Blue Shift", y un nombre exacto de la tienda siempre gana;
3. si no, las iniciales del nombre.

La página enlaza al arte de Steam (`shared.akamai.steamstatic.com`, cápsula vertical y después el header) sin
referrer, y no copia ninguna imagen al repositorio ni al sitio; el pie dice que el arte pertenece a sus editoras y
autores. Las
portadas de Wikipedia que usa Big Picture no se usan: esas imágenes en su mayoría no son libres. El navegador del
visitante carga el arte desde Steam.

El slug de un juego es `steam-<app id>` cuando un reporte da un app id, y si no el nombre de su exe (`speed2`). Dos
juegos distintos con el mismo exe y sin app id se listan por separado, cada uno con slug `<exe>-<nombre del juego>`:
Need for Speed Most Wanted y Underground 2 corren los dos `speed2.exe` y quedan como
`speed2-need-for-speed-most-wanted` y `speed2-need-for-speed-underground-2`. Decide el nombre del juego, solo letras
y dígitos y sin importar mayúsculas, así que dos reportes de un mismo juego tienen que nombrarlo igual. Los archivos
de los reportes conservan su ruta (`compat/reports/speed2/`).

Un nombre puede coincidir con un remake del mismo nombre: Need for Speed Most Wanted (2005, `speed2.exe`) encuentra el
juego de 2012. `compat/covers.json` en `compat-data` corrige un juego por su slug, una entrada por juego; un juego
separado de otro con el mismo exe responde solo a su propio slug:

```json
{
  "speed2-need-for-speed-most-wanted": "https://cdn2.steamgriddb.com/grid/<file>.png",
  "mdk": 38450,
  "somegame": "none"
}
```

- la URL de una imagen, para un juego que Steam no vende: solo `https://`, en `cdn2.steamgriddb.com` (SteamGridDB) o
  en uno de los hosts de arte de Steam (`shared.akamai.steamstatic.com`, `cdn.akamai.steamstatic.com`,
  `cdn.cloudflare.steamstatic.com`, `steamcdn-a.akamaihd.net`), con una ruta de letras, dígitos y `/_.-` que termina
  en `.jpg`, `.jpeg`, `.png` o `.webp`, sin puerto, usuario ni `..`, y sin otra query que el `?t=<dígitos>` de Steam.
  Se enlaza como el arte de Steam, nunca se copia, y no necesita buscar en Steam;
- un app id de Steam: el arte de esa app;
- `"none"`: las iniciales.

Cualquier otra cosa hace fallar la construcción con el slug y las formas permitidas, y la página anterior queda
publicada. La página controla la URL de una imagen con el mismo patrón antes de cargarla.

### Tu versión

Cada reporte guarda la versión en que se probó. El visitante elige **Tu versión** (por defecto el último release
público; la página recuerda la elección en el navegador), y cada juego muestra un veredicto:

| Reportes, ordenados por versión | Veredicto |
| --- | --- |
| El reporte más nuevo es de tu versión y funciona | Probado en tu versión |
| El reporte más nuevo es de una versión anterior a la tuya y funciona | Funciona desde la primera versión de su racha buena |
| Funciona en tu versión y en todas las más nuevas reportadas | Funciona en tu versión |
| Funciona solo en versiones más nuevas que la tuya | Actualizá al primer release público que funciona, o posterior |
| Funciona solo en una build de desarrollo más nueva | Funciona en la build de desarrollo X; todavía no salió |
| Funciona en tu versión y falla en una más nueva | No actualices: regresión en X |
| Funciona en un release público más nuevo y falla en uno posterior | Actualizá a X; regresión en Y |
| El reporte más nuevo hasta tu versión falla y uno anterior funcionaba | Regresión en X; funcionaba en Y |
| Ningún reporte funciona | Ninguna versión reportada funciona |
| Nada reportado hasta tu versión y nada más nuevo funciona | Sin reporte para tu versión |

"Funciona" cuenta `works` y `playable-issues`. Cuando el reporte más nuevo de un juego es anterior al último release
público, la fila también dice que no se volvió a probar en ese release.

**Releases públicos y builds de desarrollo.** La construcción del sitio lee las versiones públicas de los tags de
release `orbisdesk-NN.NN-<sha>` (al 2026-12-05: 04.30, 04.37, 04.42). Las builds locales y de prueba en hardware usan
su propia numeración (por ejemplo 05.73), así que la página nunca le pide a un visitante que actualice a una versión
que no es un release público, y en el selector las marca como builds de desarrollo. Las versiones se siguen comparando
como números, así que un reporte de una build de desarrollo cuenta como más nuevo que cualquier release público menor.

## Exportar la configuración: COMPARTIR AJUSTES

**Estado, 2026-12-05: implementado y probado solo en el host; no está en un paquete ni se probó en una consola.
2026-12-17: el reporte completo (el formulario de la consola), también probado solo en el host.**

L3+R3 → SISTEMA → **COMPARTIR AJUSTES** muestra los ajustes del perfil de EXE elegido como un código QR del formulario
de la consola, y escribe el mismo texto en `C:\orbis\compat\<exe>.txt`. El jugador elige el resultado en la pantalla
(izquierda y derecha) y escanea el código con el teléfono: el formulario se abre con todos los campos que la consola
conoce ya completos. Solo falta marcar la casilla de privacidad, y el nombre del juego cuando OrbisDesk no lo
conoce. La pantalla está en [el menú del overlay](OVERLAY_MENU-es.md#compartir-ajustes).

- **Qué contiene:** el resultado elegido en la pantalla. El nombre y el origen del juego cuando lo inició Big Picture;
  si no, el origen sale de la carpeta desde la que arrancó el programa: la biblioteca de Steam es `Steam`,
  `/data/orbisdesk/gog-games` es `GOG`, `/data/orbisdesk/epic-games` (o `Epic Games` en un USB) es `Epic`, cualquier otra `Other`; Big Picture nombra él mismo un juego de Epic. El app id y el modo de inicio
  de un juego de Steam, y el ejecutable dentro de su carpeta cuando el usuario eligió uno. El modelo de consola
  (`PS4 Pro` en una Pro, si no `PS4`; una Slim no se distingue) y el firmware. El nombre del EXE (se omite cuando el
  formulario lo rechazaría), la arquitectura que conoce el overlay, el modo de ejecución, los DLL overrides, el
  renderizado (programas de 32 bits), el límite de FPS, la generación de cuadros, estirar, el control, el app id de
  Steam del layout del control, el cursor, los intercambios de sticks y botones, el mouse en el stick derecho, si
  existe un archivo de mapeo de teclas (`custom` o `none`), y la versión y el release. El campo del snippet lleva
  solo `odc1`, que marca el reporte como exportado.
- **De dónde salen los valores del registro:** el worker de registro de Explorer, el mismo que usa RENDERIZADO, lee el
  modo de ejecución como lo lee winecfg (un perfil por ruta bajo `HKCU\Software\OrbisDesk\Execution` cuya ruta
  termina en el nombre del EXE, después `AppDefaults\<exe>\OrbisExecutionMode`, después `OrbisRunsAlone`) y los
  valores de `AppDefaults\<exe>\DllOverrides`. `d3d8` y `d3d9` quedan afuera: son de RENDERIZADO. Dos rutas con el
  mismo nombre de EXE y distinto modo no dan modo. Sin respuesta en tres segundos, la pantalla y el archivo dicen que
  el modo y los DLL overrides no se leyeron.
- **Qué nunca contiene:** rutas, valores de registry seed, nombres de cuenta, tokens, direcciones IP ni IDs de consola.
- **El código QR:** el codificador propio de OrbisDesk ([hw_qr.h](../native/hw_qr.h)), modo byte, nivel M (L cuando
  M no alcanza), hasta la versión 20 (858 bytes en nivel L). Un reporte completo tiene entre 350 y 600 bytes. Un link
  que no entra deja afuera los DLL overrides (`DEMASIADO LARGO PARA UN QR: USA EL ARCHIVO`) y, si tampoco alcanza,
  pasa a un QR de la línea de configuración sola; el archivo siempre tiene el link completo y la línea.
- **Juegos de Steam:** el app id y el modo de inicio se conocen mientras corre un juego que inició Big Picture; un
  juego iniciado de otra forma los deja para el formulario.

## Activarlo (maintainer, una vez)

- Settings → Pages → Source: **GitHub Actions**.
- El workflow de ingesta pushea a `compat-data` con el token del workflow. Si alguna vez protegés esa rama, permití que
  GitHub Actions pushee a ella.
- Las etiquetas `compatibility`, `compat:valid`, `compat:needs-fix` y `compat:accepted` tienen que existir: GitHub solo
  aplica las etiquetas de una plantilla que ya existen, y el control corre solo sobre issues con `compatibility`
  (creadas el 2026-12-05).
- En el [board de compatibilidad](https://github.com/users/jl-casella/projects/2): Workflows → **Auto-add to
  project** → repositorio `jl-casella/OrbisDesk`, filtro `is:issue label:compatibility`, y activarlo.

## Tests

```sh
python3 tests/test_compat_report.py
python3 tests/test_compat_covers.py
python3 -m unittest tools/ci/test_pr_scope.py
```

Cubren la interpretación del formulario (incluido el bloque de código con que GitHub muestra las áreas de texto), la
línea de configuración, cada rechazo, los patrones de privacidad y la construcción del sitio con releases y con un
archivo inválido. La lógica de veredictos de `site/app.js` se controló en un navegador con datos de ejemplo que no se
commitearon. El paso de rama del workflow de ingesta se corrió contra un repositorio bare local: el primer reporte crea
`compat-data`, el siguiente se suma, y aceptar otra vez el mismo reporte no commitea nada. Un pull request que solo
cambia los archivos propios del sitio en `dev` saltea la matriz de plataforma ([pr_scope.py](../tools/ci/pr_scope.py)).
