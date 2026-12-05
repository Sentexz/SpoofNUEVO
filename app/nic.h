/* nic.h - network identity.
 *
 * Lesson: the MAC is only part of it. A checker also reads the interface name
 * and the device description, and a restart is required for both. The restart
 * must resolve the adapter's current name from its GUID, because the name may
 * already have been replaced.
 */
#ifndef RS_NIC_H_INCLUDED
#define RS_NIC_H_INCLUDED

#include <stddef.h>
#include <winsock2.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RS_NIC_MAX 16
#define RS_NIC_DATA_CAP 256
#define RS_NIC_DESC_CAP 128

typedef struct _RS_NIC_STATE {
    ULONG Captured;
    ULONG Applied;
    ULONG Exists;
    DWORD Type;
    DWORD DataSize;
    WCHAR Guid[64];
    WCHAR Friendly[256];
    WCHAR KeyPath[512];
    UCHAR Data[RS_NIC_DATA_CAP];
    CHAR OriginalMac[13];
    CHAR ReplacementMac[13];
    /* Windows-visible adapter identity: interface name and device description. */
    ULONG NameCaptured;
    ULONG NameApplied;
    WCHAR NameKeyPath[512];
    WCHAR OriginalName[128];
    WCHAR SpoofedName[128];
    WCHAR OriginalDesc[RS_NIC_DESC_CAP];
    WCHAR SpoofedDesc[RS_NIC_DESC_CAP];
    /* Cached PnP properties: what Get-NetAdapter and Device Manager show. The
     * class key DriverDesc alone changes nothing on screen. */
    ULONG PropCaptured;
    ULONG PropApplied;
    WCHAR Instance[256];
    WCHAR OriginalDeviceDesc[RS_NIC_DESC_CAP];
    WCHAR OriginalFriendly[RS_NIC_DESC_CAP];
} RS_NIC_STATE;

int rs_nic_load(const wchar_t* path, RS_NIC_STATE* items, ULONG* count);
int rs_nic_save(const wchar_t* path, const RS_NIC_STATE* items, ULONG count);
int rs_nic_capture(RS_NIC_STATE* items, ULONG* count,
    wchar_t* error, size_t error_capacity);
int rs_nic_apply(RS_NIC_STATE* items, ULONG count, const wchar_t* path,
    wchar_t* error, size_t error_capacity);
int rs_nic_restore(RS_NIC_STATE* items, ULONG count, const wchar_t* path,
    wchar_t* error, size_t error_capacity);
int rs_nic_compare(const RS_NIC_STATE* item);
void rs_nic_print_scan(void);
void rs_nic_generate_mac(const char* original, char replacement[13]);

#ifdef __cplusplus
}
#endif

#endif /* RS_NIC_H_INCLUDED */