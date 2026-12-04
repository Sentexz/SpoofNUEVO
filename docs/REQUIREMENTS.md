# Requirements

What the product must do (functional) and the constraints it must respect
(non-functional). Anything not listed here is out of scope by design.

## Functional requirements

| ID | Requirement |
| --- | --- |
| F1 | Capture the current hardware identity of every supported vector before changing it |
| F2 | Apply verified, self-consistent replacements for each selected vector |
| F3 | Report per-vector state as `SPOOFED`, `ORIGINAL` or `CHANGED` |
| F4 | Restore every vector exactly to the captured original |
| F5 | Roll back a vector whose replacement does not read back correctly |
| F6 | Skip, never guess, a vector whose value cannot be captured |
| F7 | Provide a graphical interface covering every vector and action |
| F8 | Provide an equivalent command-line interface |
| F9 | Keep disk serial, model and firmware revision consistent with each other |
| F10 | Keep BIOS/SMBIOS strings, UUID, CPU and memory fields consistent |
| F11 | Keep current and permanent MAC address consistent, and leave traffic working |
| F12 | Keep every GPU identity surface consistent: class key, DXGI, mirror keys, PnP property, memory size |
| F13 | Write a checksum-valid EDID override and refresh it after monitor enumeration |
| F14 | Spoof Windows install identity without breaking sign-in |
| F15 | Re-seed the machine SID without orphaning user profiles |
| F16 | Detect journals that no longer match the live machine and say so by field |
| F17 | Provide a self-test that exercises journals, generators and embedded payloads offline |

## Non-functional requirements

| ID | Requirement |
| --- | --- |
| N1 | No test signing; the driver must load on a normal machine |
| N2 | No services, INFs, or boot configuration changes |
| N3 | No forced dismounts or filesystem locks beyond a normal volume lock |
| N4 | Never write memory that is not validated (no faults, no bugchecks) |
| N5 | Every driver request is authenticated and size-validated |
| N6 | Journals are flushed to disk before any change is sent |
| N7 | A failed apply leaves the machine in a consistent, restorable state |
| N8 | The GUI remains responsive while a long operation runs |
| N9 | The product is a single self-contained executable |
| N10 | All user-visible text, paths and product naming use "Felonious Spoofer" |
| N11 | Offline tests must pass before release |
| N12 | Behaviours that cannot be changed are documented rather than faked |

## Environment requirements

- Windows 10 or Windows 11 x64.
- Administrator rights (the mapped driver, the SAM hive and device restarts).
- A reboot is not required to apply, but a mapped driver does not survive a
  reboot; re-apply after one.

The full list of OS settings, security features and per-vector conditions is in
[10 - Windows settings and requirements](10-windows-requirements.md).

## Out of scope (documented limits)

- Raw PCI configuration space (`VEN/DEV/SUBSYS/REV` as hardware, not enumeration).
- CPUID vendor/family/model and `ProcessorId`.
- NVAPI / ADLX / IGCL vendor strings.
- TPM (excluded by design).
- Monitor firmware reflashing.
- Persistent spoofing across reboots without re-applying.
