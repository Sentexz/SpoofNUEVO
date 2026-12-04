# 04 - Network identity

The MAC address is the oldest hardware identifier there is, and it comes in two
flavours that checkers compare: the *current* address and the *permanent*
address.

## Two addresses, two paths

- `OID_802_3_CURRENT_ADDRESS` - what the adapter uses now.
- `OID_802_3_PERMANENT_ADDRESS` - what the hardware reports as its factory
  address.

The easy path is the registry: `NetworkAddress` under the adapter's class key.
Windows reads it when the adapter starts and uses it for both addresses. The
catch is that it only takes effect on an adapter restart, and some tools read the
permanent OID directly from the miniport.

## Why a filter, and why not a filter driver

The first attempt used an NDIS lightweight filter. It works for traffic, but
`IOCTL_NDIS_QUERY_GLOBAL_STATS` is answered by NDIS straight from the miniport,
so the filter never sees it. A filter driver also has to be installed as a signed
service.

The shipped design attaches a device filter to `\Device\{GUID}` inside the
already-mapped driver and rewrites the completion of that IOCTL:

```text
application -> filter -> miniport -> completion: OID_802_3_PERMANENT_ADDRESS = spoofed MAC
```

Everything else is passed through untouched, so the packet path is unaffected.

## The adapter identity beyond the MAC

A checker can also read the interface name (`Ethernet`), the device description
(`Realtek PCIe GbE Family Controller`), and the adapter GUID. The product captures
and replaces the name and the description:

- interface name: `Control\Network\{4d36e972-...}\{GUID}\Connection\Name`
- device description: `DriverDesc` in the adapter's class key

Two practical details, both learned by testing:

1. Renaming an interface changes the name Windows uses for it, so an adapter
   restart must resolve the *current* name from the GUID instead of the journal's
   old name.
2. The identity must be written **before** the restart, otherwise the adapter
   comes back with the old name and the verification fails.

## Restarting an adapter safely

`netsh interface set interface ... admin=disable` is not reliable across builds.
The product restarts with `Disable-NetAdapter` / `Enable-NetAdapter`, which report
success and keep the rest of the network configuration intact.

## What stays physical

- The adapter's `PNPDeviceID` (`PCI\VEN_10EC&DEV_...`) - it is the PCI identity.
- The interface GUID - Windows regenerates it on re-enumeration.
- Anything read from the NIC's EEPROM below the filter.

Next: [GPU identity](05-gpu-identity.md).
