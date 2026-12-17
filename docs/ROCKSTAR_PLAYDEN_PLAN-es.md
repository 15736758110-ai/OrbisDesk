# Compatibilidad con Rockstar siguiendo Playden

[English](ROCKSTAR_PLAYDEN_PLAN.md) | [Español](ROCKSTAR_PLAYDEN_PLAN-es.md)

**Estado:** plan de implementación. El issue [#355](https://github.com/jl-casella/OrbisDesk/issues/355) delimitó el enfoque de Playden; este plan registra la decisión de investigar ese enfoque, empezando por GTA IV. Esto difiere del texto actual del issue [#253](https://github.com/jl-casella/OrbisDesk/issues/253), que exige el launcher oficial de Rockstar y dice «no launcher bypass». El sustituto de Playden reemplaza el launcher real. Ese conflicto requiere una decisión explícita del producto: antes de implementar, el responsable del proyecto debe decidir si un sustituto al estilo Playden, con comprobación de propiedad de Steam y autenticación de la cuenta de Rockstar, cumple el requisito, o si #253 exige el launcher real de Rockstar. Hasta entonces, esto es solo investigación y planificación; no autoriza eludir la propiedad de Steam ni afirmar que se ofrece compatibilidad con el launcher oficial.

## Paso 0: revisar los términos del paquete

Antes de escribir código de implementación, descargar o redistribuir el paquete cerrado de Playden, revisar y documentar su licencia, procedencia, usos permitidos y términos de redistribución. El plan depende de binarios de terceros servidos por Playden; si sus términos no permiten el uso y la distribución previstos, detenerse y elegir otro enfoque. Fijar los hashes exactos del archivo y del árbol extraído solo después de establecer la fuente permitida y sus términos. No incluir el paquete en un repositorio de código fuente ni en una versión antes de completar esa revisión.

## Primer objetivo

Empezar con la copia de Steam original de **Grand Theft Auto IV: The Complete Edition** (aplicación de Steam 12210). Mantener las comprobaciones de propiedad de Steam en el flujo. La autenticación de Rockstar y la transferencia permitida al juego siguen sujetas a la decisión de producto indicada arriba. No afirmar compatibilidad con GTA V, Max Payne 3 ni Red Dead Redemption 2 hasta validar cada uno por separado; GTA V Enhanced y RDR2 también dependen de D3D12, que no está demostrado en OrbisDesk.

En GTA IV, Steam normalmente abre `PlayGTAIV.exe`. Playden inicia `GTAIV/GTAIV.exe` con los argumentos del launcher y ejecuta su proceso auxiliar junto al juego. La opción de ejecutable de OrbisDesk puede elegir el ejecutable directo y sus argumentos, pero no proporciona el proceso auxiliar ni el estado de Social Club.

## Flujo de Playden que se debe investigar

1. **Volver a medir el comportamiento base del juego.** El bloqueo EMFILE de aproximadamente 658 descriptores corresponde a la ejecución 0034 de GTA IV, de la época de 04.60 ([GUEST_COMPATIBILITY.md](GUEST_COMPATIBILITY-es.md#investigacion-posterior-a-la-prueba-0461)). Los trabajos posteriores, incluida la investigación `diag/gta-iv-perf` del 6 de diciembre, podrían haber permitido avanzar más. Reproducir con el candidato actual y registrar la primera operación que falla, el conteo de descriptores y si el juego llega al menú. No usar el conteo antiguo como barrera ni atribuir un fallo nuevo a la transferencia del launcher antes de medirlo.
2. **Preparar un paquete autorizado y fijado.** Si el Paso 0 aprueba su uso, obtener el paquete de la versión correspondiente y verificar los hashes del archivo y del árbol extraído antes de prepararlo. Mantener los archivos y las versiones fijadas fuera del directorio del juego. Nunca ejecutar contenido sin verificar.
3. **Extraer el instalador de Social Club del juego.** Leer su archivo 7z autoextraíble con LZMA, BCJ2 y el filtro x86 BCJ. Conservar entre actualizaciones del juego la versión de Social Club requerida por el título instalado.
4. **Resolver la identidad y transferencia del proceso auxiliar.** OrbisDesk suele ejecutar los invitados de Windows dentro del proceso de título de explorer. Un proceso auxiliar al estilo Playden debe tener una identidad de proceso de Windows distinta, compartir el Wine server del título y aparecer ante el juego como su launcher/proceso padre. Este es el riesgo de ingeniería central; no basta con crear otro proceso. Playden usó cambios de Wine 1011–1013 y 1022–1023 para el comportamiento del segundo proceso con servidor compartido y las consultas de identidad de procesos y módulos (enumerados en #355). OrbisDesk ya tiene una ruta de Wine para procesos separados ([POP_SEPARATE_PROCESS.md](POP_SEPARATE_PROCESS-es.md)); investigar si los handles de procesos hijos y la ruta de transferencia al título pueden alojar el proceso auxiliar, y luego identificar la virtualización de API de Wine necesaria para el PID padre, la enumeración de procesos y las rutas de módulos. No asumir que la ruta existente ya ofrece la semántica de Playden. El juego debe permanecer en el proceso de título salvo que se demuestre por separado que un proceso hijo puede renderizar.
5. **Preparar el estado del título al iniciar.** Aplicar los archivos del manifiesto, valores del registro, archivo ini y argumentos de línea de comandos solo para ese título. Mantener la configuración explícita, reversible y aislada de otros juegos.
6. **Definir el inicio de sesión y el significado de la transferencia.** Playden usa una página de teléfono y un flujo de tokens; definir el almacenamiento de credenciales, la autenticación, la renovación y el tratamiento de errores. El plan no debe describir el resultado como «inicio de sesión legítimo de Rockstar» mientras se reemplace el launcher real. Primero resolver la decisión de producto indicada arriba y luego documentar exactamente qué comprobaciones de propiedad de Steam y autenticación de Rockstar se ejecutan. El juego en línea queda fuera del alcance inicial, salvo aprobación y validación por separado.

## Restricciones y evidencia de OrbisDesk

- La ruta de proceso separado existe, pero tiene límites. En [POP_SEPARATE_PROCESS.md](POP_SEPARATE_PROCESS-es.md#direct3d-en-el-proceso-separado), la prueba física D.4a registra un intento de cargar `libSceGnmDriver.sprx` desde un proceso separado que termina en un error fatal del kernel; la arquitectura documentada mantiene la GPU y VideoOut en el título. Por eso, el plan supone que el proceso auxiliar no renderiza y que el juego permanece en el proceso del título. Es una hipótesis de diseño que hay que validar con el paquete, no una propiedad demostrada de todas sus versiones.
- La rama `dev` no tiene preparación del paquete Rockstar, extracción de Social Club, flujo de cuenta ni integración de identidad auxiliar por título. Los reemplazos de ejecutable y los manejadores de URL de Steam solo resuelven el inicio.
- Mantener en alcance las comprobaciones de integridad del paquete, compatibilidad de versiones, cancelación y limpieza. Un runtime preparado parcialmente no debe usarse en el siguiente inicio.
- El paquete de publisher es software cerrado de terceros. No debe presentarse como código de OrbisDesk compilado desde el código fuente. La revisión de licencia y redistribución es un requisito previo (Paso 0), no una tarea previa al lanzamiento.

## Criterios de aceptación del primer título

- Se revisaron los términos de licencia y redistribución del paquete y permiten el uso previsto; se registraron su procedencia y sus hashes.
- Se midió un comportamiento base actual de GTA IV, separado de la transferencia del launcher.
- Se extrajeron los componentes de Social Club del instalador del juego y se conserva la versión necesaria al actualizar el juego.
- El proceso auxiliar tiene una identidad distinta, el juego lo reconoce como su launcher y se limpia al terminar el título.
- El ejecutable original de GTA IV recibe los argumentos previstos y llega al menú.
- Se aprobaron y documentaron exactamente las comprobaciones de propiedad de Steam y autenticación de Rockstar; no se afirma que se ejecute el launcher real si lo reemplaza el sustituto.
- Ningún otro juego recibe valores de registro, DLL, identidad auxiliar ni argumentos de inicio de Rockstar.

## Títulos posteriores

Después de aceptar GTA IV, añadir un manifiesto por separado y validación en hardware para GTA V Legacy y Max Payne 3. Considerar GTA V Enhanced y RDR2 bloqueados hasta validar D3D12. Mantener el audio, los argumentos de inicio, la extracción del instalador y los errores de cuenta específicos de cada título en datos por título siempre que sea posible, en vez de añadir comportamiento global.

## Referencias de implementación de Playden

El plan sigue el runtime de publisher de Playden en `src/runtime/publisher_{manifest,pack,runtime,stage}.cpp`, su código de cuenta y renovación de publisher, y la implementación del helper de Rockstar. Entre los commits relevantes de Playden están `1939686b` (flujo del helper y paquete de publisher), `db4bec42` (extracción x86 BCJ) y `b6fc7ca6` (conservar Social Club de un título al actualizarlo). OrbisDesk debe adaptar esas interfaces a su host nativo de Steam/Big Picture, no copiar sin más la interfaz homebrew de Playden.
