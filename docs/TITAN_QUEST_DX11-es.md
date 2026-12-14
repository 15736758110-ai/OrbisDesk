# Investigación del inicio de Titan Quest con DX11

[English](TITAN_QUEST_DX11.md) | [Español](TITAN_QUEST_DX11-es.md)

## Hallazgo anterior

En la ejecución 0227 en la consola, OrbisDesk seleccionó `TQ.exe` con `/dx11` y el valor de registro `OrbisRunsAlone`. El registro mostró que Wine cargó `C:\windows\system32\dxgi.dll` como `builtin`. DXVK informó `Adapter is not a DXVK adapter` y luego falló al crear la cadena de presentación de D3D11. Fue una incompatibilidad entre las implementaciones de DXGI; la opción de inicio sí solicitó DX11.

El entorno de inicio del escritorio aplica `WINEDLLOVERRIDES=opengl32=n,b;dxgi=b` para que las aplicaciones que usan OpenGL de Mesa no carguen accidentalmente DXGI de DXVK en Zink. Ejecutar el juego solo no elimina esa variable heredada.

## Ejecución DX11 reciente

La ejecución 0259 fue un inicio nuevo después del reinicio, con la carpeta `Videos` renombrada a `Videos_old`. La versión 05.12 Alpha-4 seleccionó `TQ.exe` con `/dx11`; el registro confirma `WINEDLLOVERRIDES=opengl32=n,b;dxgi=n`, carga `dxgi.dll` y `d3d11.dll` nativos e informa DXVK 2.7.1. El juego sigue mostrando una pantalla negra. `Videos` no existe en esta ejecución, así que el cambio de los vídeos de introducción no resolvió el fallo.

El registro muestra que RADV completa los envíos mientras el juego deja de presentar fotogramas útiles. No parece que un envío de GPU se haya quedado esperando para siempre. La siguiente causa concreta es cómo DXVK trata el descriptor inicial de pantalla completa de TQ: el commit upstream `67dba691` identifica Titan Quest Anniversary Edition y cambia a una cadena de presentación en ventana cuando los valores de orden de exploración o escalado no son válidos.

## Implementación candidata y validación inicial (estado histórico)

El candidato conserva los binarios DXVK 2.7.1 fijados y recompila únicamente `dxgi.dll` de 32 bits desde el código fuente fijado `c3dd74be6baec53786d4e064a572185b70347a17` con el cambio upstream `67dba691`. El conjunto DXVK de 64 bits y los demás DLL de 32 bits no cambian. El parche se aplica al código fuente fijado y la receta integra el módulo recompilado en el flujo normal del producto.

## Resultado en consola con 05.22

La prueba posterior de OrbisDesk 05.22 reemplaza la validación pendiente anterior. En la ejecución fallida 0023, Wine cargó `libMangoHud.dll` de 32 bits, advirtió que faltaba `vkNegotiateLoaderLayerInterfaceVersion` y registró la entrada de MangoHud `PWHUD i386 vkCreateInstance`. DXVK entró en la inicialización de la instancia Vulkan, pero nunca registró que terminara.

La versión 05.22 añadió `DISABLE_MANGOHUD=1` solo para `TQ.exe`; MangoHud siguió habilitado globalmente para los demás programas. En la ejecución 0024 desapareció el registro del hook de MangoHud; DXVK terminó de inicializar la instancia Vulkan y enumeró un adaptador. Titan Quest llegó al menú principal de Immortal Throne y luego siguió ejecutándose unos 15 minutos, con aproximadamente 25.900 fotogramas a unos 30 FPS. El usuario confirmó que el juego funciona.

Esto ubica el bloqueo de inicio en la interacción de la capa Vulkan MangoHud de 32 bits con DXVK durante el inicio DX11 de TQ. Aún no se conoce el defecto exacto dentro de MangoHud. La desactivación exclusiva para TQ es la solución temporal probada. La alternativa de DXVK para pantalla completa (`67dba691`) queda en el `dxgi.dll` de 32 bits recompilado. Las trazas de llamadas y los marcadores `dxvk-info.txt` y `dxginative.txt` fueron diagnósticos de estas ejecuciones y no forman parte del cambio que se integra. Después de la prueba se eliminó de la consola `/data/orbisdesk/launch.txt`, que iniciaba TQ automáticamente.

## Ejecutar Titan Quest en DX11

Titan Quest necesita el `dxgi.dll` de DXVK; si no, un programa que se ejecuta solo recibe el integrado de Wine (`dxgi=b`). El prefijo trae la configuración que winecfg escribiría para `TQ.exe`: modo de ejecución **Exclusivo** y un reemplazo de `dxgi` en Bibliotecas como nativo y luego integrado, igual que MDK (PR 147). Se puede cambiar en winecfg. Una instalación existente conserva su propia configuración de `TQ.exe` si ya la tiene. MangoHud nunca se muestra para `TQ.exe`: está en la misma lista que SeaMonkey y MDK, que compara el nombre sin distinguir mayúsculas, tanto para un invitado como para un programa que se ejecuta solo.
