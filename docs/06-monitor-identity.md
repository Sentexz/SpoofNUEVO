# 06 - Monitor identity

Monitors are simpler than GPUs, but they have their own trap: the EDID is read
from the monitor, cached by the display stack, and exposed in the registry - and
Windows decides which of those to trust based on a single override key.

## What EDID is

A 128-byte (or 256-byte for extensions) block read over DDC:

```text
0x00  00 FF FF FF FF FF FF 00   header
0x08  manufacturer ID            3 letters, 5-bit packed
0x0A  product code
0x0C  serial number
0x10  week / year of manufacture
0x12  EDID version, revision
0x36  chromaticity
0x38  established timings
0x5A  detailed timing descriptors
0x7E  extension count
0x7F  checksum (sum of all 128 bytes must be 0 mod 256)
```

The serial and the checksum are what checkers and Windows both care about. A
block with a valid structure but a wrong checksum is ignored, which is the classic
way to "spoof" an EDID and still look unspoofed.

## The registry override

Windows reads `EDID_OVERRIDE` under each display enumeration record:

```text
HKLM\SYSTEM\CurrentControlSet\Enum\DISPLAY\<monitor>\<instance>\Device Parameters\EDID_OVERRIDE
```

The product writes a checksum-valid replacement there, restarts the monitor
device, and then rewrites the cache value (`EDID`) because `monitor.sys`
regenerates it from the override during enumeration. Verifying against
`EDID_OVERRIDE` rather than `EDID` is what makes the check meaningful.

## Why the restart is required

The override is read when the monitor device starts. Without the restart, nothing
is re-read and nothing changes.

## What stays physical

- The monitor's own firmware. The product does not reflash anything.
- The `DISPLAY\<model>\<instance>` path, which encodes the manufacturer and
  product code.

Next: [Windows identity](07-windows-identity.md).
