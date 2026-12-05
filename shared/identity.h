/* Standalone identity.  Shared by the app, driver and mapper copy.
 * Change RT_NAME_BASE to rename the device, the driver object, the service and
 * the dropped image at once.  Keep it under 32 characters. */
#ifndef FELONIOUS_IDENTITY_H
#define FELONIOUS_IDENTITY_H

#define RT_NAME_BASE    L"Midnight"
#define RT_ID_SEED      0x52A91C7BUL
#define RT_KEY_SALT     0x19D4E72BUL
#define RT_NAME_STEP    0x1DUL
#define RT_POOL_TAG_A   0x41335352UL /* RSA? */
#define RT_POOL_TAG_B   0x42335352UL /* RSB? */

#define RT_DEVICE_TYPE  0x9C40UL
#define RT_OP(fn)       ((unsigned long)((RT_DEVICE_TYPE << 16) | (((unsigned long)(fn)) << 2)))

#define RT_OP_PROBE     RT_OP(0x800)
#define RT_OP_SERIAL    RT_OP(0x801)
#define RT_OP_SMBIOS    RT_OP(0x802)
#define RT_OP_STATUS    RT_OP(0x803)
#define RT_OP_DISABLE   RT_OP(0x804)
#define RT_OP_NIC       RT_OP(0x805)
#define RT_OP_GPU       RT_OP(0x806)

#define RT_MAPPED_MARK  0x40000000UL
#define RT_ATTEMPTS     64
#define RT_NAME_CHARS   16

#endif /* FELONIOUS_IDENTITY_H */