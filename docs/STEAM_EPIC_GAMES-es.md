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
