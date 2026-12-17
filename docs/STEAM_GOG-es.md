# GOG en Big Picture

[English](STEAM_GOG.md) | [Español](STEAM_GOG-es.md)

El cliente de Steam de OrbisDesk ([Big Picture](STEAM_BIG_PICTURE-es.md)) también inicia sesión en una cuenta de GOG, lista sus juegos y los instala, actualiza y ejecuta. Los juegos vienen del sistema de contenido de GOG (manifiestos de compilación y chunks, como los descarga GOG Galaxy), no de los instaladores sin conexión de GOG. El código de GOG solo está en el cliente compilado dentro de OrbisDesk (`tools/build-steam-hosted.py`, `GOG_STORE`). El título aparte S4 (`tools/build-steam-s4.py`) lo compila con stubs, sin pantallas de GOG.

El protocolo de GOG, el instalador y la página para el teléfono vienen de Playden PS5 (`native/gog/playden/`, ver su `SOURCE.md`). El código propio de OrbisDesk está en `native/gog/`.

## Inicio de sesión desde el teléfono

- GOG solo inicia sesión en un navegador web. **Settings › GOG account** abre una página pequeña que la consola sirve en la red local (puertos 7031-7039) y muestra su dirección como código QR. El teléfono tiene que estar en la misma red. Si la consola no tiene dirección de red, lo indica y la página no se abre.
- La página lleva al inicio de sesión de GOG. Después de iniciar sesión ahí, se copia la dirección de la página que GOG abre a continuación (empieza con `embed.gog.com` y puede verse vacía), se pega en la página de la consola y se envía. La consola toma de esa dirección el código de un solo uso y lo cambia por una sesión. La pantalla avanza sola. Círculo cancela.
- La dirección del QR lleva un token de un solo uso que sirve 10 minutos y para un código. Un código rechazado le da a la página un token nuevo, y el QR lo sigue. Cuando el token vence, la consola lo indica y hay que volver a iniciar el proceso. El servidor de la página solo funciona mientras esa pantalla está abierta.
- La contraseña nunca llega a la consola. En `/data/orbisdesk/gog` se guardan `session.bin` (el ID de usuario, el nombre de usuario y el refresh token, sellados con AES-GCM igual que la sesión de Steam, `gog_session.cpp`, `SealedSave` de `steam_session.cpp`) y la lista de juegos, `library.txt`. Cada renovación del token da un refresh token nuevo, que se guarda enseguida. Una sesión vencida pide iniciar sesión otra vez.
- **Sign out** (en la misma pantalla de Settings, junto a REFRESH) borra de la consola la sesión guardada y la lista de juegos. GOG no tiene una llamada que cierre la sesión: los tokens solo se olvidan aquí.
- **Privacidad:** las líneas de registro (`PWGOG`) llevan el paso y su resultado. No se registra ningún token, código, dirección pegada, nombre de usuario ni ID de usuario (`tests/test_gog_host.py` verifica los tokens, los códigos y las firmas del CDN).

## Library › GOG y el filtro de tienda

- Los juegos de la cuenta aparecen en **Library › GOG**, con las portadas de GOG y una etiqueta GOG. La vista GOG aparece mientras hay una sesión iniciada o mientras hay juegos de GOG en la lista. No se listan los productos ocultos, los DLC ni otros productos que no son juegos.
- En el siguiente arranque la lista guardada aparece enseguida mientras se consulta de nuevo a GOG. Los datos de cada juego se guardan 7 días y luego se piden otra vez con su ETag. La primera lectura muestra los juegos a medida que llegan; una lectura posterior mantiene la lista guardada hasta terminar. Triángulo en la vista GOG, o REFRESH en Settings, vuelve a leer la lista.
- Las portadas se descargan en un hilo a la carpeta de portadas de Big Picture (`/data/orbisdesk/steam/art/<app>.cov`). Una portada que GOG no tiene queda marcada y no se vuelve a pedir; una falla de red se vuelve a intentar la próxima vez.
- El filtro de tienda (Cuadrado en la columna de Library) recorre ALL, STEAM, EPIC, GOG, LOCAL. GOG está en él mientras está la vista GOG. La pantalla Storage cuenta GOG GAMES como una parte propia de cada unidad.
- El app ID de un juego de GOG está en `0x20000000`-`0x3fffffff` (FNV-1a del ID de producto, `GogAppId`): por encima de los de Steam y por debajo de los de Epic y de los juegos locales.

## La página de un juego

- **No instalado:** la primera vez que se abre la página, la instalación se planifica en segundo plano en una carpeta temporal (`/data/orbisdesk/gog/measure`, `gog_details.cpp`): las compilaciones, el meta de la compilación y cada manifiesto de depot del juego y de sus DLC comprados, en el idioma que tomaría una instalación. Hasta que responde, los datos dicen "Asking GOG…". Luego la página muestra los tamaños de descarga e instalación, el destino, el idioma, la compilación ("older GOG build" para una compilación gen 1), los DLC comprados y el desarrollador. La respuesta se conserva mientras el título está abierto; una que falló se vuelve a pedir la próxima vez que se abre la página.
- Un juego sin compilación para Windows, o que la cuenta no tiene, lo indica, e INSTALL queda en gris. Una unidad sin espacio suficiente muestra una advertencia.
- **Instalado:** SIZE, LOCATION, STARTS (el programa que ejecuta Play), VERSION (`Build A · GOG HAS B` cuando la compilación vigente de GOG es otra), DLC (instalados y comprados), REGISTRY (cuántos valores, y si se escriben en el próximo arranque) y REDISTRIBUTABLES (por ejemplo "1 installed · 1 failed · 1 at the next start · 1 not needed").
- **EXECUTABLE** elige el programa que inicia Play, su carpeta y sus opciones de inicio, como en la página de un juego de Epic. Solo se pueden elegir programas dentro de la carpeta del juego. SAVE guarda la elección en la carpeta del juego (`orbisdesk::LaunchOverride`), USE GOG'S vuelve a la tarea de juego. Si el programa elegido ya no está, Play inicia el de GOG y la página lo indica.
- **Los controles de la página** siguen a los de la página de un juego de Steam: Izquierda y Derecha eligen una acción, Cruz la ejecuta, Círculo vuelve (no hay botón BACK) y OPTIONS desinstala un juego instalado después de preguntar.

## Instalación

- **INSTALL** usa la unidad predeterminada si hay una; si no, el selector de unidades, que muestra la carpeta de GOG de cada unidad. La instalación corre en Downloads (una descarga a la vez), con progreso y STOP DOWNLOAD. Settings › Download connections define cuántos chunks se descargan a la vez.
- **Dónde:** `/data/orbisdesk/gog-games/<ID de producto>` en la unidad interna, `<unidad>/GOG Games/<ID de producto>` en un USB, junto a las carpetas de Steam y de Epic.
- **Qué se descarga:** una compilación gen 2 como chunks, o una compilación gen 1 más antigua como rangos de bytes de su `main.bin`, con todos los DLC que la cuenta tiene. Se verifica el MD5 de cada chunk y los hashes de cada archivo terminado; un archivo que falla se descarga de nuevo, y uno que sigue dañado después de eso detiene la instalación. Primero se verifica el espacio libre. Las escrituras cubren bloques enteros de 64 KiB (`native/gog/playden/SOURCE.md`).
- **Idioma:** el de Settings › Steam language, con el código más cercano de GOG. Si los depots base no lo tienen, se instala inglés. El árabe, búlgaro, tailandés y vietnamita de Steam no tienen código de GOG y se instalan en inglés.
- **Después de los archivos:** el `goggame-<id>.info` del juego base da la tarea de juego principal (programa, carpeta de trabajo, argumentos). Luego el `goggame-<id>.script` de cada producto se ejecuta una vez: copias `supportData` (nunca sobre un archivo que ya existe, salvo que el script indique sobrescribir) y valores `setIni`. Los valores de registro forman el `registry.seed` del juego (ver [Valores del registro](#valores-del-registro)). El registro de instalación, `.orbisdesk-gog`, se escribe al final, y se quita el diario del instalador (`.playden-download`).
- **Instalaciones detenidas:** una carpeta sin registro es una instalación detenida. Aparece en Downloads › Paused y como GO ON y DELETE DOWNLOAD en su página. GO ON descarga solo lo que falta; se reutiliza el plan guardado, así que una reanudación nunca pasa a una compilación más nueva. Una instalación que falla antes de escribir nada (juego no comprado, sin compilación para Windows, GOG inaccesible) borra su carpeta vacía, así que no aparece como detenida.
- **UNINSTALL** (OPTIONS en la página) pregunta primero y borra la carpeta del juego, sus accesos directos y su ícono de PS4. El juego sigue en la biblioteca de GOG.

## Accesos directos e íconos de PS4

- **Accesos directos:** una instalación escribe el acceso directo del juego en el Escritorio y en Inicio » Programs » GOG, como una instalación de Steam. Settings › Create shortcuts los vuelve a escribir para todos los juegos de GOG instalados, junto con los de Steam. UNINSTALL los borra; un acceso directo con el mismo nombre que hizo el usuario no se toca. Una actualización los conserva.
- **Qué arrancan:** `C:\orbis\steam-open.exe --store <app>`, con el programa del juego como ícono. steam-open le pasa el arranque al cliente de Steam del título, como el acceso directo de un juego de Valve Steam (Online): Big Picture se abre (o vuelve) y arranca el juego como PLAY, aplicando antes la semilla de registro y los redistribuibles. El programa elegido con EXECUTABLE se respeta sin rehacer el acceso directo. Si la tienda no tiene sesión iniciada, y por eso el juego no está en la biblioteca, Big Picture lo avisa.
- **Ícono de PS4:** ADD TO PS4 HOME en la página de un juego instalado agrega un ícono en Home que arranca el mismo `steam-open.exe --store <app> --wait`; REMOVE PS4 TILE lo quita, y UNINSTALL también. La imagen del ícono es la portada guardada del juego, nunca el arte de Steam (ver [Íconos de juegos en la pantalla de inicio de PS4](HOME_TILES-es.md)).

## La cola de descargas

- Mientras se descarga otro juego, INSTALL (o GO ON) queda en gris y se ofrece **ADD TO QUEUE**, como para los juegos de Epic. ADD TO QUEUE pregunta dónde (una descarga detenida sigue en su propia carpeta; si no, la unidad predeterminada o el selector) y luego muestra los tamaños, el espacio libre, la carpeta, y QUEUE ANYWAY cuando la unidad no tiene espacio suficiente o no se puede medir.
- Cuando le toca, se instala sin preguntar nada. Un juego que no puede empezar se saltea: instalado mientras tanto, o su unidad ya no está. Al arrancar, la cola espera mientras se verifica la sesión guardada y mientras una cuenta con sesión iniciada todavía no tiene juegos de GOG en la lista.

## Ejecución

- **PLAY** inicia el programa de la tarea de juego principal (o el elegido con EXECUTABLE) a través de Explorer y espera a que el juego termine, como Play con un juego de Steam. Las rutas de la tarea de juego se buscan sin distinguir mayúsculas.
- Cuando el juego tiene una semilla de registro por aplicar o redistribuibles por ejecutar, Play escribe un plan de inicio y arranca `C:\orbis\steam-open.exe --play <app>`. steam-open aplica la semilla, ejecuta los redistribuibles y luego inicia el juego.
- PLAY está desactivado mientras una actualización está a medio colocar. Un juego cuya tarea de juego no nombra un programa pide elegir uno con EXECUTABLE.

## Valores del registro

- Cada instalación escribe una semilla en la carpeta del juego ([semillas de registro](STEAM_REGISTRY_SEEDS-es.md)), preparada para el próximo arranque. Contiene, en este orden:
  1. La clave de GOG Galaxy para el juego, `HKLM\Software\GOG.com\Games\<ID de producto>`, con los nombres de valor de Galaxy: `path`, `gameID`, `productID`, `gameName`, `buildId`, `langCode` y, cuando el juego tiene tarea de juego, `exe`, `exeFile`, `workingDir`, `launchCommand` y `launchParam`. Algunos lanzadores la leen (el de Diablo lee `PATH` para encontrar el juego).
  2. Valores predeterminados incorporados para un título cuyo script no trae valores que necesita. **The Witcher: Enhanced Edition** (`1207658924`): `InstallFolder` (la carpeta del juego), `IsDjinniInstalled`=1 y `RegionVersion`=`WE` en `HKLM\Software\CD Projekt Red\The Witcher`; para una instalación `en-US`, además `Language`=3 ahí y `TextLanguage`/`VoiceLanguage`=3 en `HKCU\Software\CD Projekt RED\Witcher\Settings`.
  3. Los valores `setRegistry` de los scripts. La raíz puede ser `HKEY_LOCAL_MACHINE` o `HKLM`, `HKEY_CURRENT_USER` o `HKCU`. Solo se escriben valores `string` y `dword`; las claves sin valor, los valores binarios y los valores sin nombre (predeterminados) quedan afuera.
- Un valor de máquina va a las dos vistas del registro (`HKLM32` y `HKLM`); uno de usuario, a `HKCU`. Un valor posterior con el mismo nombre gana, así que el valor propio de un script reemplaza al de Galaxy.
- Cuando la semilla se escribe otra vez (instalación, actualización o Play), se genera de nuevo. De la semilla anterior solo se conservan los valores que OrbisDesk no genera: en una semilla que escribió OrbisDesk (lo dice su primera línea), los que están bajo su nota "Kept from the previous seed"; una semilla escrita a mano se conserva entera. Un valor que OrbisDesk generaba antes y ya no genera (el de otro idioma, uno que el script de una actualización quitó) se va.
- Play también reconstruye la semilla a partir del registro de instalación y los scripts (sin volver a ejecutar las copias de los scripts) y la prepara si cambió, así un juego instalado por un OrbisDesk anterior recibe los valores que escribe este sin reinstalar.
- Una semilla ya aplicada también va a steam-open en cada Play, que vuelve a escribir los valores que el registro ya no tiene y deja los demás como los cambió el juego.
- Una semilla que no se puede aplicar bloquea ese arranque, como cualquier semilla.

## Actualizaciones y DLC

- La página de un juego instalado compara su registro con la compilación vigente de GOG. Cuando GOG tiene otra compilación, o cambiaron los DLC de la cuenta (uno comprado después, o uno que ya no se tiene), la página muestra UPDATE AVAILABLE y **UPDATE**.
- UPDATE corre en el lugar de descarga con STOP UPDATE. Solo se descargan los archivos que cambiaron, en el idioma instalado, a `.playden-update` junto al juego, así el juego se puede seguir jugando mientras tanto.
- Una actualización no se puede encolar: mientras corre otra descarga, UPDATE, GO ON UPDATING y FINISH UPDATE quedan en gris. Downloads muestra una actualización como UPDATED, UPDATE READY, UPDATE STOPPED o NOT UPDATED, nunca como una instalación.
- **Detenida:** una actualización detenida durante la descarga muestra UPDATE STOPPED con **GO ON UPDATING** (descarga solo lo que falta) o **DISCARD UPDATE** (borra solo la carpeta de la actualización; el juego queda como estaba).
- **El juego está abierto:** si lo inició PLAY, la actualización espera cuando todo está descargado: la página muestra UPDATE READY con **FINISH UPDATE** y DISCARD UPDATE. OrbisDesk no ve una copia iniciada desde el escritorio o el explorador de archivos: hay que cerrar el juego antes de actualizar.
- **Colocar los archivos:** primero se escribe el registro nuevo, los archivos se colocan por renombrado, se borran los que la nueva compilación ya no tiene, y luego los scripts corren otra vez y la semilla se reconstruye y se prepara. Esto no necesita red. Una actualización detenida en este paso muestra UPDATE HALF IN PLACE; PLAY queda desactivado hasta que **FINISH UPDATE** la completa.
- Todos los DLC comprados se instalan con el juego, y una actualización agrega o quita DLC según la lista de comprados. No hay elección de DLC.

## Redistribuibles

- El instalador descarga cada paquete `__redist` que nombra la compilación a `.playden-gog/redist/`, y el registro de instalación los lista. Play ejecuta los que le faltan al prefijo de Wine compartido de OrbisDesk (`ChooseRedist`):

| Paquete | Qué pasa |
|---|---|
| MSVC2005, MSVC2008 (y `_x64`) | se ejecuta (MSVC2005 con `/q`) |
| MSVC2010 a MSVC2026, DirectX, UE4REDIST | no se ejecuta: los cubren los builtins de Wine ("builtin") |
| dotNet35 a dotNet472, XNA | no se ejecuta: Wine Mono ("mono") |
| dotNetCore, dotNetDesktopRuntime | se ejecuta |
| PhysX, OpenAL | se ejecuta |
| ISI | no se ejecuta: OrbisDesk ejecuta los scripts por su cuenta ("native") |
| cualquier otro | no se ejecuta, se registra ("unknown") |

- steam-open los ejecuta después de la semilla y antes del juego, cada uno con los parámetros silenciosos de GOG (un `.msi` mediante `msiexec /i`), y detiene el que tarda más de 10 minutos. Play escribe `.orbisdesk-gog-redist.plan` junto al juego; steam-open escribe cada resultado en `.orbisdesk-gog-redist.done` bajo el ID del prefijo.
- Cada paquete se ejecuta una vez por prefijo. Solo `busy` (1618) se vuelve a intentar en el siguiente Play. Una falla queda registrada y nunca bloquea el juego. Un prefijo nuevo los ejecuta todos otra vez.
- Registros: `PWGOG play redist …`, `PWSTEAM gog_redist …` y `Z:\orbisdesk\steam\gog-redist.txt`.

## Límites conocidos

- Los paquetes que no se ejecutan igual se descargan.
- Los comandos de soporte de una compilación gen 1 (el ayudante de Galaxy de GOG) nunca se ejecutan.
- Los valores predeterminados de The Witcher se escriben solo para ese producto; sus valores de idioma, solo para `en-US`.

## Dónde está el código

- `native/gog/`: la cuenta y el inicio de sesión (`gog_account`, `gog_session`, `gog_signin`, `gog_library`), los datos de la página (`gog_details`), instalaciones, actualizaciones y semillas (`gog_install`), redistribuibles (`gog_redist`) y las pantallas de Big Picture (`gog_ui.inc.cpp`).
- `native/gog/playden/`: el código de GOG de Playden, su servidor web y la página para el teléfono; `native/gog/shim/`: reemplazos de dos cabeceras de Playden. `SOURCE.md` lista los archivos y los cambios de OrbisDesk.
- `native/steam/orbis_steam_open.c`: la aplicación y restauración de semillas, y `run_gog_redists`. `native/steam/patches/0015-http-stream-body.patch`: el cuerpo HTTP por streaming que usa el instalador.
- Pruebas: `tests/test_gog_host.py` (`tests/gog_host.cpp` contra el GOG y CDN de prueba de Playden en `tests/gog`, solo datos sintéticos).
