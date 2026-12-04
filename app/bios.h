#ifndef RS_BIOS_H_INCLUDED
#define RS_BIOS_H_INCLUDED

#include <stddef.h>
#include <windows.h>
#include "../shared/protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct _RS_BIOS_FIELD_STATE {
    ULONG RawCaptured;
    ULONG RawApplied;
    ULONG RegCaptured;
    ULONG RegApplied;
    ULONG RegExists;
    DWORD RegType;
    DWORD RegDataSize;
    UCHAR RegData[128];
    CHAR RawCurrent[RS_SERIAL_CAP];
    CHAR RawReplacement[RS_SERIAL_CAP];
    CHAR RegCurrent[RS_SERIAL_CAP];
    CHAR RegReplacement[RS_SERIAL_CAP];
} RS_BIOS_FIELD_STATE;

typedef struct _RS_BIOS_STATE {
    ULONG Captured;
    ULONG UuidCaptured;
    ULONG UuidApplied;
    UCHAR UuidCurrent[16];
    UCHAR UuidReplacement[16];
    RS_BIOS_FIELD_STATE Field[RS_BIOS_FIELD_COUNT];
} RS_BIOS_STATE;

int rs_bios_load(const wchar_t* path, RS_BIOS_STATE* state);
int rs_bios_save(const wchar_t* path, const RS_BIOS_STATE* state);
int rs_bios_capture(RS_BIOS_STATE* state, const void* table, size_t table_size,
    wchar_t* error, size_t error_capacity);
int rs_bios_apply_registry(RS_BIOS_STATE* state, wchar_t* error,
    size_t error_capacity);
int rs_bios_restore_registry(RS_BIOS_STATE* state, wchar_t* error,
    size_t error_capacity);
int rs_bios_verify_registry(const RS_BIOS_STATE* state, int require_original,
    wchar_t* error, size_t error_capacity);
int rs_bios_verify_raw(const RS_BIOS_STATE* state, const void* table,
    size_t table_size, int require_original, wchar_t* error,
    size_t error_capacity);
int rs_bios_check_drift(const RS_BIOS_STATE* state, const void* table,
    size_t table_size);
void rs_bios_fill_request(const RS_BIOS_STATE* state,
    RS_SMBIOS_REQUEST* request, int restore);
int rs_bios_has_smbios(const RS_BIOS_STATE* state);

#ifdef __cplusplus
}
#endif

#endif /* RS_BIOS_H_INCLUDED */
