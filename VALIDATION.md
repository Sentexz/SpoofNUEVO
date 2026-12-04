# Validation record

What was tested on real hardware, how it was observed, and what the outcome was.
The tutorial explains the mechanisms; this page records the evidence.

## Environment

- ASRock B450 Steel Legend, Ryzen 5 5600X, RTX 4080 SUPER
  (`VEN_10DE&DEV_2702&SUBSYS_89781043&REV_A1`), Realtek NIC, Windows 11 26100.

## Build

- `build.bat` compiles the driver, the mapper and the application, then runs the
  offline unit tests and the application self-test.
- Result: `ALL_BUILDS_AND_OFFLINE_TESTS_OK`.
- Product: `dist\FeloniousSpoofer.exe`, SHA-256
  `CC9BE8FB53CEB37AF653103BD8A184AA7A11F21B5D5C2402299C5955E8797E11`.

## Driver loading (signed foothold)

The Intel `iqvw64e.sys` used by the old pool path is flagged, so the product
ships a different signed foothold, `shield.sys` (Horizon DataSys, SHA-256
`b11db76aeab05f29e8f5d51cdfe70898a46fbd50a1245ca1aed39de10aafd401`). It is not
on the Microsoft vulnerable-driver blocklist.

Measured on this machine (Windows 11 26100), `backend=dse`:

```
Signed foothold loaded (shield.sys)
loader: stale unload 0x0
boot options at 0xfffff80612c73004 = 0x16
driver loaded, boot options were 0x16
boot options restored to 0x16
Driver loaded through the service path (shield)
Transport ready
```

- DSE is only off for the duration of the `NtLoadDriver` call; the mapper reads
  the dword back afterwards and logs an error if it did not return to the boot
  value, so Easy Anti-Cheat and every other consumer see enforcement exactly as
  the machine booted with it.

- The options dword is `ci!CiPolicy+0x4`, not the `or eax,6` site; clearing it
  for one `NtLoadDriver` call is what makes an unsigned service load work, and
  `0x16` is written back immediately. Test signing stays off.
- `shield.sys` is started and stopped through a random service key on every run;
  nothing stays registered.
- A second `apply` on the same boot works: the mapper unloads the previous
  service instance (`NtUnloadDriver`, made possible by the driver's unload
  routine) before loading the new one.
- The old pool backend is still available with `--backend=pool` but is no longer
  used by the application.

End-to-end, with the application's own embedded mapper:

| Step | Result |
| --- | --- |
| `apply --yes` | exit 0, every vector reported spoofed |
| second `apply --yes` (reload path) | exit 0, every vector reported spoofed |
| `restore --yes` | exit 0, restore verification reports every original vector restored |

The standalone `verify` command checks the *applied* state (it expects the
spoofed values), so after a restore it reports the vectors as changed; the
restore step's own verification is the one that confirms the originals.


## Verified vectors

| Vector | Observation | Result |
| --- | --- | --- |
| Disk serial / model / revision | raw `IOCTL_STORAGE_QUERY_PROPERTY` before, during and after | spoofed, then exact originals |
| SMBIOS identity + UUID | `GetSystemFirmwareTable('RSMB')` and `Win32_BIOS` | applied and verified, then original |
| NIC MAC (current + permanent) | `IOCTL_NDIS_QUERY_GLOBAL_STATS` and `Get-NetAdapter` | spoofed, traffic unaffected, originals restored |
| NIC interface name / description | `Get-NetAdapter` and the adapter class key | spoofed, then original |
| GPU name (DXGI) | `IDXGIAdapter::GetDesc()` | spoofed name, original after restore |
| GPU name (class key, mirror, PnP property, KMT) | registry reads and `KMTQAITYPE_ADAPTERREGISTRYINFO` | all five surfaces agree |
| GPU memory size | `HardwareInformation.qwMemorySize`, `MemorySize` | matched to the spoofed model, then original |
| Monitor EDID | `EDID_OVERRIDE` and `EDID` after enumeration | checksum-valid override, originals restored |
| MachineGuid / ProductId / install identity | registry and WMI | spoofed, WMI refreshed, originals restored |
| Machine SID | SYSTEM worker read-back, `msid.bak` re-read, and `whoami /user` | domain SID re-seeded; account SIDs untouched (the profile keys stay valid); original restored byte-for-byte from `msid.bak` |

## CI policy writes (regression notes from 12/1)

The DSE backend previously had two write paths. The boot-options locator used the
real dword at `CiPolicy+0x4` (0x16 retail), but the AFD path and the fallback used
the "`or eax,6` store" locator, which on 24H2 resolves to `CiPolicy+0x10` - a
policy-state dword whose live value is `1`, not `0x16`. The AFD path wrote
candidates there and restored `0x16`, permanently changing the word; the fallback
walked the whole 0x14-byte section. PatchGuard verifies that section, and the
machine bugchecked `0x109` (CRITICAL_STRUCTURE_CORRUPTION, reported against
`CI.dll`) at 8:26 PM and 9:34 PM:

```text
ci policy at ...3000  +0x0=0  +0x4=0x16  +0x8=0  +0xc=0x8004  +0x10=0x1
enable site target ...3010  (that is CiPolicy+0x10, not the options)
```

The fix: only `CiPolicy+0x4` is ever written. Every write is read back and the
original value is restored with retries; if it cannot be verified, the run reports
an error instead of leaving DSE off. The AFD backend restores the configured
retail value even when its load loop fails.

A separate run of crashes (`0xBE` ATTEMPTED_WRITE_TO_READONLY_MEMORY, `0x50`
PAGE_FAULT_IN_NONPAGED_AREA) came from the earlier read-only page write path and
is covered by the existing "writable view of physical memory" note. Those
shutdowns were ungraceful; a user profile hive damaged by one of them is what
needed the system restore, not the SID change.


## Measurements that shaped the design

- An Easy Anti-Cheat protected title was traced for two minutes; the reads it made
  are listed in [docs/09](docs/09-what-eac-reads.md).
- The display identity was found to be read from five places, which is why the
  product keeps all five consistent.
- `NvAPI_GPU_GetFullName` was measured and does not follow any registry value;
  that boundary is documented instead of faked.

## Safety findings (kept as regression notes)

- `MmCopyMemory` at raised IRQL cannot fault a paged-out page in; copy at
  PASSIVE_LEVEL with an address check.
- A manually mapped driver has no exception tables, so `__try` does not catch
  faults.
- Writing a read-only section page needs a writable view of its physical memory.
- Filter devices must handle `IRP_MN_REMOVE_DEVICE`.
- Adapter restarts must be driven by GUID, because a spoofed interface name
  invalidates the old name.
