# 01 - The driver and the mapper

This chapter explains why the product needs a kernel component, how that
component gets loaded, and how the application talks to it.

## Why a driver at all

Half of the interesting values are produced by the kernel, not stored in the
registry:

- the disk replies to `IOCTL_STORAGE_QUERY_PROPERTY` with a
  `STORAGE_DEVICE_DESCRIPTOR` that contains the serial, model and revision,
- NDIS answers MAC questions directly from the miniport, bypassing filter
  drivers,
- SMBIOS is a table in physical memory that Windows reads once and then serves
  from a cached copy.

To change those, you have to be in kernel mode, attached to the device that
produces the answer.

## Two ways to load a kernel driver

**A service + INF** is the normal route. It requires a signed driver, which is
fine for production but painful while iterating, and test signing is not welcome
on every machine.

**Manual mapping** (`mapper/`) allocates kernel memory, copies the PE image,
fixes relocations, and calls `DriverEntry`. The image never appears in the loaded
module list, needs no signature, and leaves no service behind.

The loader has two backends, and the product now uses the first one by default:

- `dse` (default) — a *legitimately signed* vendor driver (`shield.sys`, Horizon
  DataSys) is started as a normal service. Its device exposes an arbitrary
  kernel memcpy behind a documented-shape IOCTL. With that primitive the mapper
  clears the Driver Signature Enforcement options dword for the length of one
  `NtLoadDriver` call, loads our driver as an ordinary kernel service, and puts
  the dword back. Test signing stays off, nothing is dismounted, and the
  signature state is exactly what the machine booted with.
- `pool` (legacy) — the previous technique: a different vulnerable driver
  allocates pool, the PE image is mapped into it, and the entry point is called
  there. It needs no CI cooperation at all but leaves the Intel driver resident.

The consequence is honest and documented: a service-loaded driver lives until the
machine reboots, because the image has no unload routine. Nothing is persisted,
nothing is dismounted, and no boot configuration is touched.

### Where the enforcement bit lives

On Windows 11 24H2 the decision is not the famous `ci!g_CiOptions` from older
write-ups. `ntoskrnl` hands its boot options to `ci!CiInitialize`, which stores
them in the first dword of the `CiPolicy` section (offset `+0x4`). That dword is
what the validation callback registered through `SeValidateImageData` reads. The
mapper resolves it from the on-disk `ci.dll`: parse the export table, find
`CiInitialize`, follow the `mov [rip+disp], r13d` store whose target lands inside
`CiPolicy`. Only `CiPolicy+0x4` is ever written, and the write is read back before
and after the load. The `or eax,6` instruction nearby belongs to the policy-state
dword at `CiPolicy+0x10` (live value `1`); writing the retail options value there
changes the section PatchGuard verifies and produces `0x109`
CRITICAL_STRUCTURE_CORRUPTION on the next scan.

## The protocol

The driver creates a control device. The application opens it and exchanges
fixed-size messages through `DeviceIoControl`, defined in `shared/protocol.h`.

```c
typedef struct _RS_SERIAL_REQUEST {
    ULONG Key;          /* shared secret established at load time */
    ULONG Disk;
    CHAR  Serial[RS_SERIAL_CAP];
    CHAR  Model[RS_MODEL_CAP];
    CHAR  Revision[RS_REVISION_CAP];
} RS_SERIAL_REQUEST;
```

Three rules keep this safe:

1. **Authenticate every request.** The mapper generates a key and passes it to
   `DriverEntry`; every message carries it, so another process cannot drive the
   driver by guessing the device name.
2. **Validate sizes and ranges.** Every handler checks `InputLength`, array
   indices and string lengths before touching memory.
3. **Never dereference unchecked user pointers.** Messages are copied into
   kernel stack buffers first.

The dispatcher matches the control device *before* any filter device, because
filter devices carry a device extension of a different type.

## Filters versus hooks

For disks and NICs the driver does not patch code. It attaches a filter device on
top of the target (`IoAttachDeviceToDeviceStack`), and rewrites the completion of
the specific IOCTL that produces the identity:

```text
application -> control IRP -> filter -> disk/NIC driver -> filter completion rewrites the reply
```

The packet path is untouched, so network traffic and disk I/O behave exactly as
before. Only the metadata a checker reads changes.

## Rules learned the hard way

- `MmCopyMemory` raises IRQL; touching a paged-out page from it can bugcheck.
  Copy at PASSIVE with an address check instead.
- A manually mapped driver has no registered exception tables, so `__try` does
  not catch faults. Validate addresses first.
- Writing to a read-only page needs a writable view of its physical memory
  (`MmMapIoSpaceEx`), not a plain store.
- Filter devices must handle `IRP_MN_REMOVE_DEVICE`, otherwise one adapter
  restart leaves a dangling pointer.

Those four rules explain most of the safety code in `driver/`.

Next: [disk identity](02-disk-identity.md).
