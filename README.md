# Felonious Spoofer

A self-contained hardware-identity spoofer for Windows 10/11, with a graphical
front end, a reversible apply/restore workflow, and no dependency on any other
tool.

This repository is written to be **read as a tutorial**. It explains, chapter by
chapter, how each piece of hardware identity is observed by Windows, where that
observation actually happens, and why the code does what it does.

---

## How to use it

1. Run `dist\FeloniousSpoofer.exe` as administrator.
2. Pick the vectors you want, press **APPLY**.
3. Launch the game.
4. When you are done, press **RESTORE** to return every value to its original.

Every change is journaled to `%ProgramData%\FeloniousSpoofer` before it is made,
so restore is exact. No boot configuration is touched, and the shipped driver does
not require test signing. The one-shot SYSTEM task used by the machine-SID vector
is deleted after it runs.

---

## The tutorial

| Chapter | What you learn |
| --- | --- |
| [00 - Mental model](docs/00-mental-model.md) | What "hardware identity" is, and the four layers a checker can read it from |
| [01 - The driver and the mapper](docs/01-driver-and-mapper.md) | Why user-mode registry edits are not enough, how the driver is mapped, and the IOCTL protocol between app and kernel |
| [02 - Disk identity](docs/02-disk-identity.md) | Storage descriptors, how the serial, model and firmware revision are rewritten in the device reply |
| [03 - Firmware and SMBIOS](docs/03-firmware-and-smbios.md) | The SMBIOS table, why it exists in several copies, and how each copy is patched |
| [04 - Network identity](docs/04-network-identity.md) | MAC addresses (current and permanent), the registry path versus the NDIS path, and the device filter |
| [05 - GPU identity](docs/05-gpu-identity.md) | The five places a display adapter describes itself, and why a card's PCI IDs stay physical |
| [06 - Monitor identity](docs/06-monitor-identity.md) | EDID, checksums, and the registry override Windows honours |
| [07 - Windows identity](docs/07-windows-identity.md) | MachineGuid, ProductId, install identity, and the machine SID behind a SYSTEM-only key |
| [08 - Verification and restore](docs/08-verification-and-restore.md) | Journals, what "verified" means, and how drift is detected |
| [09 - What an anti-cheat actually reads](docs/09-what-eac-reads.md) | A measured trace of Easy Anti-Cheat, and the honest boundaries of what is spoofable |
| [10 - Windows settings and requirements](docs/10-windows-requirements.md) | Every OS setting, security feature and per-vector condition the tool depends on |

Reference material:

- [Features](docs/FEATURES.md) - complete list of what the product does
- [Requirements](docs/REQUIREMENTS.md) - functional and non-functional requirements
- [Architecture](ARCHITECTURE.md) - how the pieces fit together
- [Validation record](VALIDATION.md) - what was tested on real hardware, and how

---

## Layout

```
app/       user-mode product: GUI, CLI, capture/apply/verify/restore, journals
driver/    kernel driver: storage filter, SMBIOS patches, NIC filter, firmware hook
mapper/    manual mapper that loads the driver at boot without a service
shared/    wire protocol and SMBIOS parsing shared by app, driver and tests
tests/     offline unit tests for SMBIOS, NIC and state handling
docs/      the tutorial
```

Build everything with `build.bat`, which compiles the driver, the mapper, the
application, and runs the offline tests.
