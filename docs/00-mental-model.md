# 00 - Mental model

Before reading any code, it helps to be precise about what we are changing.

## What "hardware identity" means

A game anti-cheat links your account to your machine. It does that by collecting
a set of facts that are *supposed* to be stable, unique to the machine, and hard
to change:

- the serial number of each disk,
- the BIOS/board/system serials and the system UUID,
- the MAC address of the network adapter, including its permanent address,
- the model and PCI identity of the GPU,
- the EDID of the monitor,
- the Windows install identifiers (`MachineGuid`, `ProductId`, install date).

None of these are secrets. They are answers that Windows hands to any program
that asks. A spoofer works by changing those answers, not by hiding them.

## Four layers that answer the same questions

The same fact is often available from more than one place, and a thorough
checker will compare them. For example, "what GPU is installed?" can be answered
by:

1. **Registry** - `HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-...}`.
2. **PnP enumeration** - the device's `Enum\PCI\...` key and its property store.
3. **The display stack** - `IDXGIAdapter::GetDesc()`, `KMTQAITYPEADAPTERREGISTRYINFO`.
4. **The driver itself** - NVAPI, PCI configuration space.

This is the single most important idea in this codebase: *spoofing one layer and
leaving another physical creates a contradiction that is easy to detect.* The GPU
chapter follows one identity across all of those layers for exactly this reason.

## Where the answer is computed

Some answers are pure registry reads. Others are produced by the kernel:

| Fact | Produced by | Can user mode change it? |
| --- | --- | --- |
| `DriverDesc`, GPU memory size | registry | yes, directly |
| DXGI adapter name | PnP device description | yes, but only at adapter start |
| Disk serial/model/revision | storage driver reply to an IOCTL | only by filtering that reply |
| MAC current/permanent | NDIS through the miniport | only by filtering the device |
| SMBIOS strings, UUID | firmware table in physical memory | only by patching kernel memory |
| Machine SID | `SAM` hive, SYSTEM-only | only as SYSTEM |

That table is also the reason the product ships a kernel driver: the second half
of the list cannot be reached from user mode by any legitimate API.

## The lifecycle

Every vector follows the same four steps, and the code uses the same names:

1. **Capture** - read the current value and store it in a journal.
2. **Apply** - write the replacement, then read it back.
3. **Verify** - compare the live value with what should be there now.
4. **Restore** - write the journaled original back, then verify again.

If a vector cannot be captured, it is skipped rather than guessed. If a write
does not read back as expected, the vector reports a failure and is rolled back
where possible. That is what makes the tool safe to run on a machine you depend
on.

Next: [the driver and the mapper](01-driver-and-mapper.md).
