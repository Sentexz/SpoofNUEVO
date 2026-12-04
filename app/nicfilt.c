/* nicfilt.c - the user-mode side of the NIC filter.
 *
 * Lesson: the driver filters an adapter by its device name, so the request must
 * carry the interface GUID and the wanted MAC. The driver has to be mapped
 * first; a missing map is reported as a clear error rather than a raw status.
 */
/* Permanent NDIS MAC interception.
 *
 * The adapter device-object filter lives in the mapped driver, so there is no
 * service, INF, or test-signing requirement.  This module sends the adapter
 * map to the driver and reads the resulting address back.
 */
#include <winsock2.h>
#include <windows.h>
#include "nicfilt.h"
#include "nic.h"
#include "transport.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>

#ifndef OID_802_3_PERMANENT_ADDRESS
#define OID_802_3_PERMANENT_ADDRESS 0x01010101UL
#endif
#ifndef IOCTL_NDIS_QUERY_GLOBAL_STATS
#define IOCTL_NDIS_QUERY_GLOBAL_STATS 0x00170002UL
#endif

static void rs_nicf_error(wchar_t* error, size_t capacity,
    const wchar_t* format, ...)
{
    va_list arguments;
    if (!error || !capacity)
        return;
    va_start(arguments, format);
    _vsnwprintf_s(error, capacity, _TRUNCATE, format, arguments);
    va_end(arguments);
}

static const char* rs_nicf_wanted(const RS_NIC_STATE* item, int original)
{
    return original ? item->OriginalMac : item->ReplacementMac;
}

static int rs_nicf_send(const RS_NIC_STATE* items, ULONG count, int original,
    wchar_t* error, size_t error_capacity)
{
    RS_NIC_REQUEST Request;
    ULONG Index;
    ULONG Sent = 0;
    LONG Status;

    ZeroMemory(&Request, sizeof(Request));
    for (Index = 0; Index < count && Sent < RS_MAX_NICS; ++Index) {
        if (!items[Index].Captured || !items[Index].Guid[0])
            continue;
        wcsncpy_s(Request.Entry[Sent].Guid, RS_NIC_GUID_CAP,
            items[Index].Guid, _TRUNCATE);
        {
            const char* Mac = rs_nicf_wanted(&items[Index], original);
            UCHAR Bytes[6];
            ULONG Part;
            for (Part = 0; Part < 6; ++Part) {
                int High = Mac[Part * 2];
                int Low = Mac[Part * 2 + 1];
                High = High >= 'A' ? High - 'A' + 10 : High - '0';
                Low = Low >= 'A' ? Low - 'A' + 10 : Low - '0';
                Bytes[Part] = (UCHAR)((High << 4) | Low);
            }
            memcpy(Request.Entry[Sent].Mac, Bytes, 6);
        }
        ++Sent;
    }
    Request.Count = Sent;
    if (!Sent)
        return 1;
    if (!rs_driver_open()) {
        wchar_t driver_error[256];
        ZeroMemory(driver_error, sizeof(driver_error));
        if (!rs_driver_ensure(driver_error, _countof(driver_error))) {
            rs_nicf_error(error, error_capacity,
                L"Driver startup failed: %ls", driver_error);
            return 0;
        }
    }
    Status = rs_driver_nic(&Request);
    if (Status < 0) {
        rs_nicf_error(error, error_capacity,
            L"The driver refused the adapter map (0x%08lX).",
            (unsigned long)Status);
        return 0;
    }
    return 1;
}

int rs_nicf_apply(const RS_NIC_STATE* items, ULONG count,
    wchar_t* error, size_t error_capacity)
{
    return rs_nicf_send(items, count, 0, error, error_capacity);
}

int rs_nicf_clear(wchar_t* error, size_t error_capacity)
{
    RS_NIC_REQUEST Request;
    LONG Status;

    ZeroMemory(&Request, sizeof(Request));
    Request.Clear = 1;
    if (!rs_driver_open()) {
        wchar_t driver_error[256];
        ZeroMemory(driver_error, sizeof(driver_error));
        if (!rs_driver_ensure(driver_error, _countof(driver_error))) {
            rs_nicf_error(error, error_capacity,
                L"Driver startup failed: %ls", driver_error);
            return 0;
        }
    }
    Status = rs_driver_nic(&Request);
    if (Status < 0) {
        rs_nicf_error(error, error_capacity,
            L"The driver could not release the adapter filters.");
        return 0;
    }
    return 1;
}

int rs_nicf_query_permanent(const wchar_t* guid, UCHAR mac[6])
{
    WCHAR Path[128];
    HANDLE Device;
    DWORD Oid = OID_802_3_PERMANENT_ADDRESS;
    UCHAR Output[16];
    DWORD Returned = 0;

    if (!guid || !guid[0])
        return 0;
    _snwprintf_s(Path, _countof(Path), _TRUNCATE, L"\\\\.\\%s", guid);
    Device = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Device == INVALID_HANDLE_VALUE)
        return 0;
    ZeroMemory(Output, sizeof(Output));
    if (!DeviceIoControl(Device, IOCTL_NDIS_QUERY_GLOBAL_STATS, &Oid,
            sizeof(Oid), Output, sizeof(Output), &Returned, NULL) ||
        Returned < 6) {
        CloseHandle(Device);
        return 0;
    }
    CloseHandle(Device);
    memcpy(mac, Output, 6);
    return 1;
}

void rs_nicf_print_state(void)
{
    RS_KEY_REQUEST Request;
    RS_STATUS_REPLY Reply;
    ULONG Information = 0;

    ZeroMemory(&Request, sizeof(Request));
    ZeroMemory(&Reply, sizeof(Reply));
    if (rs_driver_nic_status(&Reply, &Information) < 0 ||
        Information != sizeof(Reply)) {
        wprintf(L"Permanent MAC: driver status unavailable\n");
        return;
    }
    wprintf(L"Permanent MAC: %lu adapter filter(s) attached\n", Reply.NicFilters);
}
