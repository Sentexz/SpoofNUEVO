# 02 - Disk identity

The first thing most checkers read is the disk. This chapter shows exactly what
they get, where it comes from, and how the product changes it.

## The reply a checker reads

Any process can open `\\.\PhysicalDrive0` and send
`IOCTL_STORAGE_QUERY_PROPERTY` with `StorageDeviceProperty`. The driver replies
with a variable-length `STORAGE_DEVICE_DESCRIPTOR`:

```c
typedef struct _STORAGE_DEVICE_DESCRIPTOR {
    ULONG Version;
    ULONG Size;
    UCHAR DeviceType;
    UCHAR DeviceTypeModifier;
    BOOLEAN RemovableMedia;
    BOOLEAN CommandQueueing;
    ULONG VendorIdOffset;        /* "Samsung" */
    ULONG ProductIdOffset;       /* "SSD 870 EVO 1TB"   <- model */
    ULONG ProductRevisionOffset; /* "SVT01B6Q"           <- firmware */
    ULONG SerialNumberOffset;    /* "S625NJ0R173594A"    <- serial */
    ...
} STORAGE_DEVICE_DESCRIPTOR;
```

Those offsets point into the same buffer, past the fixed header. A device also
appears in the registry as `Enum\SCSI\DISK&VEN_<vendor>&PROD_<model>\<instance>`,
which is why the model matters as much as the serial: change one and leave the
other and the two views disagree.

## How the product changes it

`app/main.c` captures the three strings by reading the descriptor, then the
driver rewrites the same three fields in the completion routine of that IOCTL:

```c
RsReplaceField(Buffer, Limit, Desc->SerialNumberOffset, Serial, SerialLen);
RsReplaceField(Buffer, Limit, Desc->ProductIdOffset, Model, ModelLen);
RsReplaceField(Buffer, Limit, Desc->ProductRevisionOffset, Revision, RevLen);
```

`RsReplaceField` never writes past the field's own terminator, so a replacement
that is shorter than the original leaves no stale tail, and a longer one is
truncated by the driver rather than corrupting the next field.

## Making the replacement look real

Two rules:

- **Same length and shape.** `rs_replacement_model` keeps the first two
  characters (the vendor code) and every separator, and randomises the rest:
  `ST8000DM004-2CX188` becomes `ST51Z5MF0PF-H1P33O`.
- **Never reuse a value.** The serial generator guarantees a different string
  and stays a valid serial shape.

A replacement that is obviously random (`DISK-1`) is as much of a fingerprint as
the original.

## What you will see

`Get-Disk` shows the model immediately but caches the serial and revision.
`Get-PhysicalDisk`, `wmic diskdrive` and the raw IOCTL all reflect the
replacement at once. When verifying by hand, always use the raw IOCTL - that is
what a checker reads.

## Readers that still see the physical disk

- SMART data (`IOCTL_SMART_RECEIVE_DRIVE_DATA`) reports the drive's own serial.
- The NVMe/SATA controller's own model string, when read through the storage
  stack below the filter's attach point.
- Anything cached before the filter attached.

Next: [firmware and SMBIOS](03-firmware-and-smbios.md).
