# Localización al chino simplificado de OrbisDesk

[English](zh-cn-localization.md) | [Español](zh-cn-localization-es.md)

La rama `zh-cn` localiza al chino simplificado sobre `dev` (17f3f2d) y se entregó en tres lotes.

## Alcance

### Primer lote (UI nativa con stb_truetype)
- Interfaz de Steam Big Picture: `steam_bp.cpp`, `steam_bigpicture.inc.cpp`, `steam_bigpicture_state.inc.cpp`, `steam_client.cpp`, `steam_emu.cpp`, `steam_install.cpp`, `steam_nonsteam_ui.inc.cpp`, `steam_s3.cpp`, `steam_storage.cpp`, `steam_storage_ui.inc.cpp`, `steam_valve_client.cpp`, `orbis_steam_open.c`.
- Epic: `epic_ui.inc.cpp`, `epic_account.cpp`, `epic_details.cpp`, `epic_install.cpp`.
- GOG: `gog_ui.inc.cpp`, `gog_account.cpp`, `gog_details.cpp`, `gog_install.cpp`, `gog_signin.cpp`.
- Tipografía: Noto Sans SC subseteada (contornos glyf), guardada en el repositorio como fragmentos base64 puramente ASCII en `assets/fonts/orbis-cjk.b64-*`, con el hash en `assets/fonts/orbis-cjk.lock.json`; durante la construcción `stage_cjk_font` de `tools/wine_fonts.py` la decodifica en `drive_c/windows/Fonts/orbis-cjk.ttf` y la registra en el registro. `load_fonts` de `steam_ui.c` carga primero esa fuente CJK y deja Tahoma como reserva latina.

### Segundo lote (motor de mapa de bits de la superposición, ya en el árbol)
- La superposición es un mapa de bits 5×7 escrito a mano (`text()`, `text_small()` y `wrapped()` en `native/hw_overlay.c`) y no puede dibujar chino. Solución: sin introducir un motor TrueType en tiempo de ejecución, el chino se rasteriza a **mapas de 16×16** dentro de `native/hw_text_cjk.h` (`tools/gen-hw-cjk.py` los genera recogiendo los caracteres realmente usados en las cadenas del código; hoy 432 glifos, unos 72 KB).
- Cambios del motor: `next_char()` acepta UTF-8 de 3 bytes; `text()` y `text_small()` buscan el glifo con `hw_cjk_find()` y dibujan 17 píxeles por carácter (el latino sigue en 6×scale / 9); `text_width()` acumula por píxeles (CJK 17, latino 6×scale) y el centrado y la alineación derecha se calculan con eso; `wrapped()` pasa de cortar por número de caracteres a cortar por ancho en píxeles, así el chino puede partirse entre cualquier par de caracteres.
- Columna de idioma: `LANGS` suma `LANG_ZH` (`lang=zh`), `lang_words/lang_names/lang_codes` y `map_labels` reciben la octava columna, y `strings[LANG_ZH]` cubre las **292** claves, una por una con la columna inglesa.
- La fuente es Noto Sans CJK SC Bold (SIL OFL 1.1) y sólo incluye los caracteres realmente usados; los datos van como arreglos C compilados con el código, sin dependencias nuevas en ejecución y sin entrar en el prefijo de Wine.

### Tercer lote (diálogos de Wine en el invitado + inglés suelto de la superposición)
- Los `MessageBox` del Wine invitado (ocho casos: programa de 32 bits que no puede abrirse en el escritorio, conflicto de direcciones de memoria, programa que necesita ejecutarse por separado, programa ya abierto, etcétera) sólo tenían siete textos ES/EN/PT/FR/DE/IT/TR. El parche de `tools/build-guest-hw.py` amplía a ocho la tabla de códigos de `ps4_ui_lang()` (agrega `zh`), cambia la macro `PS4_UI` de 7 a 8 parámetros y añade un texto chino simplificado a cada diálogo; cuando la superposición escribe `lang=zh` al elegir «简体中文» en `SYSTEM > LANGUAGE`, los diálogos del invitado pasan solos al chino. Sin idioma elegido o con configuración vieja se sigue usando el inglés.
- Inglés suelto de la superposición: la etiqueta de fila `PRESET` de la página de overrides de DLL pasa a «预设».
- Las lecturas del HUD de la superposición (estilo MangoHud) `GPU / CPU / VRAM / RAM / Frametime / min / max` siguen en inglés: el interlineado del HUD es de sólo 9 píxeles y los mapas chinos de 16×16 pisarían la línea siguiente; además son lecturas técnicas, no opciones, y quedan fuera por ese límite.
- Los programas de autodiagnóstico de desarrollo (`native/hardware_boot.c` y `native/pop_separate_window.h`, construidos aparte por `tools/build-hardware-boot.py` y `tools/build-pop-wine-child.py`, y que no se publican con la aplicación) siguen siendo pantallas de depuración con mapa de bits 5×7 en inglés y no entran en la localización.

## Qué se deja en inglés (fuera de la localización)
- Registros de depuración (`note(...)`, `trace_note(...)`, `summary`, `stderr`), rutas de include, nombres de claves de configuración, nombres de DLL, propiedades del registro, cadenas de consulta de URL, códigos de error y enumeraciones de estado, nombres de juegos, nombres nativos de idioma e identificadores de botones (L1/R1/OPTIONS/X/O, etcétera).
- Interfaces de programas de terceros incluidos (VLC, SeaMonkey, el cliente de Steam en sí, Solitario de ReactOS, las GUI propias de Wine como winecfg y regedit), cuyo código no está en este repositorio.
- Las pantallas de autodiagnóstico y las lecturas técnicas del HUD de la superposición (ver el tercer lote).

## Construcción
- El propietario dispara `product-release` (workflow_dispatch) desde la página de Actions del fork y construye desde esta rama sin fusionar en main.
- Las Actions del fork vienen desactivadas: `GET /repos/{owner}/{repo}/actions/workflows` devuelve una lista vacía, `workflow run` responde "could not find any workflows" y GitHub sólo ofrece el botón "I understand my workflows, go ahead and enable them" de la página de Actions; la REST API no tiene un interruptor equivalente (`actions/permissions` ya está en enabled=true y no alcanza).
- Forma de correr CI sin pulsar ese botón: empujar la rama a un repositorio **no fork** (la desactivación es sólo de los fork). Ojo: un `git push` que cree o actualice `.github/workflows/*` necesita el alcance `workflow`, y un token con sólo `repo` es rechazado ("refusing to allow an OAuth App to create or update workflow ... without workflow scope"); conviene crear el repositorio con una instantánea sin workflows y luego subir los archivos de workflow por una interfaz que sí tenga ese alcance.
- Los jobs `metadata` y `host` de `PR checks` no dependen del contexto de PR y también corren con `workflow_dispatch` (`Matrix scope`, `Steam` y `Platform matrix` sólo se ejecutan en PR), así que sirven para verificar rápido si un cambio rompe los scripts de construcción, la documentación o las pruebas de host; la construcción completa del producto es `product-release` y tarda horas.
- La primera construcción puede destapar problemas y se itera con el registro de CI; el aspecto del texto chino se revisa con capturas en la consola real.
