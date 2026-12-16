# Actualizaciones de OrbisDesk

[English](RELEASE_UPDATES.md) | [Español](RELEASE_UPDATES-es.md)

## Diseño

El cliente de Steam Big Picture integrado empieza a comprobar si hay una versión nueva de OrbisDesk en segundo plano
durante el inicio, cuando la red y el paquete de certificados ya están listos. La comprobación no bloquea el inicio ni
la carga de la biblioteca. Si encuentra una versión nueva, aparece un pequeño aviso en la barra superior que
indica dónde encontrarla en Settings. Settings también incluye una fila **OrbisDesk updates** para comprobar
manualmente y descargar la actualización.

Solo se consideran publicaciones de OrbisDesk ya publicadas: se ignoran los borradores, los artefactos de CI y las
versiones con otras etiquetas. El flujo actual etiqueta las versiones beta publicadas como preliminares, así que esas
publicaciones sí son válidas. La versión más reciente debe tener la etiqueta `orbisdesk-NN.NN-<12-hex-SHA>` y un
archivo `OrbisDesk.pkg` con el resumen SHA-256 publicado.

El usuario confirma la descarga. Se guarda como
`/data/pkg/OrbisDesk-NN.NN-<12-hex-SHA>.pkg.part` durante la transferencia y solo pasa a `.pkg` después de verificar
el tamaño, los rangos y SHA-256. Las descargas interrumpidas se reanudan desde el archivo parcial. La aplicación no
instala el PKG; el usuario lo instala desde Package Installer de GoldHEN. Las URL y redirecciones se limitan a los
hosts de archivos de GitHub Releases.

## Estado actual del canal de versiones

Al implementar esta función, el flujo de publicación marcaba las versiones de OrbisDesk como preliminares. El
actualizador lee la lista de publicaciones en lugar del endpoint `releases/latest`, que solo incluye versiones
estables, así que puede ofrecer el paquete beta publicado y sigue ignorando los borradores.

Esta primera implementación comprueba al iniciar el cliente Steam Big Picture integrado. No comprueba al iniciar solo
el escritorio de Windows, no se ejecuta de forma programada ni instala actualizaciones automáticamente.
