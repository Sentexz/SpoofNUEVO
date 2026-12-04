# 10 - Windows settings and requirements

Every requirement here is tied to something the code actually does. Items marked
**must** will stop a vector (or the whole apply) when missing; items marked
**recommended** only affect reliability or how often you have to re-apply.

## Must have

| Requirement | Why it is needed |
| --- | --- |
| **Windows 10 or 11, x64** | The driver and mapper are x64 only. SMBIOS and pool layouts are discovered at runtime, but have been validated on Windows 11 26100. |
| **Administrator account, elevated** | The manifest requests elevation. Mapping the driver, restarting adapters, writing `HKLM\SYSTEM\Enum`, `SetupDiSetDeviceProperty` and creating the SYSTEM task all need it. |
| **Driver signature enforcement on (default)** | The mapper starts the signed `shield.sys` vendor driver, clears the Code Integrity options dword for one `NtLoadDriver` call, and loads our driver as a normal service. No test signing is required or used. |
| **Task Scheduler service running** | Only for the MachineSid vector, which runs its worker as SYSTEM. |
| **PowerShell 5.1 (built in)** | Adapter restarts use `Disable-NetAdapter` / `Enable-NetAdapter`; `netsh interface set interface … admin=disable` is unreliable across builds. Default execution policy is sufficient. |
| **WMI service (`Winmgmt`)** | Refreshed after SMBIOS and install-identity changes so WMI readers see the new values. |
| **Plug and Play restarts allowed** | The GPU name needs an adapter restart and the monitor EDID needs a monitor restart. Expect a screen blink and a 2-5 second network drop. |

## Secure Boot, TPM and virtualization

| Setting | Status |
| --- | --- |
| Secure Boot | May stay **on**; signed drivers load normally. |
| TPM | Not used at all (excluded by design). |
| Memory Integrity / HVCI | Usually fine: the driver writes data pages only and maps physical memory with `MmMapIoSpaceEx`. If mapping fails with `0xC000000D` or `0xC0000035`, disable it once to confirm it is the cause. |
| VBS / Hyper-V | Supported. If the signed-foothold load fails, check the Microsoft **vulnerable driver blocklist** policy (`shield.sys` is not on the list as of Windows 11 26100). |
| Test signing | Leave **off**. |

## Recommended

- **Antivirus exclusion** for `FeloniousSpoofer.exe` and `%ProgramData%\FeloniousSpoofer`. Manual mappers and unsigned kernel images are frequently false-flagged, and real-time scanning can interrupt mapping.
- **Stable Windows build.** A build that moves the SMBIOS table between sessions means re-applying.
- **Wired network** while applying if the NIC vector matters: each adapter restarts twice.
- **Close the game while applying or restoring**, because the adapter restart drops the connection.

## Per-vector conditions

| Vector | Requires |
| --- | --- |
| Disk serial / model / revision | Drive reachable as `\\.\PhysicalDriveN`. Storage Spaces and RAID virtual disks may never expose the descriptor, in which case the vector is skipped. |
| SMBIOS / BIOS | A physical table, UEFI or legacy. Secure Boot state is irrelevant. |
| NIC MAC / identity | Adapter visible via `GetAdaptersAddresses`. Virtual adapters (VMware, Hyper-V) are spoofed as well. |
| GPU | A real display driver and permission to restart the adapter. |
| Monitor EDID | Permission to restart the monitor device. Registry override only; no firmware is flashed. |
| Volume serial | A normal volume lock; suspend BitLocker first. The system volume is only locked (never dismounted); other volumes are dismounted after the lock for the boot-sector write. |
| MachineSid | Permission to create a SYSTEM task; an intact SAM hive. The worker saves `msid.bak` before the first write. |

## Caveats

- **BitLocker:** spoofing a *volume* serial changes the volume ID. Suspend BitLocker for that volume or expect a recovery prompt. Disk *serial and model* changes do not affect BitLocker.
- **Mapping does not survive a reboot.** Re-apply after every boot; journals persist, so restore still works.
- **Group Policy** restrictions on device installation, driver installation or scheduled tasks can block mapping or MachineSid. Use an unmanaged machine.
- **One driver owner.** Do not run two tools that both map a driver; the first one owns the control device.

Next: back to the [tutorial index](../README.md).
