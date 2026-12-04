# Architecture

A tour of how the pieces fit together. Read alongside
[docs/01 - The driver and the mapper](docs/01-driver-and-mapper.md).

## The three binaries

```
mapper/     loader: starts shield.sys, disables DSE for one NtLoadDriver, loads our driver
driver/     kernel driver: filters disk and NIC replies, patches SMBIOS
app/        product: GUI, CLI, capture/apply/verify/restore, journals
```

The application embeds the driver as an RCDATA resource, so `FeloniousSpoofer.exe`
is the only file the user needs.

## Control flow

```
GUI  ->  same executable, hidden CLI  ->  engine
                                        |-> user-mode vectors (registry)
                                        |-> driver IOCTL  ->  filters / patches
                                        |-> SYSTEM task   ->  SAM hive
```

The GUI does not reimplement anything: it builds an argument list and runs the
engine in a child process, then streams the output into the log pane. One engine,
two front ends.

## The driver's shape

```text
DriverEntry        creates the control device, stores the shared key
RsDispatch         routes: control device first, then filter devices
  RsHandleSerial   disk filter: serial, model, revision
  RsHandleNic      NIC filter: current and permanent MAC
  RsHandleSmbios   SMBIOS: physical, kernel image and pool copies
  RsHandleGpu      display: adapter description diagnostics
  RsHandleFirmware RSMB provider hook
RsDetachAll        releases every filter and hook on disable
```

Filter devices are only valid while their attach reference is held; a rundown
reference protects every dispatch so teardown is safe while a request is in
flight.

## State

The engine keeps three kinds of state:

1. **Journals** in `%ProgramData%\FeloniousSpoofer`, one per vector, with a magic
   value, version, length and checksum.
2. **Driver state** - the shared key and the per-device filters, all in kernel
   memory and all discarded on disable or reboot.
3. **Nothing else.** No services, no scheduled entries except the short-lived
   machine SID worker, and no boot configuration changes.

## Failure model

- A vector that cannot be captured is skipped, not guessed.
- A write that does not read back is rolled back and reported.
- A journal that no longer matches the machine is reported by field.
- A driver that fails to map is reported with the reason, and the vectors that
  need it are skipped while the registry vectors still run.

That model is what lets the tool be used on a machine someone depends on.
