# File dates before 1980

[English](FILE_DATES.md) | [Español](FILE_DATES-es.md)

Status: diagnosis from the console's logs and Oblivion.exe, a fix in Wine's file times and a host test, 2026-12-06. Confirmed on the console in 05.28 (run-0049): Oblivion loads.

## The symptom

On 05.26, Oblivion started from Big Picture and closed about half a second later, on every try (`run-0040.log`, `run-0042.log`):

```
PWGUEST unhandled exception c000000d at 009920F3 on thread 0084: the guest ends
```

The user saw other games do the same: they load, then close.

## The cause

1. The console does not always have its clock set. Files written then are dated near 1970-01-01 00:00 UTC. Every file the user copied into `Z:\orbisdesk\import` was dated between 00:18 and 01:06 UTC on 1970-01-01 (FTP `MDTM`).
2. The console's time zone is UTC-8 (`W303 time_zone east_s=-28800`), so in local time those dates are December 31, 1969.
3. When `_stat` or `_findfirst` in Microsoft's C runtime reads a file, it converts the file's local date to a `time_t` (`__loctotime64_t`). That conversion refuses a year before 1970 (or after 3000). It sets `errno` to `EINVAL` and calls the invalid parameter handler. With no handler installed, the program ends with `STATUS_INVALID_PARAMETER` (`c000000d`).
4. `0x9920F3` in Oblivion.exe is that check: it subtracts 1900 from the year, compares the result with 70 and 1100, and calls the invalid parameter handler (`0x984D3A`).

Any program built with that C runtime ends the same way on the first file it looks at with `_stat`.

## The fix

In Wine's `get_file_times` (`dlls/ntdll/unix/file.c`, revised in `tools/prepare-wine-boot.py`), programs see a date before 1980-01-01 UTC as 1980-01-02 00:00 UTC plus its own seconds since 1970. This covers the modified, changed, accessed and created dates.

- 1980-01-02 UTC is still 1980 in every time zone, so the C runtime's year check passes. It also meets FAT's and `FileTimeToDosDateTime`'s 1980 minimum.
- The dates stay in order. Oblivion and Fallout order their plugins by date, so the load order stays the same.
- Dates from 1980 on are not changed. Files are not touched: only the dates programs read are changed. A date a program sets is written as given.

`tests/test_file_dates_host.py` checks the mapping in every time zone from UTC-12 to UTC+14.
