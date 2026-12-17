# La Epic Games Store en Big Picture

[English](STEAM_EPIC_GAMES.md) | [Español](STEAM_EPIC_GAMES-es.md)

El cliente de Steam de OrbisDesk ([Big Picture](STEAM_BIG_PICTURE-es.md)) también inicia sesión en una cuenta de Epic Games y lista sus juegos. El código de Epic solo está en el cliente compilado dentro de OrbisDesk (`tools/build-steam-hosted.py`, `EPIC_STORE`). El título aparte S4 (`tools/build-steam-s4.py`) lo compila con stubs, sin pantallas de Epic.

Los archivos del protocolo de Epic vienen de Playden PS5 (`native/epic/playden/`, ver su `SOURCE.md`). El código propio de OrbisDesk está en `native/epic/`.

## Inicio de sesión y biblioteca

- **Settings › Epic Games account** inicia sesión con el código de dispositivo de Epic. Se muestran un código QR y un código corto. El código se ingresa en epicgames.com/activate desde un teléfono o desde el navegador de la consola. La pantalla avanza cuando Epic confirma. Círculo cancela mientras se muestra el código.
- Los juegos de la cuenta aparecen en **Library › Epic Games**, con las portadas de Epic y una etiqueta EPIC. Triángulo en esa vista vuelve a consultar a Epic. No se listan los ítems del marketplace de Unreal, mods, DLC ni complementos.
- La sesión se guarda: en el siguiente arranque la lista guardada aparece enseguida mientras se consulta de nuevo a Epic. **Sign out** está en la misma fila de Settings. Borra de la consola la sesión guardada y la lista.
- Almacenamiento: `/data/orbisdesk/epic`. El refresh token se sella con AES-GCM, igual que la sesión de Steam (`epic_session.cpp`, `SealedSave` de `steam_session.cpp`). La lista de juegos es `library.txt` y las portadas están en `art/`.
- **Privacidad:** las líneas de registro (`PWEPIC`) llevan solo el paso y su resultado. No se registra ningún token, código, nombre visible ni ID de cuenta (`tests/test_epic_host.py` lo verifica).
- **Un paso más:** cuando Epic aprueba el código pero pide aceptar algo en la cuenta antes (sus términos o la política de privacidad), la consola muestra el QR de la página de Epic para eso, con el nombre que da Epic. Aceptalo ahí con la misma cuenta y apretá Cruz para iniciar sesión de nuevo. El log guarda el nombre y la dirección de la página sin su consulta (`PWEPIC device corrective action=`).

## Biblioteca por tienda

Desde que llegó la tienda de Epic, la columna de Library es All Games, Installed, después una vista por tienda (Steam, Epic Games, Local), Favorites y las unidades. **Local** es lo que se llamaba Non-Steam: juegos que ya están en la consola, agregados a mano. Su etiqueta es LOCAL. Cuadrado en la columna cambia un filtro de tienda (ALL, STEAM, EPIC, LOCAL), que se muestra junto a SORT. El filtro acota All Games, Installed, Favorites y las unidades.

Settings muestra siete filas alrededor de la seleccionada, con una barra de desplazamiento y marcas MORE, así la lista más larga entra arriba de la explicación.

## Instalación

- **INSTALL** en la página de un juego de Epic lo instala. Usa la unidad predeterminada si hay una, si no el selector de unidad que usan los juegos de Steam. La instalación corre en Downloads (una descarga a la vez), con progreso, velocidad y pausa.
- **Dónde:** `/data/orbisdesk/epic-games/<ID del ítem de catálogo>` en la unidad interna, `<unidad>/Epic Games/<id>` en un USB, al lado de las carpetas de Steam, nunca adentro. `.orbisdesk-epic` en esa carpeta guarda la build instalada y cómo arrancarla (programa, carpeta, argumentos, prerrequisito).
- **Un idioma:** si las etiquetas de instalación de la build nombran idiomas, solo se instala el idioma elegido en Settings › Steam language.
- **Instalaciones detenidas:** STOP en la página (o Cuadrado en Downloads) pausa. Una instalación detenida puede seguir, bajando solo lo que falta, o borrarse. Una carpeta con archivos pero sin registro es una instalación detenida: aparece en Downloads › Paused y como GO ON en su página. Una instalación que nunca podrá seguir (sin build de Windows, no comprado, un launcher de terceros) y no escribió ningún archivo del juego borra su carpeta, así el juego figura como no instalado.
- **Los juegos instalados** aparecen en Installed y en la vista de su unidad, con la letra de unidad. UNINSTALL (OPTIONS en la página) pregunta antes y borra la carpeta del juego, sus accesos directos y su ícono de PS4.
- Cada archivo se verifica (SHA-1 y tamaño) después de escribirse, y uno dañado se vuelve a bajar. Las escrituras cubren bloques enteros de 64 KiB: la unidad de la PS4 pierde la parte de una escritura que empieza dentro de un bloque (`native/epic/playden/SOURCE.md`).
- En la consola, `stat`/`fstat`/`lstat` en los archivos de Epic de Playden pasan por `sceKernelStat`/`sceKernelFstat` (`native/epic/shim/ps4_stat.h`): el `struct stat` del SDK no es el del kernel.

## Jugar

- **PLAY** en la página de un juego instalado arranca el programa que nombra su registro de instalación (programa, carpeta de trabajo, argumentos) a través de Explorer, y espera a que el juego termine, como Play para un juego de Steam.
- **Con sesión de Epic:** antes de arrancar, OrbisDesk le pide a Epic un código de intercambio de un solo uso con el token de la cuenta y agrega los argumentos que el launcher de Epic le da a un juego (`-AUTH_LOGIN=unused -AUTH_PASSWORD=<código> -AUTH_TYPE=exchangecode -epicapp=… -epicenv=Prod -EpicPortal -epicusername=… -epicuserid=… -epiclocale=en -epicsandboxid=<namespace> -epicdeploymentid=…`). Epic Online Services arranca solo con el sandbox y el deployment id juntos; el deployment id se pide una vez y queda en el registro de instalación. Por ahora el idioma es siempre `en`.
- **Token de propiedad:** un juego cuyo ítem de catálogo tiene el atributo `OwnershipToken` (Death Stranding, Hogwarts Legacy) recibe uno, escrito con permisos 0600 en `/data/orbisdesk/epic/launch.ovt` y nombrado con `-epicovt`. Se borra cuando el juego termina. Sin él, el juego no arranca.
- **Sin conexión con Epic:** un juego que puede correr offline pregunta "Start it without Epic?". Uno que no puede no arranca.
- **El código de intercambio nunca se registra:** las líneas `PWLAUNCH` de Explorer, la traza de procesos de kernelbase y las líneas `PWSEP`, `PWWOW` y `switch_program` del título lo muestran como `-AUTH_PASSWORD=<hidden>`.
- El pedido de arranque de Explorer admite 1023 caracteres de línea de comandos. Una más larga (una ruta muy larga con muchos argumentos) se rechaza con un mensaje en lugar de arrancar el juego con el inicio de sesión cortado.
- La clave del esquema de URL del Epic Games Launcher (`HKCR\com.epicgames.launcher`, en las dos vistas del registro) existe en el prefijo sin manejador: Fallout: New Vegas y otros títulos con EOS se cierran enseguida sin ella. No abre nada.
- El overlay de Epic dentro del juego no está configurado (`EOS_NotConfigured`): las compras dentro del juego y el overlay social están apagados.

## La página de un juego

- La página de un juego de Epic se dibuja como la de un juego de Steam: la portada, una línea de estado, una tabla de datos y una nota.
- **Sin instalar:** la primera vez que se abre la página, se le pide a Epic en segundo plano la build actual del juego (`native/epic/epic_details.cpp`). Hasta que responde, los datos dicen "Asking Epic…". La respuesta se guarda durante la sesión; una que falló se vuelve a pedir la próxima vez que se abre la página. La página muestra los tamaños de descarga e instalación, medidos sobre todos los archivos, así que un juego instalado en un solo idioma ocupa menos de lo que se muestra.
- Un juego que no se puede instalar acá (sin build de Windows, o con un launcher de terceros en su ítem de catálogo) lo dice, e INSTALL aparece en gris.
- **Instalado:** tamaño, ubicación, programa, versión y necesidades de Epic online salen del registro de instalación. Si la build actual de Epic es otra, VERSION agrega `EPIC HAS <build>`.
- **EXECUTABLE** elige el programa que arranca PLAY, como en la página de un juego de Steam o local. El programa y la carpeta tienen que estar dentro de la carpeta del juego. SAVE guarda la elección (`.orbisdesk-launch-exe.txt` en la carpeta del juego), USE EPIC'S vuelve al programa y los argumentos del manifiesto, CANCEL lo deja como estaba. El programa elegido igual recibe los argumentos de inicio de sesión.
- El idioma sale de Settings › Steam language; la página no tiene una elección propia.
- **Los controles de la página** siguen a los de la página de un juego de Steam: Izquierda y Derecha eligen una acción, Cruz la ejecuta, Círculo vuelve (no hay botón BACK) y OPTIONS desinstala un juego instalado después de preguntar.

## Accesos directos e íconos de PS4

- **Accesos directos:** una instalación escribe el acceso directo del juego en el Escritorio y en Inicio » Programs » Epic Games, como una instalación de Steam. Settings › Create shortcuts los vuelve a escribir para todos los juegos de Epic instalados, junto con los de Steam. UNINSTALL los borra; un acceso directo con el mismo nombre que hizo el usuario no se toca. Una actualización los conserva.
- **Qué arrancan:** `C:\orbis\steam-open.exe --store <app>`, con el programa del juego como ícono. steam-open le pasa el arranque al cliente de Steam del título, como el acceso directo de un juego de Valve Steam (Online): Big Picture se abre (o vuelve) y arranca el juego como PLAY, con los argumentos de inicio de sesión de Epic y el token de propiedad de ese arranque. El programa elegido con EXECUTABLE se respeta sin rehacer el acceso directo. Si la tienda no tiene sesión iniciada, y por eso el juego no está en la biblioteca, Big Picture lo avisa.
- **Ícono de PS4:** ADD TO PS4 HOME en la página de un juego instalado agrega un ícono en Home que arranca el mismo `steam-open.exe --store <app> --wait`; REMOVE PS4 TILE lo quita, y UNINSTALL también. La imagen del ícono es la portada guardada del juego, nunca el arte de Steam (ver [Íconos de juegos en la pantalla de inicio de PS4](HOME_TILES-es.md)).

## Actualizaciones y DLC

- La página de un juego instalado compara su registro con la build actual de Epic. Si Epic tiene otra build del juego, o de un DLC que la instalación tiene, o un DLC que la cuenta posee y la instalación no, la página muestra UPDATE AVAILABLE y ofrece **UPDATE** (VERSION dice `windows.1.0.4 · EPIC HAS windows.1.0.5`).
- UPDATE corre en el lugar de descarga como una instalación, con progreso en Downloads y STOP UPDATE. Mientras otro juego se descarga, UPDATE, GO ON UPDATING y FINISH UPDATE aparecen en gris.
- Solo se bajan los archivos que cambiaron: un archivo no cambió si el plan instalado lo tiene con el mismo tamaño y SHA-1 y está en la unidad con ese tamaño. La actualización mantiene el idioma con el que se instaló el juego. Los archivos cambiados van a una carpeta de preparación al lado del juego (`.playden-update/staging`, en la misma unidad, así los archivos se ponen en su lugar renombrándolos), con un registro de pasos `update.json`.
- Cuando todo está preparado, los archivos se ponen en su lugar, se borran los que la build nueva ya no tiene, y el plan, la lista de archivos y el registro pasan a la build nueva. Cada paso puede correr de nuevo después de una interrupción; no se toca nada fuera de la carpeta del juego y nunca se siguen enlaces.
- **El juego está corriendo:** si el juego se arrancó con PLAY desde su página, la actualización espera al terminar la preparación (UPDATE READY en Downloads); después GO ON UPDATING en la página pone los archivos en su lugar sin volver a bajarlos. OrbisDesk no ve una copia del juego arrancada desde el escritorio de Windows o el explorador de archivos: cerrá el juego antes de actualizarlo.
- **A medio poner:** mientras se ponen los archivos en su lugar la página muestra UPDATE HALF IN PLACE, PLAY está apagado, y FINISH UPDATE lo completa (no hace falta red).
- **Detenida:** una actualización detenida durante la preparación muestra UPDATE STOPPED con GO ON UPDATING (conserva lo bajado) o DISCARD UPDATE (borra solo la carpeta de preparación; el juego queda como estaba).
- **DLC:** la página lista los DLC que toma una instalación (los recursos de Windows que lista el ítem de catálogo del juego, y los ítems comprados de su namespace que nombran al juego como juego principal), con sus tamaños. El registro de instalación guarda el id, la app, el namespace, la build y el SHA-1 del manifiesto de cada DLC. Un juego instalado antes de que se registraran los DLC muestra UPDATE AVAILABLE una vez si la cuenta tiene DLC; esa actualización baja solo lo que falta y corrige el registro.
- La aplicación de Playden deja en la carpeta del juego una marca `.playden-files-changed` de 3 bytes; OrbisDesk no la lee, y UNINSTALL la borra con la carpeta.

## La cola de descargas

- Mientras otro juego se descarga, INSTALL de un juego de Epic (o GO ON en una descarga detenida) aparece en gris y se ofrece **ADD TO QUEUE**. Un juego en cola muestra "QUEUED · STARTS AFTER THE ACTIVE DOWNLOAD" y **REMOVE FROM QUEUE**.
- ADD TO QUEUE pregunta todo de entrada: dónde (una descarga detenida sigue en su propia carpeta; si no, la unidad predeterminada, o el selector de unidad con "make it the default"), después una página con el tamaño de descarga, el de instalación, el espacio libre en esa unidad, la carpeta y después de qué arranca. Cruz lo pone en cola; el botón dice QUEUE ANYWAY, con un aviso, cuando a la unidad le falta espacio o no se puede medir.
- **Su turno** (el primero de la cola cuando termina la descarga activa, o Cruz sobre él en Downloads) instala en la carpeta de la descarga detenida o en la unidad con la que se puso en cola, sin preguntar nada. Un juego que no puede arrancar se saltea con una línea en FINISHED: sin sesión de Epic, su unidad ya no está, o se instaló mientras tanto.
- **Al arrancar**, la cola espera mientras se lee la lista de Epic, en lugar de descartar un juego de Epic que la biblioteca todavía no tiene. Si no puede llegar ninguna lista (con sesión, sin lista guardada, sin red) no espera, así los juegos de Steam que están detrás no quedan trabados.
- El id de un juego de Epic en la cola tiene el bit 30 encendido (`EpicAppId`), así no choca con un app id de Steam en los archivos de la cola. Una build sin cola de Epic descarta esa entrada.
