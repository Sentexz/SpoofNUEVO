# 07 - Windows identity

Not everything is hardware. Windows also carries identifiers that describe the
installation rather than the machine, and several of them survive a hardware
change.

## What the product changes

| Value | Location | Notes |
| --- | --- | --- |
| `MachineGuid` | `HKLM\SOFTWARE\Microsoft\Cryptography` | classic install identifier |
| `ProductId` | `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion` | re-formatted, keeps its grouping |
| `InstallDate`/`InstallTime` | same key | kept consistent with each other |
| `SQMClient\MachineId` | `HKLM\SOFTWARE\Microsoft\SQMClient` | telemetry identifier |
| `DigitalProductId` | `...\CurrentVersion` | re-seeded |
| Machine SID | `SAM\Domains\Account` | needs SYSTEM |

## The machine SID problem

The local machine SID (`S-1-5-21-a-b-c`) lives in the SAM hive. That hive is not
readable - let alone writable - by an administrator: only SYSTEM can open
`HKLM\SAM\SAM\Domains\Account`.

The product creates a one-shot scheduled task running as SYSTEM, does the work
inside it, and deletes the task:

```text
FeloniousSpoofer.exe machinesid random
   -> schtasks /create ... /ru SYSTEM
   -> worker reads SAM\Domains\Account\V, saves it to msid.bak,
      rewrites the domain SID and reads the value back,
      writes a result file
   -> schtasks /delete
```

The domain SID is the last `S-1-5-21` structure in the `V` value. Only the three
sub-authorities change.

### Why profiles survive

A local account stores its *complete* SID in `SAM\Domains\Account\Users\<RID>\V`
(`01 05 ... 05 15 00 00 00 <four DWORDs>`). The re-seed deliberately leaves those
records alone: the user SIDs that key `ProfileList`, name profile ACLs and name
the DPAPI `Protect\<SID>` folder do not change, so the profile the account already
owns keeps loading after a reboot. This is a *domain* SID change, not a sysprep
new-machine rewrite.

The worker never trusts a write it has not read back. It re-reads `V` and
compares every byte outside the twelve it changed; if the comparison fails, the
operation is reported as failed and `msid.bak` is still available for restore.
`machinesid check` reports how many account SIDs still carry the current domain
prefix - after a re-seed they intentionally do not, and that is expected.

If a future build needs a full SID migration (rewriting account SIDs, ProfileList
keys, profile/NTUSER.DAT ACLs and the DPAPI folder), it must do all of those in one
transaction; changing the account SIDs alone is what orphans profiles.

## Consistency matters

`InstallDate` and `InstallTime` are two representations of the same moment. If
you change one and not the other, the install looks edited. The product derives
both from a single timestamp.

## What stays physical

- The Windows build and edition (`CurrentBuild`, `DisplayVersion`) - changing
  those changes how Windows describes itself, not who you are.
- Activation state.

Next: [verification and restore](08-verification-and-restore.md).
