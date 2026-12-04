# 08 - Verification and restore

A spoofer is only trustworthy if it can prove what it did and undo it exactly.
That is what this chapter is about.

## Journals

Before anything is written, the current value is recorded in a journal under
`%ProgramData%\FeloniousSpoofer`:

| File | Contents |
| --- | --- |
| `backup.dat` | disks, SMBIOS serials, volume serial, registry mirrors |
| `bios.dat` | the full SMBIOS identity and UUID |
| `nic.dat` | adapters: original MAC, registry state, interface identity |
| `gpu.dat` | display identity: class strings, description, mirror keys, memory |
| `monitor.dat` | every EDID overridden, and the original |
| `winid.dat` | install identity values |
| `msid.dat` | the original and replacement machine SID |
| `msid.bak` | the complete, byte-exact original `SAM\Domains\Account\V` value |

Each file has a magic value, a version, a length and a checksum. A journal from a
different version is re-captured rather than misinterpreted.

`msid.bak` is written by the SYSTEM worker *before* the first byte of SAM is
changed and restored byte-for-byte. If a machine-SID run is interrupted between
the write and the journal update, restore still has the exact original; it never
has to reconstruct the value from the SID alone.

**Rule:** the journal is written and flushed *before* the change is sent to the
driver. If the machine loses power mid-apply, the original is still on disk.

## What "verified" means

`verify` re-reads every vector and reports one of three states:

- `SPOOFED` - the live value is the replacement.
- `ORIGINAL` - the live value is the recorded original.
- `CHANGED` - neither.

There is no "probably": a vector that cannot be read is a failure, because a
checker would read it too.

## Drift

Journals describe a machine at a moment in time. If the machine changes
underneath them - a firmware update, a new Windows install, an older session that
left a spoof applied - the recorded original no longer exists. Applying against a
stale journal then fails verification even though the write worked.

The product detects this and says so, naming the field and both values. The fix is
always the same: `restore` first, or delete the journal for that vector and apply
again.

## Restore order

Restore follows the dependencies rather than the apply order:

- NIC filters are released and the adapters restarted before the original registry
  value can be observed again.
- The display identity is restored and the adapter restarted once, which also
  reinstates the original `Control\Video` mirror.
- Disk, SMBIOS, monitor and install values are written back and verified.
- The driver is unmapped last, so every filter is gone before its callbacks are.

## Why rollback exists

If a write does not read back correctly, the vector restores its own previous
value and reports a failure instead of leaving the machine half-changed. That is
the difference between a tool you can run on a working machine and one you cannot.

Next: [what an anti-cheat actually reads](09-what-eac-reads.md).
