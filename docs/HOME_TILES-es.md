# Íconos de juegos en la pantalla de inicio de la PS4

[English](HOME_TILES.md) | [Español](HOME_TILES-es.md)

**Estado (2026-12-01):** la primera ronda funciona en la consola. En 05.23 (PS4 Pro Baikal, firmware 12.50, GoldHEN), con GTA IV:
- **ADD TO PS4 HOME** instaló el ícono con BGFT;
- el ícono arrancó OrbisDesk directamente en el juego;
- Salir del overlay volvió a la pantalla de inicio de la PS4.

El usuario lo confirmó, y los logs están en `reports/performance-05.21` a `05.23`. Falta el resto de la ronda de aceptación: la salida propia del juego, un cuelgue, el botón PS y un ícono borrado desde el inicio. Ver [A comprobar en la consola](#a-comprobar-en-la-consola).

**Cada ícono es un paquete que OrbisDesk arma en la consola**, con el nombre y la imagen del juego ([más abajo](#el-paquete-del-ícono)). En la 05.31, tres íconos hechos así (`ORBL00005` a `ORBL00007`) se instalaron, mostraron el nombre y la imagen del juego en el inicio y abrieron sus juegos. El usuario lo confirmó, y los logs están en `reports/performance-05.31`.

## Qué hace

En la página de un juego de Steam instalado en Big Picture, **ADD TO PS4 HOME** instala un ícono de ese juego en la pantalla de inicio de la PS4, con el nombre y la imagen del juego. Al elegir el ícono, OrbisDesk arranca directamente en el juego, sin el escritorio, y al salir del juego se vuelve a la pantalla de inicio. **REMOVE PS4 TILE** lo desinstala. Todo pasa en la consola: sin PC, sin FTP y sin instalar paquetes a mano.

El ícono arranca exactamente lo mismo que el acceso directo del juego en el escritorio (`ShortcutLaunchEntry` en [steam_shortcut.cpp](../native/steam/steam_shortcut.cpp)):

- el programa elegido con EXECUTABLE, o la primera entrada utilizable de Steam, con sus argumentos y su carpeta;
- `C:\orbis\steam-open.exe --play <app> --wait` para un juego con SteamStub o configurado para arrancar por el lanzador (ColdClient), que corre el plan de Play. GTA IV arranca así.

Un juego agregado a Big Picture que no es de Steam tiene la misma acción en su página. Su ícono arranca lo que arranca el PLAY de esa página: el programa, sus opciones de lanzamiento y su carpeta START IN, o la carpeta del programa si no hay ninguna.
- **Cómo arranca.** PLAY arranca el programa a través de Explorer, como guest junto al escritorio. El ícono hace lo mismo con `C:\orbis\steam-open.exe --play <id> --wait`, igual que un ícono de Steam con lanzador. En cada claim, OrbisDesk escribe el plan de lanzamiento `Z:\orbisdesk\steam\launch\<id>.plan` a partir del registro, y steam-open lo arranca con `CreateProcessW`. La 05.27, en cambio, corría el programa mismo como programa principal del título: Need for Speed: Most Wanted se cayó así dos veces, justo después de su contexto WGL, mientras que desde PLAY y desde el escritorio funciona. El registro sigue guardando el programa, así que los íconos hechos antes siguen funcionando sin rehacerlos. Para estos ID, steam-open no registra ninguna app de Steam en ejecución, igual que PLAY.
- **Clave.** Su registro usa el ID propio del juego (`NonSteamId(program)`, con el bit alto encendido, que ningún app ID de Steam tiene) y dice `kind=nonsteam`. El parser rechaza un registro cuyo ID y tipo no coinciden, así que un ícono no Steam y uno de Steam nunca se pueden confundir. Un registro de Steam no tiene línea de tipo, como todos los registros anteriores, así que los existentes siguen valiendo sin migración.
- **Nombre e imagen.** El nombre es el que el juego tiene en Big Picture. La imagen es la portada que el usuario le puso ahí (su portada guardada, agrandada); sin portada, el ícono lleva el de OrbisDesk. Nunca se le pregunta a la tienda de Steam por un juego no Steam.
- **REMOVE FROM LIBRARY** (OPTIONS en la página del juego) también quita el ícono del juego, y lo dice en la confirmación. Si no, el ícono sobreviviría a la única página que puede quitarlo. Primero se quita el ícono; si el instalador se niega, el juego sigue en la biblioteca y el mensaje dice por qué.
- **EDIT.** Elegir otro programa se rechaza mientras el juego tiene ícono: su ID cambiaría y el ícono se quedaría sin página. Las demás ediciones se guardan, y el mensaje avisa que el ícono conserva lo que tenía al crearse.
- **Juegos de Epic y GOG** (2026-12-17): también tienen ícono desde su página. Arranca `C:\orbis\steam-open.exe --store <id> --wait`, que le pasa el arranque a Big Picture, así el juego arranca como con su PLAY (el inicio de sesión de Epic, la semilla de registro de GOG). Su ID es el ID de tienda propio de OrbisDesk: uno de Epic tiene el bit alto, así que su registro dice `kind=nonsteam`; uno de GOG no. En los dos casos se ejecuta tal cual el comando `--store` del registro, sin plan de lanzamiento (`hl_is_store`).

## Cómo

```text
Big Picture: ADD TO PS4 HOME
  -> la imagen (native/steam/steam_covers.cpp TileIcon): el arte del juego como icon0.png de 512x512
  -> native/home_link_manager.c (en el eboot de OrbisDesk)
     elige un ID de título libre (desde ORBL00005),
     arma el paquete del ícono (native/home_link_pkg.c) como /data/pkg/OrbisDesk-Tile-<ícono>.pkg:
       los archivos del reenviador, el nombre del juego como TITLE, la imagen como icon0.png,
     escribe /data/orbisdesk/home-links/tiles/<ícono>.txt,
     instala el paquete con BGFT como /user/data/pkg/OrbisDesk-Tile-<ícono>.pkg,
     espera a que AppInstUtil liste el título y después borra el paquete
Inicio de la PS4: el ícono
  -> su reenviador (native/home_link_forwarder.c):
     lee su propio ID de título de /app0/home-link-tile.txt,
     escribe home-links/request desde el sandbox,
     hace el jailbreak con la llamada del SDK de GoldHEN, lanza ORBW00002 con sceSystemServiceLaunchApp,
     y sale con sceSystemServiceLoadExec("exit")
  -> la PS4 cierra el reenviador y arranca OrbisDesk (native/wine_hardware.c, home_link_claim):
     reclama el pedido, lo comprueba, resuelve el juego desde tiles/<ícono>.txt,
     escribe next-context.txt y next.txt como lo hace un programa iniciado desde el escritorio (W043, W262),
     y la marca de sesión home-links/session
  -> el juego corre como programa principal; cuando termina (o con Salir del overlay), la marca
     hace que el título se cierre en lugar de reiniciarse en el escritorio: de vuelta al inicio de la PS4
```

- **Identidad.** Cada ícono es un título propio de la PS4: `ORBL` y un número de 5 dígitos (`ORBL00005`…), con ID de contenido `IV0000-ORBL0000N_00-ORBISDESKLK0000N` ([home_link_ids.py](../tools/home_link_ids.py), [home_link.h](../native/home_link.h)). El gestor escribe el ID en cada paquete como `/app0/home-link-tile.txt`. En la consola una app no tiene `/app0/sce_sys/param.sfo` (errno 2), así que ese archivo es solo una alternativa. Ni OrbisDesk (`ORBW00002`), ni las sondas (`ORBB`, `ORBP`), ni los IDs comerciales son nunca IDs de ícono. Quitar un ícono solo desinstala un título que el propio registro de OrbisDesk nombra para ese juego.
- **Dónde están los archivos del reenviador.** Van dentro de OrbisDesk.pkg, en `/app0/home-links/forwarder`. Todo arranque es ROOT, y después del jailbreak de GoldHEN `/app0` ya no existe. El gestor los lee entonces en el montaje del paquete en el sandbox, `/mnt/sandbox/pfsmnt/ORBW00002-app0/home-links`.
- **Instalar.** BGFT solo acepta un paquete que esté en la carpeta de paquetes de la PS4: uno en `/data/orbisdesk` lo rechaza con "invalid content_url" (0x80990004). El paquete se escribe en `/data/pkg/OrbisDesk-Tile-<ícono>.pkg` y se le pasa al instalador con la ruta que ve el sistema, `/user/data/pkg/...`. Una instalación fallida borra el registro y el paquete, así que el ID vuelve a quedar libre. La entrada fallida queda en Descargas de la PS4, y hasta que el usuario la borre ahí, el sistema rechaza ese paquete (CE-38603-0); el mensaje lo avisa.
- **El reenviador.**
  - Carga libSceSystemService y libSceUserService desde la palabra aleatoria del sandbox (`/<palabra>/common/lib`), como los otros títulos; el `/system/common/lib` de una app da 0x80020002.
  - En 12.50 una app no encuentra `sceLncUtilLaunchApp`, así que usa la pública `sceSystemServiceLaunchApp`.
  - El servicio de lanzamiento solo acepta un proceso del sistema (0x8094000f), así que el reenviador hace el jailbreak primero.
  - El lanzamiento devuelve entonces 0x80940010: el sistema cierra el reenviador, que es una app grande, y después arranca OrbisDesk. El pedido queda para OrbisDesk. Cualquier otro error lo borra.
  - Nunca vuelve de `main`, porque el sistema lo toma como un cuelgue (CE-34878-0).
- **El pedido no lleva juego.** Solo dice qué ícono arrancó (`version`, ID de `request`, `tile`, `time`). OrbisDesk toma el juego, el programa, los argumentos y la carpeta de su propio registro de ese ícono, así que un pedido falsificado como mucho arranca un juego que ya tiene ícono.
- **Una vez y fresco.** OrbisDesk renombra el pedido antes de leerlo, así que cada uno se usa una sola vez. Rechaza, con el motivo en el log:
  - un pedido mal formado;
  - uno de más de 120 s, o 30 s adelantado respecto de su reloj;
  - un ícono desconocido, o un registro que ya no se puede leer.

  Ignora un pedido mientras hay pendiente un cambio de programa interno. El reclamo corre antes de la instalación del runtime del primer arranque. En 05.23 el pedido tenía 7 s cuando se reclamó.
- **Al salir.** Mientras el juego corre, la marca de sesión sobrevive a los reinicios propios de OrbisDesk: un reinicio por base fija, o `steam-open` pasándole el control al juego. Se borra cuando el juego termina y el título se cierra. Si queda una marca sin programa pendiente, se borra en el arranque siguiente, que entonces es uno normal: un cuelgue, el botón PS, un corte de luz.
- **`steam-open --wait`.** En una sesión de ícono, `steam-open.exe` es el programa principal del título, y el título termina con él. Sin la espera, el cargador ColdClient de GTA IV arrancaba, `steam-open` terminaba y OrbisDesk volvía al inicio 5 s después. Con `--wait` espera al proceso del plan, y después mientras corra cualquier programa que no sea uno de los hosts de servicios de Wine o el escritorio. `hl_next_files` agrega `--wait` por su cuenta, así que los íconos hechos antes de ese cambio no necesitan nada nuevo.
- **Por qué el reenviador no usa `launch.txt` ni `next.txt`.** Un traspaso fallido no debe cambiar el próximo arranque normal del usuario. El reenviador solo escribe su propio pedido de un solo uso, y `next.txt` solo lo escribe OrbisDesk, a partir de su registro validado.
- **Un ícono borrado desde el inicio.** Buscar el ícono de un juego, o un ID libre, le pregunta a AppInstUtil. Un registro cuyo ícono ya no está instalado se borra y queda en el log (`reconcile`), así que la página del juego vuelve a ofrecer **ADD TO PS4 HOME** y el ID queda libre. Una respuesta desconocida conserva el registro.

## El paquete del ícono

ADD TO PS4 HOME arma en la consola el paquete propio del ícono. Lleva el nombre del juego como `TITLE`, la imagen del juego como `icon0.png` y un ID de título propio entre `ORBL00005` y `ORBL00099`: el más bajo sin registro que no esté instalado. La pantalla de inicio lee las dos cosas de la instalación, como con cualquier otro título.

- **El generador.** [home_link_pkg.c](../native/home_link_pkg.c) arma el mismo PKG fake (tipo de volumen `pkg_ps4_app`) que arma PkgTool de OpenOrbis con el gp4 de `tools/orbis_package.py`: el `param.sfo` del ícono, el PFS interno y el externo con su cifrado XTS y las firmas de bloque, las entradas de PlayGo, `license.dat` y `license.info`, todos los digests y la firma del encabezado. Solo necesita claves que publica LibOrbisPkg: la firma del encabezado es una operación de clave pública, y `license.dat` se firma con la clave RIF de depuración publicada. Es un port de LibOrbisPkg, así que el archivo es LGPL-3.0-or-later ([terceros](../THIRD_PARTY-es.md)). Es C99 puro con su propio SHA-256, HMAC, AES y exponenciación modular RSA, y solo importa libc. En la 05.31 armar un paquete tardó unos 0,8 s, y BGFT instaló sus 6,6 MB en 2 a 3 s.
- **Sus entradas.** `tools/build-home-forwarder.py` escribe los archivos del reenviador (`eboot.bin`, `sce_module/libc.prx`, `sce_module/libSceFios2.prx`, `sce_sys/about/right.sprx`) y el `sce_sys/icon0.png` de OrbisDesk en `out/home-forwarder/forwarder/`. `build-wine-hardware.py` los incluye en `/app0/home-links/forwarder/`. El gestor agrega `home-link-tile.txt` y la imagen, y escribe el paquete directamente en la carpeta de preparación.
- **Imagen.** Antes de instalar, Big Picture busca el arte del juego en tamaño completo igual que las portadas: la portada de biblioteca de la tienda, las rutas fijas `library_600x900.jpg` y después el encabezado apaisado. Lo convierte en un PNG de 512x512: el arte entero y centrado sobre un fondo oscuro difuminado con sus propios colores (`Covers::TileIcon`, codificado con stb_image_write). Sin red, usa la portada de 144x216 que Big Picture guarda, agrandada. Un juego sin ningún arte recibe el ícono de OrbisDesk (`generate … icon=orbisdesk`).
- **Nombre.** El nombre del juego en Big Picture. Se corta en un límite de carácter UTF-8 a los 127 bytes que entran en `TITLE`.
- **Si falla.** No hay otra forma de hacer un ícono. Si no se puede armar el paquete, no se instala nada, el mensaje dice por qué y el log tiene `generate … ok=0 why=…`. Con los 95 ID en uso, el mensaje pide quitar un ícono primero.
- **Test de host.** `tests/test_home_link_pkg_host.py` arma `ORBL00042` con un nombre no ASCII desde los archivos del reenviador. `pkg_validate` de PkgTool da sus 28 comprobaciones OK, `pkg_extract` devuelve cada archivo idéntico byte a byte, y dos armados son idénticos. `tools/orbis_package.py` empaqueta los mismos archivos como `ORBL00001`; con las marcas de tiempo de PkgTool, el generador da ese paquete byte a byte.

### La pantalla de inicio desde un ícono

Cuando OrbisDesk arranca desde un ícono (un claim válido, o un reinicio dentro de la sesión de ese ícono), su pantalla de inicio es la del juego:
- la imagen del juego va donde está el logo de OrbisDesk, en 235x235 píxeles (la altura del logo), centrada sobre él y sobre negro. Solo se dibuja el arte: el fondo difuminado que lo rodea en la imagen del tile de Home aquí es negro, como el fondo. El PNG del tile indica dónde está el arte en un chunk `tEXt` (`OrbisDesk-art`, `x,y,w,h`), que no cambia sus píxeles ni el tile de Home;
- quedan "ORBISDESK" y la barra verde con su porcentaje;
- no se muestran la versión, el texto de la etapa debajo de la barra ni la indicación de MANAGE INSTALLATION.

La imagen es la del paquete del ícono. El gestor la guarda como `home-links/tiles/<ícono>.png` cuando arma el ícono, y la borra junto con él. [home_link_cover.c](../native/home_link_cover.c) la decodifica con el `stb_image` del SDK (solo PNG, fijado por hash) y la escala. Un ícono sin imagen del juego, o cuyo archivo falta o no se decodifica, muestra el logo. Los íconos de builds hasta la 05.31 tienen la imagen que esas builds guardaron ahí. Un arranque normal no cambia. `tests/test_home_link_cover_host.py` comprueba en el host el escalado y las fallas.

### Íconos de builds hasta la 05.31

Las builds hasta la 05.31 instalaban paquetes ya armados, `ORBL00001` a `ORBL00004`, llamados `OrbisDesk Link N` y con el ícono de OrbisDesk. Después, en cada arranque, escribían el nombre del juego en la base de aplicaciones del sistema (`/system_data/priv/mms/app.db`) y su imagen en `/user/appmeta/<ícono>/`. Ese camino ya no existe:
- OrbisDesk ya no abre `app.db` ni escribe en `/user/appmeta`, e ignora los archivos `names-off`, `names-on` y `generate-on`.
- Los íconos instalados entonces siguen abriendo sus juegos y se pueden quitar, porque sus registros y el claim no cambiaron. Conservan el nombre y la imagen que el sistema tiene ahora para ellos.
- Los íconos nuevos nunca usan esos cuatro ID.
- Las copias de `app.db` hechas entonces quedan en `home-links/appdb-copies/` hasta que se borren a mano.

## Compilación

```sh
# los archivos del reenviador, en out/home-forwarder/forwarder/ con manifest.json
python3 tools/build-home-forwarder.py
# después la cadena habitual: build-steam-hosted.py (la acción de Big Picture) y build-wine-hardware.py,
# que incluye out/home-forwarder/forwarder/ en /app0/home-links/forwarder/ y lo registra en manifest['home_tiles']
```

Los archivos le suman unos 6,6 MB a OrbisDesk.pkg. Sin `out/home-forwarder/manifest.json`, la compilación no lleva íconos y Big Picture no muestra la acción. Un manifiesto de una compilación anterior del reenviador, con paquetes ya armados, detiene `build-wine-hardware.py`: hay que volver a correr el constructor del reenviador.

La compilación de producto de CI (`tools/ci/build-product.py`) corre `build-wine-hardware.py --home-forwarder build`. Un espacio de trabajo limpio no tiene un `wine.elf` anterior, así que el constructor de hardware arma el reenviador justo después de enlazar el `wine.elf` de esta compilación. Revisa las importaciones del reenviador contra ese ELF y contra [home-forwarder-proven-imports.txt](../tools/home-forwarder-proven-imports.txt), las importaciones que un ícono ya ejecutó en la consola (`_fcntl` viene del `open()` de la libc del SDK, que `wine.elf` no importa). En ese modo, si falta el reenviador la compilación se detiene. La dev 04.51 (corrida 47556799810) se compiló sin él y no ofrecía ADD TO PS4 HOME.

Tests de host: `tests/test_home_link_host.py` (formatos, ID, la comprobación de la imagen), `tests/test_home_link_pkg_host.py` (el paquete), `tests/test_home_link_cover_host.py` (la imagen de la pantalla de inicio) y `tests/test_steam_bigpicture_host.py` (la imagen del ícono).

## Límites de esta versión

- **Hace falta GoldHEN.** El reenviador necesita el jailbreak de GoldHEN para lanzar OrbisDesk.
- **95 íconos.** Los ID son `ORBL00005` a `ORBL00099`. Con todos en uso, la acción lo avisa, y quitar un ícono libera su ID.
- **Un ícono de builds hasta la 05.31** conserva el nombre y la imagen que tiene ahora. Si el sistema reconstruye su base, vuelve a mostrar `OrbisDesk Link N`. Para darle un paquete propio, hay que quitarlo y volver a agregarlo.
- **OrbisDesk abierto.** Un ícono es una app grande, igual que OrbisDesk, así que con OrbisDesk abierto la PS4 cierra OrbisDesk primero. Se pierde lo que no se haya guardado en OrbisDesk. Todavía no se observó en la consola.
- **Una instalación fallida.** Antes de reintentar hay que borrar a mano la entrada en Descargas de la PS4 (CE-38603-0).
- **Pantalla de espera.** El gestor espera al instalador (hasta 180 s) detrás de la pantalla de espera de Big Picture, en lugar de hacerlo en segundo plano.
- **Un ícono conserva lo que tenía al crearse.** El registro guarda el programa, las opciones y la carpeta del momento de la creación, y el paquete guarda el nombre y la imagen. Si se cambia el EXECUTABLE de un juego de Steam, o las opciones, la carpeta, el nombre o la portada de uno no Steam, el ícono no lo sigue: hay que quitarlo y volver a agregarlo.
- **Desinstalar el juego no quita su ícono.** Un ícono cuyo juego ya no está registra en el log el programa faltante al arrancar.

## Logs

- `/data/orbisdesk/home-links/forwarder.log`, una línea `PWHOMELINK forwarder …` por paso:
  - `version=… start` y `module name=… rc=… path=/<palabra>/common/lib/…`;
  - `launch_lookup lnc=… public=… via=`;
  - `request tile=… request=… write=0 where=sandbox`;
  - `foreground_user`, `launch_jailbreak rc=0`;
  - `launch title=ORBW00002 request=… rc=`, y después `launch_after_close` (0x80940010, el caso normal) o `launch_refused request_removed=`;
  - `end`.
- El log de la corrida de OrbisDesk, líneas `PWHOMELINK`:
  - `available=1 packages=…` la primera vez que una página de juego pregunta, o `available=0 reason=no_forwarder` con el errno de cada carpeta;
  - `module`, `appinstutil_init`, `bgft_init`;
  - `generate appid=… tile=… ok=… icon=<game|orbisdesk> bytes=… ms=… why=…`, `stage tile=… file=… url=…`, `bgft_register`, `bgft_start`, `bgft_done`, `create tile=… installed=1`, o `bgft_progress rc=… error=…` si la instalación falla. La 05.31 registró `bytes=12992` para un paquete de 6,6 MB, porque el `stat` de libc leía el campo equivocado; ahora la línea usa el del título;
  - `remove tile=… installed=…`, `uninstall tile=… rc=…`, `reconcile tile=… absent record_removed`;
  - al arrancar, `screen tile=… cover=<0|1> why=…` cuando la pantalla de inicio es la del ícono (`cover=0`: el logo, con el motivo), `claim request=… tile=… appid=… exe=… written=1 age_s=…`, o `request rejected=…`, `ignored=switch_pending`, `record=…`, `session_stale removed=…`;
  - `return_to_home session_removed=1` cuando el título se cierra, después de `overlay_exit return_to_home` si se salió con Salir del overlay.
- De Big Picture, `PWSTEAM home_tile create app=… non_steam=… icon=<store|library|header|cover|none> bytes=… rc=…`, de dónde salió la imagen (en un juego no Steam, solo `cover` o `none`),
- `PWSTEAM home_tile remove app=… non_steam=… rc=…`, y para un juego con ColdClient o SteamStub, `PWSTEAM play wait app=… done=… after_s=… last=… desktop_thread=… own=… pumped=…` cuando termina la espera (`own=1`: el hilo de steam-open es dueño de la ventana del escritorio, y `pumped` cuenta los mensajes que despachó mientras esperaba).

## A comprobar en la consola

Una sola consola (PS4 Pro Baikal, GoldHEN, firmware 12.50).

Probado en 05.23 (con los arreglos de 05.21–05.22), con GTA IV por ColdClient:

1. Instalar: `available=1` en el montaje del sandbox, `bgft_done … s=3`, `create … installed=1`, y el ícono en el inicio.
2. Arrancar desde el inicio con OrbisDesk cerrado:
   - el reenviador escribe su pedido desde el sandbox, sin necesitar el jailbreak para eso;
   - su lanzamiento da 0x80940010;
   - OrbisDesk reclama el pedido (`age_s=7`) y arranca en el juego.
3. Salir del overlay vuelve al inicio (`overlay_exit return_to_home`, `return_to_home session_removed=1`).

Probado en la 05.31, con íconos armados en la consola:

4. ADD TO PS4 HOME para tres juegos: `generate … ok=1 … ms=772` a `857`, `bgft_done … s=2` o `3`, `create … installed=1`, y los íconos `ORBL00005` a `ORBL00007` en el inicio con el nombre y la imagen del juego.
5. Quitar: `remove tile=ORBL00001 …`, `uninstall … rc=0`, para íconos de las builds anteriores.
6. Un ícono armado en la consola arranca su juego (`claim tile=ORBL00005 non_steam=1 plan_written=1`), y NFSMW llena la pantalla (`PWSINK fullscreen on`).

Pendiente:

7. La salida propia del juego vuelve al inicio (`PWSTEAM play wait`, después `return_to_home`), y el siguiente arranque normal de OrbisDesk abre el escritorio.
8. El ícono con OrbisDesk abierto, y el ícono dos veces seguidas.
9. Un cuelgue del juego, y cerrar el título con el botón PS: el siguiente arranque es uno normal (`session_stale`).
10. Un ícono borrado desde la pantalla de inicio: OrbisDesk lo concilia, y se puede volver a agregar.
11. La primera build sin el camino anterior:
    - un ícono de la 05.31 o anterior (`ORBL00001` a `ORBL00004`) sigue abriendo y se puede quitar;
    - un juego sin arte recibe el ícono de OrbisDesk (`generate … icon=orbisdesk`);
    - ninguna línea `meta` ni `sqlite` al arrancar;
    - la pantalla de inicio desde un ícono muestra la imagen del juego en lugar del logo, la barra, sin versión ni texto de etapa (`screen … cover=1`); un arranque normal no cambia.
12. Un juego no Steam con portada:
    - ADD TO PS4 HOME (`create … non_steam=1 icon=cover`, y `kind=nonsteam` en `tiles/<ícono>.txt`);
    - el ícono arranca el juego con sus opciones y su carpeta: `claim … non_steam=1 plan_written=1`, después `PWSTEAM url run via=shortcut app=<id> … launched=1` y `PWWOW guest32 launch`, sin un `PWJB source=relaunch` hacia el juego mismo;
    - un juego que fija su propio modo de pantalla la llena como desde PLAY, y STRETCH se aplica: después de `PWSINK mode set`, una línea `PWSINK fullscreen on hwnd=…`. 05.28 (run-0064): NFSMW fijó 1280x960 y quedó en 4:3 sobre el fondo de pantalla. Sin explorer, lo más probable es que la ventana del escritorio sea del hilo de steam-open (lo dice `own=` en la línea de la espera; todavía no se vio en la consola), y el wndproc del escritorio de win32u la agranda al nuevo modo con `WM_DISPLAYCHANGE`. steam-open esperaba con `WaitForSingleObject`, así que el escritorio quedó en 1280x720 y recortaba la ventana del juego. Ahora despacha mensajes mientras espera, pero en la 05.29 (run-0076, run-0078) siguió en 4:3: la ventana del juego conservó los 1280x720 del escritorio, con su imagen de 1280x960 encajada adentro. El driver (ps5drv, [build-win32u-ps4.py](../tools/build-win32u-ps4.py)) ahora toma como pantalla completa la ventana más alta que cubre el escritorio con su propia imagen de Vulkan, mientras hay fijado un modo distinto del escritorio. Su imagen es la vista, como en un modo emulado, y registra `PWSINK fullscreen desktop_window hwnd=… mode=1280x960 image=1280x960 client=… at=…` antes de `PWSINK fullscreen on`. La 05.30 (run-0081, run-0083) registró las dos líneas, pero la vista quedó en 1280x720 con la imagen en (160,0)-(1120,720), todavía en 4:3. Sin el escritorio de explorer, Wine emula 1280x960 escalándolo dentro de la pantalla de 1280x720, así que el cliente de la ventana ya es (160,0)-(1120,720) y las barras quedan fuera de él. El paso de ESTIRAR tomaba una imagen que llena su cliente como una imagen sin barras. Ahora, en una ventana que encuentra esta regla, la imagen es la vista en cualquier caso, y la línea `fullscreen on` debería decir `960x720 of 1280x720`. La 05.31 lo confirmó: NFSMW desde su ícono llenó la pantalla. En la 06.28 (run-0314, con su configuración reiniciada) fijó 640x480, menor que el escritorio: Wine lo emuló igual, la ventana cubrió la pantalla con su área cliente en (160,0)-(1120,720), y el modo 640x480 pasó a ser la vista con ese cliente dibujado adentro, escalado dos veces (corrido a la derecha y cortado, y ESTIRAR no servía). Ahora un área cliente que Wine centró en la pantalla mientras hay un modo distinto del escritorio también tiene su imagen como vista, sea el modo menor o mayor: `PWSINK fullscreen scaled_mode hwnd=… mode=640x480 … client=160,0-1120,720`, y después `fullscreen on … 960x720 of 1280x720`;
    - no se ve el escritorio: el arranque de un ícono registra `PWHOMELINK wallpaper none` y no dibuja fondo de pantalla, así que la pantalla está negra hasta que aparece la ventana del juego, y alrededor de ella. La 05.28 mostraba el `orbis-hills.bmp` por defecto, porque explorer, que pone el fondo propio del usuario sobre el de fábrica, no corre en un ícono;
    - REMOVE FROM LIBRARY (OPTIONS) quita el ícono, y el juego sale de la biblioteca;
    - uno sin portada recibe el ícono de OrbisDesk y su nombre.

## Fuentes

Las interfaces del instalador, el desinstalador y el lanzamiento son las que usa el homebrew de PS4:

- el [instalador](https://github.com/LightningMods/Itemzflow/blob/4013e1ef188672db63346fef4221b1d8f4f13f02/itemzflow/source/installpkg.cpp) y [Launch_App](https://github.com/LightningMods/Itemzflow/blob/4013e1ef188672db63346fef4221b1d8f4f13f02/itemzflow/source/utils.cpp#L2042) de Itemzflow;
- el [encabezado SystemService de OpenOrbis](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/blob/0a1aaf9dd4a92695538bdeb09fb056d06dd11725/include/orbis/SystemService.h).

El formato del paquete sigue a [LibOrbisPkg](https://github.com/maxton/LibOrbisPkg/tree/643477263b2644e0803e0f58b8726ea4e3f3b7d4) (LGPL-3.0), del que `home_link_pkg.c` es un port.

No se copió código de las demás fuentes. La llamada al jailbreak de GoldHEN sigue el [GoldHEN Plugins SDK](https://github.com/GoldHEN/GoldHEN_Plugins_SDK) (MIT), como en las sondas existentes.
