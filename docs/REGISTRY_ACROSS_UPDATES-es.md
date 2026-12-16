# El registro de los programas instalados entre actualizaciones

[English](REGISTRY_ACROSS_UPDATES.md) | [Español](REGISTRY_ACROSS_UPDATES-es.md)

Estado: una corrección en el instalador del lanzador y en el cargador por FTP, con una prueba en el host, 2026-12-07. Aún no confirmado en la consola.

## El síntoma

Los programas instalados con **Install...** de Agregar o quitar programas (SeaMonkey, VLC, Soul Reaver) desaparecían de Agregar o quitar programas después de instalar el siguiente paquete de OrbisDesk. Sus archivos seguían ahí.

## La causa

Agregar o quitar programas muestra las claves `Uninstall` de `system.reg` (HKLM). Las claves propias de un juego también están en el registro: `system.reg` para HKLM y `user.reg` para HKCU.

- El instalador del lanzador (`native/hw_install.h`) copiaba `system.reg` como cualquier otro archivo del paquete. En 05.28 (`run-0049.log`), el `system.reg` de la consola pasó a ser la copia de la build (3.395.003 bytes) y reemplazó al de la consola (3.302.307).
- `user.reg` se combinaba, pero solo se conservaban las claves propias de la consola (los ajustes por programa de winecfg, el tema y el fondo de escritorio). Todo lo demás venía de la build: en 05.28 la copia de la consola pasó de 29.547 a 21.584 bytes.
- El cargador por FTP (`tools/upload-hardware.py`) hacía lo mismo.

Así, en cada actualización se perdían todas las claves que el instalador de un programa había escrito en la consola.

## La corrección

Los dos archivos parten ahora de la copia de la build y después añaden las claves creadas en la consola. Una clave creada en la consola es una que está en la copia de la consola, no está en la de la build y tampoco la incluía la última build instalada.

- **Las claves de la build tienen prioridad.** Una clave que incluye la build viene de la build, con sus valores. Las claves propias de la consola en `user.reg` siguen siendo las de la consola, como antes.
- **Una clave que una build deja de incluir desaparece.** Las claves que incluía cada build instalada quedan anotadas en `/data/orbisdesk/registry-shipped-system.txt` y `registry-shipped-user.txt`. En la siguiente actualización, una clave de la consola que está en esa lista es de la build anterior, no del usuario, y se omite.
- **Primera actualización con este cambio:** todavía no hay registro. Para `system.reg`, el `system.reg.build` de la última build (el mismo archivo que su `system.reg`, leído antes de que la actualización lo reemplace) ocupa su lugar. Para `user.reg`, se conserva toda clave de la consola que la build no tenga.
- Las claves se comparan enteras (un bloque `[clave]`). Un valor que un programa añadió a una clave que la build también incluye no se conserva.
- Si el registro no se puede escribir, se anota en el log y la actualización continúa.

El lanzador anota `PWINSTALL system_reg source=merged console_made=<n> previous=<record|system.reg.build|none>` y `PWINSTALL user_reg ... console_made=<n>`.

Los programas instalados antes de este cambio perdieron sus claves en la actualización que lo instaló o antes. Sus instaladores tienen que ejecutarse otra vez una vez.

`tests/test_registry_keep_host.py` comprueba las dos combinaciones contra un paquete y una consola simulados, con ASan y UBSan.
