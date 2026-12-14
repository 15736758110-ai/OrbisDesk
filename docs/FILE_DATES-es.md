# Fechas de archivo anteriores a 1980

[English](FILE_DATES.md) | [Español](FILE_DATES-es.md)

Estado: diagnóstico a partir de los registros de la consola y de Oblivion.exe, una corrección en las fechas de archivo de Wine y una prueba en el host, 2026-12-06. Confirmado en la consola en 05.28 (run-0049): Oblivion carga.

## El síntoma

En 05.26, Oblivion arrancaba desde Big Picture y se cerraba aproximadamente medio segundo después, en cada intento (`run-0040.log`, `run-0042.log`):

```
PWGUEST unhandled exception c000000d at 009920F3 on thread 0084: the guest ends
```

El usuario vio que otros juegos hacían lo mismo: cargan y luego se cierran.

## La causa

1. La consola no siempre tiene el reloj en hora. Los archivos escritos en ese momento quedan con fechas cercanas a 1970-01-01 00:00 UTC. Todos los archivos que el usuario copió a `Z:\orbisdesk\import` tenían fechas entre las 00:18 y la 01:06 UTC del 1970-01-01 (`MDTM` por FTP).
2. La zona horaria de la consola es UTC-8 (`W303 time_zone east_s=-28800`), así que en hora local esas fechas son del 31 de diciembre de 1969.
3. Cuando `_stat` o `_findfirst` del runtime de C de Microsoft lee un archivo, convierte la fecha local del archivo a un `time_t` (`__loctotime64_t`). Esa conversión rechaza un año anterior a 1970 (o posterior a 3000). Pone `errno` en `EINVAL` y llama al manejador de parámetros no válidos. Sin un manejador instalado, el programa termina con `STATUS_INVALID_PARAMETER` (`c000000d`).
4. `0x9920F3` en Oblivion.exe es esa comprobación: resta 1900 al año, compara el resultado con 70 y 1100, y llama al manejador de parámetros no válidos (`0x984D3A`).

Cualquier programa compilado con ese runtime de C termina igual en el primer archivo que mira con `_stat`.

## La corrección

En `get_file_times` de Wine (`dlls/ntdll/unix/file.c`, revisado en `tools/prepare-wine-boot.py`), los programas ven una fecha anterior a 1980-01-01 UTC como 1980-01-02 00:00 UTC más sus propios segundos desde 1970. Esto cubre las fechas de modificación, cambio, acceso y creación.

- 1980-01-02 UTC sigue siendo 1980 en todas las zonas horarias, así que la comprobación del año del runtime de C se cumple. También cumple el mínimo de 1980 de FAT y de `FileTimeToDosDateTime`.
- Las fechas conservan su orden. Oblivion y Fallout ordenan sus plugins por fecha, así que el orden de carga no cambia.
- Las fechas desde 1980 no cambian. Los archivos no se tocan: solo cambian las fechas que leen los programas. Una fecha que un programa establece se escribe tal cual.

`tests/test_file_dates_host.py` comprueba la conversión en todas las zonas horarias de UTC-12 a UTC+14.
