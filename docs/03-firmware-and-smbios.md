# 03 - Firmware and SMBIOS

This is the chapter with the most moving parts, because the same table lives in
several places at once.

## What SMBIOS is

At boot the firmware builds a table describing the machine: BIOS vendor and
version, system manufacturer/product/serial/UUID, baseboard, chassis, CPU, and one
entry per memory module. Each entry is a *structure*: a header (`type`, `length`)
followed by string references, terminated by a double NUL.

```text
Type 0   BIOS information      vendor, version, release date
Type 1   System information    manufacturer, product, serial, UUID (16 bytes)
Type 2   Baseboard             manufacturer, product, serial
Type 3   Chassis               manufacturer, version, serial
Type 4   Processor             socket, manufacturer, version, serial, part
Type 17  Memory device         locator, bank, manufacturer, serial, part
Type 127 End of table
```

Anything a checker reads as "BIOS identity" - through WMI, `GetSystemFirmwareTable`,
or the registry mirror - ultimately comes from this table.

## Why there is more than one copy

1. **The physical table** - what the firmware left in RAM. Windows reads it once.
2. **The kernel's cached copy** - the memory manager keeps the page that the
   consumer (WMI, the ACPI/RSMB provider) reads. Patching only the physical table
   changes nothing for a running system.
3. **The registry mirror** - `HKLM\HARDWARE\DESCRIPTION\System\BIOS` and
   `...\CentralProcessor\0`, written at boot for fast access.

That is why the driver has several scanners, each looking for a different copy:
physical memory ranges, the kernel image, and the big-pool list.

## How the product patches it

`driver/smbios.c`:

1. Validates a candidate table (structure walk, length checks, end marker) so it
   never writes into something that merely looks like a table.
2. Replaces the requested strings and the UUID in place. A shorter replacement is
   NUL-padded to the original length, so no structure shifts and the checksums
   stay valid for 2.x tables.
3. Re-scans after writing to confirm the change landed.

The application side (`app/bios.c`) owns the policy: which fields to change,
which replacement to use, and the journal entries for restore.

## The UUID

The system UUID (Type 1, offset 0x08) is the strongest single value in the table.
The replacement is a version-4 GUID: version nibble `4`, variant bits `10`. A
random 128-bit number is a giveaway; a v4 GUID matches what firmware produces.

## The registry mirror

After the firmware write, `app/main.c` mirrors the same strings into
`HKLM\HARDWARE\DESCRIPTION\System\BIOS` so that a checker reading the registry and
a checker reading the table see the same machine.

## The limits

- Secure Boot, TPM and the ACPI tables themselves are separate surfaces and are
  not modified.
- The physical table is RAM; a reboot rebuilds it from firmware. That is why the
  product should be applied after boot, and why restore is exact rather than
  persistent.

Next: [network identity](04-network-identity.md).
