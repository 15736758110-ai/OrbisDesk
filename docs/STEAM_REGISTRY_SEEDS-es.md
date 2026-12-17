# Semillas de registro por título

[English](STEAM_REGISTRY_SEEDS.md) | [Español](STEAM_REGISTRY_SEEDS-es.md)

Los juegos instalados desde Steam y los importados comparten el prefijo de Wine de OrbisDesk. Algunos juegos
necesitan valores de registro específicos del título para completar su primer inicio. Coloque una semilla opcional
en la carpeta del juego:

```text
<carpeta de instalación del juego>/registry.seed
```

Para una instalación de Steam, cree el archivo antes de iniciar la instalación. El instalador conserva este archivo
auxiliar y lo prepara para el primer inicio de ese título. Para un juego importado, coloque el archivo junto al
ejecutable seleccionado; OrbisDesk lo prepara al pulsar Jugar. Por ejemplo, un juego en
`D:\orbisdesk\Import\Sierra\Half-Life` usa
`D:\orbisdesk\Import\Sierra\Half-Life\registry.seed`. Mantenga este archivo visible para las herramientas de
transferencia.

Una instalación de Steam sin semilla propia escribe una a partir de la sección "Registry" del `installscript.vdf` del
juego, los valores que Steam escribe al instalarlo: las claves de `HKEY_LOCAL_MACHINE` van a `HKLM32` (Steam es un
programa de 32 bits), las de `HKEY_CURRENT_USER` a `HKCU`, y `%INSTALLDIR%` pasa a ser la carpeta del juego como la ve
Windows. Se escriben valores `string` y `dword`; un valor con otro token `%...%` queda afuera. El `Installed Path` de
Skyrim Special Edition entra así. Esa semilla queda preparada (`pending`) como una puesta a mano.

Una instalación de GOG escribe su propia semilla ([GOG](STEAM_GOG-es.md)): la clave de GOG Galaxy para el juego,
`HKLM\Software\GOG.com\Games\<ID de producto>` (`path`, `gameID`, `productID`, `gameName`, `buildId`, `langCode` y,
de la tarea de juego, `exe`, `exeFile`, `workingDir`, `launchCommand`, `launchParam`), luego valores predeterminados
incorporados para un título que los necesita (The Witcher: Enhanced Edition) y luego los valores `setRegistry` de los
scripts de instalación del juego, cuya raíz puede escribirse `HKEY_LOCAL_MACHINE`/`HKLM` o `HKEY_CURRENT_USER`/`HKCU`.
Los valores de máquina van a `HKLM32` y a `HKLM`, los de usuario a `HKCU`; solo se escriben valores `string` y
`dword`. La semilla queda preparada después de la instalación y de cada actualización. Cuando se escribe otra vez, se
genera de nuevo y conserva solo los valores que OrbisDesk no genera (los que están bajo su nota "Kept from the previous
seed", o una semilla entera escrita a mano), y Jugar la reconstruye para un juego instalado por un OrbisDesk anterior.

## Formato

La semilla es texto UTF-8. Cada sección selecciona una rama y una clave del registro. Cada línea siguiente escribe un
valor de cadena o DWORD. Se ignoran las líneas vacías y las que comienzan con `;` o `#`.

```ini
[HKCU\Software\Valve\Half-Life\Settings]
"Key"=string:"replace locally with your own CD key"

[HKLM32\Software\Example\Game]
"Example number"=dword:42

[HKLM32\Software\Bethesda Softworks\Fallout3]
"Installed Path"=string:"D:\\orbisdesk\\Import\\Fallout 3\\"
```

La sección de Half-Life y el nombre del valor coinciden con el prefijo de Wine actual. El valor es solo un marcador de
posición; no publique ni comparta una clave real.

Se admiten las secciones `HKCU`, `HKLM`, `HKCU32` y `HKLM32`. Las ramas sin sufijo usan la vista de registro de 64 bits;
el sufijo `32` selecciona la vista de 32 bits (la que los editores de registro de Windows de 64 bits muestran como
`WOW6432Node`). Las cadenas van entre comillas; los escapes permitidos son `\\`, `\"`,
`\n`, `\r` y `\t`. Los DWORD pueden ser decimales o hexadecimales (`dword:0x2a`). El archivo completo se analiza antes
de escribir valores; la sintaxis no admitida y los archivos mal formados se rechazan con el número de línea. El
importador solo crea claves y establece valores; no elimina datos ni ejecuta comandos.

## Cuándo se aplica

- Una instalación nueva queda en estado `pending` solo si el archivo de semilla existe en la carpeta de instalación.
  Una instalación sin semilla queda registrada como `none`.
- Una actualización conserva el estado existente. Nunca vuelve a aplicar una semilla que ya se aplicó.
- Las instalaciones registradas antes de esta función se consideran `legacy` y no se modifican automáticamente.
- En el primer inicio de un título preparado, `steam-open.exe` aplica los valores mediante la API de registro Win32 de
  Wine, guarda las ramas afectadas y registra `applied <id>`. Los inicios siguientes igual pasan la semilla aplicada a
  `steam-open.exe`, que vuelve a escribir solo los valores que el registro ya no tiene
  (`PWSTEAM registry_seed restored values=…`) y deja los que siguen ahí como los cambió el juego.
- El id identifica el prefijo de Wine que recibió la semilla: un valor al azar que `steam-open.exe` guarda en
  `/data/wine-prefix/orbisdesk-registry-seed.id`. La carpeta de un juego queda en su disco cuando OrbisDesk se instala
  de nuevo borrando sus datos, pero su registro no; el prefijo nuevo tiene otro id (o ninguno todavía), así que la
  semilla se vuelve a aplicar en el siguiente inicio de ese título. Una actualización de OrbisDesk conserva el prefijo,
  su registro y su id.
- Al pulsar Jugar por primera vez en un juego importado, OrbisDesk escribe el mismo plan de inicio que usa para los
  juegos instalados desde Steam y lo enruta por `steam-open.exe`; el ejecutable importado se inicia después de aplicar
  la semilla. El estado mutable se guarda junto a la semilla, así que la carpeta de origen debe permitir escritura en
  el primer inicio.
- Un tile del Home de PS4 aplica la semilla igual que Jugar. El tile de un título de Steam pasa por `steam-open.exe`
  mientras su plan de inicio lleve la semilla; el de un juego importado ya pasa por ahí, y `steam-open.exe` encuentra
  el `registry.seed` de la carpeta del juego con la misma regla. Los accesos directos del escritorio y del menú Inicio
  también pasan por ahí mientras la semilla esté armada.
- Un error de análisis o escritura bloquea ese inicio y registra `failed`. Mientras el archivo de semilla esté,
  cada Jugar lo vuelve a leer, tanto en instalaciones de Steam como en juegos importados, así que basta con corregir
  el archivo para reintentar. Los registros incluyen la línea o el índice
  del valor que falló y el error de Windows, nunca el contenido de los valores.
- La desinstalación elimina la semilla y su estado junto con la carpeta del juego. Una instalación limpia posterior
  puede volver a aplicar la semilla.

Esto registra el estado por título, pero no aísla el registro. Los títulos siguen compartiendo un prefijo, por lo que
una semilla puede afectar a otro título si ambos usan la misma clave. Trate las semillas como datos privados: pueden
contener claves de CD u otros datos específicos de la cuenta. No publique valores reales en el repositorio, capturas
de pantalla ni informes de diagnóstico.

Para Half-Life GOTY, use la entrada exacta del registro de una instalación conocida de Windows o de un prefijo válido;
no adivine el nombre de la clave ni su valor. Valide con una instalación limpia y la semilla, vuelva a iniciar el juego
y aplique una actualización. La solicitud de la clave de CD no debe regresar y la actualización no debe restaurar un
valor antiguo sobre un cambio posterior del usuario.
