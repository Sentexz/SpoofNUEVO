#ifndef RS_MONITOR_H_INCLUDED
#define RS_MONITOR_H_INCLUDED

#include <stddef.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RS_MONITOR_MAX 16
#define RS_MONITOR_EDID_CAP 512

typedef struct _RS_MONITOR_STATE {
    ULONG Captured;
    ULONG Applied;
    WCHAR KeyPath[512];
    WCHAR Friendly[128];
    DWORD EdidSize;
    DWORD OverrideSize;
    ULONG OverrideExists;
    UCHAR Original[RS_MONITOR_EDID_CAP];
    UCHAR Replacement[RS_MONITOR_EDID_CAP];
    UCHAR OverrideData[RS_MONITOR_EDID_CAP];
} RS_MONITOR_STATE;

int rs_monitor_load(const wchar_t* path, RS_MONITOR_STATE* items,
    ULONG* count);
int rs_monitor_save(const wchar_t* path, const RS_MONITOR_STATE* items,
    ULONG count);
int rs_monitor_capture(RS_MONITOR_STATE* items, ULONG* count,
    wchar_t* error, size_t error_capacity);
int rs_monitor_apply(RS_MONITOR_STATE* items, ULONG count,
    const wchar_t* path, wchar_t* error, size_t error_capacity);
int rs_monitor_restore(RS_MONITOR_STATE* items, ULONG count,
    const wchar_t* path, wchar_t* error, size_t error_capacity);
int rs_monitor_verify(const RS_MONITOR_STATE* items, ULONG count,
    int require_original);
void rs_monitor_print_scan(void);

#ifdef __cplusplus
}
#endif

#endif
