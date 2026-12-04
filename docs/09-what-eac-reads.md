# 09 - What an anti-cheat actually reads

Everything else in this tutorial is about how identity *can* be changed. This
chapter is about which parts a real checker *does* read - measured, not assumed.

## Method

A two-minute Windows Performance Recorder session captured file and registry
access while an Easy Anti-Cheat protected title ran to its main menu. The trace
was converted to CSV and filtered by process, so only the game and the anti-cheat
processes were examined.

## What was observed

| Surface | Observed reads |
| --- | --- |
| GPU | `Enum\PCI\VEN_10DE&DEV_2702&SUBSYS_89781043&REV_A1\<inst>` including `Device Parameters` and `Properties\{60b193cb-…}`, `Control\Class\{4d36e968-…}\0000`, `Control\Video\{GUID}\0000..0003`, `dxgi.dll` loaded |
| Disks | every `SCSI\DISK&VEN_<model>&PROD_<model>` instance on the machine |
| BIOS/board | `HARDWARE\DESCRIPTION\System\BIOS` |
| CPU | `HARDWARE\DESCRIPTION\System\CentralProcessor\0` |
| Devices | `Enum\ACPI`, `ACPI_HAL`, `HDAUDIO`, `HID`, `HTREE`, `ROOT`, `USB`, `Control\DeviceClasses`, `MediaResources` |
| Windows | `SOFTWARE\Microsoft\Windows NT\CurrentVersion`, `OSDATA` |
| Vendor | `NVIDIA Corporation\Global\NVTweak`, `WOW6432Node\NVIDIA`, Vulkan/Khronos keys |

The anti-cheat service process itself read only its own keys and crypto
providers. The collector of hardware facts is the game process plus the
anti-cheat's kernel module.

## Lessons

1. **Duplicated identity is the fingerprint.** The GPU is read from five places.
   If DXGI says "RTX 4070" while `Control\Video` says "RTX 4080", that is the
   spoof showing through.
2. **The disk model matters, not just the serial.** Drives appear as
   `VEN_<vendor>&PROD_<model>`; changing only the serial leaves the model
   physical.
3. **Kernel-only reads do not appear in the trace.** MAC addresses and raw disk
   serials are read through device IOCTLs by the kernel module, which is why the
   product filters those device replies instead of editing the registry.
4. **Measure before building.** A full PCI config-space emulator is a large piece
   of work; the trace showed the IDs reaching the checker through the enumeration
   path, which prioritised other vectors.

## Boundaries that remain

- Raw PCI configuration space and CPUID are reached below any filter.
- NVAPI's own name string comes from the display driver.
- Secure Boot and firmware state describe the machine, not the user.

Being explicit about those is part of the design: a spoof that claims more than it
delivers is worse than one with a documented edge.
