# Perfiles de identidad de CPU por juego

[English](CPU-IDENTITY-PROFILES.md) | [Español](CPU-IDENTITY-PROFILES-es.md)

La opción **Sistema → CPU del juego** del overlay L3+R3 selecciona una identidad CPUID para el ejecutable actual de 32 bits. La elección se guarda por ejecutable en `C:\orbis\overlay.ini` y se aplica la próxima vez que se inicie ese ejecutable. **Auto** informa la identidad del host.

Los perfiles se leen de `C:\orbis\cpu-profiles.txt`. Añada una fila por perfil con este formato:

```text
id|etiqueta|fabricante|firma|marca
```

- `id`: letras, dígitos, `_` o `-`; se usa en `overlay.ini`.
- `etiqueta`: hasta 24 caracteres imprimibles; aparece como valor seleccionado.
- `fabricante`: exactamente 12 caracteres imprimibles, por ejemplo `AuthenticAMD` o `GenuineIntel`.
- `firma`: 8 dígitos hexadecimales para CPUID hoja 1 EAX.
- `marca`: hasta 47 caracteres imprimibles para las hojas CPUID de marca `0x80000002` a `0x80000004`.

Los perfiles incluidos son AMD Athlon XP 3200+, Athlon 64 3200+ y Athlon 64 X2 4200+. El perfil cambia el fabricante, la firma del procesador y la cadena de marca. Los bits de funciones CPUID siguen siendo los que admite el host y filtra el traductor; por tanto, esto presenta una identidad de compatibilidad, no emula el conjunto de instrucciones ni el rendimiento de una CPU antigua.

Ambos backends de CPU usan la identidad seleccionada. El traductor la aplica en su emulación CPUID después de la máscara existente de funciones no admitidas. WoW64 nativo, al cargar cada imagen PE32, sigue su código desde el punto de entrada, las exportaciones y las callbacks TLS (y, con una comprobación extra, desde punteros a funciones guardados en sus secciones de datos), y reemplaza en memoria cada instrucción CPUID que alcanza por una trampa del mismo tamaño; el manejador de señales devuelve el resultado CPUID seleccionado. Nunca barre bytes: un `0F A2` que forme parte de datos (tablas de saltos, constantes) no se toca. Un CPUID que no se alcanza así ve la CPU real. No se modifican en disco los archivos del juego. El selector solo está disponible para programas de 32 bits.

Hay una sola identidad a la vez: la elige cada EXE de 32 bits al iniciarse, también uno en **Auto**, que vuelve a la CPU real. Si dos juegos de 32 bits corren a la vez en el escritorio, rige la del último que arrancó (los juegos suelen leer la CPU solo al iniciar). Un juego que verifica su propio código (algunos DRM de la época, como SecuROM o SafeDisc) puede notar el byte cambiado con WoW64 nativo; para ese juego, use **Auto** o el traductor.
