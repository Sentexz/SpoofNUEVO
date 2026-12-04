# 05 - GPU identity

The GPU is the most duplicated identity in Windows: five different APIs answer
"which card is this?", and they do not all read the same place. This chapter
walks through each of them and shows what the product does about it.

## The five answers

| Reader | Source | Changed by |
| --- | --- | --- |
| Device Manager, `Win32_VideoController` | class key `DriverDesc` + PnP description | registry + adapter restart |
| SetupAPI property store | `DEVPKEY_Device_DeviceDesc` | `SetupDiSetDeviceProperty` |
| `IDXGIAdapter::GetDesc()` | PnP description `Enum\PCI\...\DeviceDesc` | registry + adapter restart |
| `KMTQAITYPE_ADAPTERREGISTRYINFO` | class key strings, cached at adapter start | registry + adapter restart |
| `Control\Video\{GUID}\000x` | mirror of the class key | rewritten after the restart |

Everything except the last one is reached from user mode. The last one matters
because a game reads it directly, and because the display driver rewrites it on
every adapter start - so a spoof applied before the restart is silently undone.

## The name is a PnP description

`IDXGIAdapter::GetDesc().Description` is not the class key. It is the device
description:

```text
HKLM\SYSTEM\CurrentControlSet\Enum\PCI\VEN_10DE&DEV_2702&SUBSYS_89781043&REV_A1\<inst>
    DeviceDesc = "@oem24.inf,%nvidia_dev.2702%;NVIDIA GeForce RTX 4080 SUPER"
```

Change only the fallback text after the semicolon, keep the `@inf,%key%;` prefix,
restart the adapter, and DXGI reports the new name. That is the whole trick, and
it was found by measuring - registry edits to the class key alone change nothing
that DXGI reports.

## The mirror problem

After the restart the display stack copies the class key strings into
`Control\Video\{GUID}\0000..0003`. The product therefore writes the replacement
again *after* its own restart, and journals those keys so restore is exact.

## Memory size

`HardwareInformation.qwMemorySize` (REG_QWORD) and `MemorySize` (REG_DWORD) are
read next to the name. A 16 GB card renamed to a 6 GB model has to report 6 GB,
so the product derives the VRAM from the chosen model and writes both, keeping the
legacy `0xFFF00000` cap for cards above 4 GB.

## What stays physical, and why

- **PCI IDs** (`VEN/DEV/SUBSYS/REV`). They come from PCI configuration space and
  are part of the device instance ID, which is fixed when the device is
  enumerated. Changing them needs PCI config-space virtualization or an
  INF-level remap.
- **NVAPI's full name.** `NvAPI_GPU_GetFullName` asks the display driver, which
  names the card from its own table keyed by the device ID. It does not read any
  registry value we own, so it needs a `nvapi64.dll` proxy or a driver hook.

Both are honest boundaries, documented rather than papered over.

## Why the identifiers must agree

A checker that reads DXGI and the class key, and gets two different cards, has
found the spoof. That is why `verify` reports all five surfaces separately and why
the product refuses to claim success while any of them still shows the original.

Next: [monitor identity](06-monitor-identity.md).
