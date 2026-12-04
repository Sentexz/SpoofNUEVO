# Features

Everything Felonious Spoofer does today, vector by vector, with the mechanism
used and the state it reports.

## Disk identity (`--no-disk` to skip)

- Replaces the serial of every physical drive as seen through
  `IOCTL_STORAGE_QUERY_PROPERTY`.
- Replaces the drive model (`ProductId`) and firmware revision
  (`ProductRevision`) in the same reply, so the `SCSI\DISK&VEN_…&PROD_…`
  enumeration matches the spoof.
- Replacements keep the original length, vendor prefix and separators.
- Journaled in `backup.dat`; restore writes the exact originals.

## Firmware / SMBIOS (`--no-firmware`, `--no-bios-registry`)

- BIOS vendor and version, system manufacturer/product/version/SKU/family,
  baseboard and chassis strings.
- System UUID replaced with a valid version-4 GUID.
- Processor (Type 4) and memory device (Type 17) fields: socket, manufacturer,
  version, serial, part number, locator and bank.
- Patches every copy that matters: the physical table, the kernel image copy and
  the big-pool copy, then verifies.
- Mirrors the same values into `HKLM\HARDWARE\DESCRIPTION\System\BIOS`.
- Journaled in `bios.dat`; restore returns the original table.

## Network identity (`--no-nic`)

- Current and permanent MAC address, through a device filter on
  `\Device\{GUID}` that rewrites `OID_802_3_CURRENT_ADDRESS` and
  `OID_802_3_PERMANENT_ADDRESS`.
- Adapter interface name and device description.
- Generates locally administered unicast addresses with a valid format.
- The packet path is untouched; traffic keeps flowing.
- Journaled in `nic.dat`; restore releases the filters and reinstates the
  registry value.

## GPU identity (`--no-gpu`)

- Class key strings: `DriverDesc`, `HardwareInformation.AdapterString`,
  `ChipType`, `BiosString`; `DacType` is left as the real `Integrated RAMDAC`.
- The DXGI name (`IDXGIAdapter::GetDesc().Description`) via the PnP device
  description, applied by restarting the adapter through the class installer.
- The `Control\Video\{GUID}\0000..0003` mirror, re-written after the restart.
- The cached PnP property `DEVPKEY_Device_DeviceDesc` (and `FriendlyName`) through
  `SetupDiSetDeviceProperty`, so SetupAPI and Device Manager agree.
- Video memory (`qwMemorySize`, `MemorySize`) matched to the chosen model.
- Journaled in `gpu.dat`; restore reinstates every surface.

## Monitor identity (`--no-monitor`)

- Full EDID replacement with a valid checksum, written to `EDID_OVERRIDE` for
  every display enumeration record.
- Monitor device restart, then a second rewrite of the volatile `EDID` cache.
- Journaled in `monitor.dat`; restore returns the exact original blocks.

## Windows identity (`--winid`, `--machine-guid`, `--product-id`, `--machine-sid`)

- MachineGuid, ProductId, SQM MachineId.
- Consistent InstallDate and InstallTime, DigitalProductId.
- WMI cache refresh after the changes.
- Machine SID re-seeded through a one-shot SYSTEM task; the account SIDs and the
  profiles that use them are left untouched.
- Journaled in `winid.dat` (v2 keeps the replacement too) and `msid.bak` (the
  byte-exact original SAM value); restore does not reconstruct the SID.

## Volume serial (`--volume D:`)

- Replaces an NTFS volume serial using a normal lock; never forces a dismount of
  the system volume.
- Journaled with the original.

## Product level

- Single self-contained executable; the driver is embedded as a resource.
- Branded GUI with per-vector selection, live status, log pane and drive picker.
- Scriptable CLI with the same engine, including `scan`, `apply`, `verify`,
  `restore`, `disable`, `selftest`.
- Verification per vector with `SPOOFED` / `ORIGINAL` / `CHANGED`.
- Exact restore from journals, with rollback when a write does not read back.
- Drift detection when a journal no longer matches the live machine.
- No services, no INF, no test signing, no boot configuration changes, no forced
  dismounts.
- Offline self-test and unit tests for SMBIOS parsing, NIC generation and journal
  handling.
