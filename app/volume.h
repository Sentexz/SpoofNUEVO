#ifndef RS_VOLUME_H_INCLUDED
#define RS_VOLUME_H_INCLUDED

#include <stddef.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RS_VOLUME_SECTOR_MAX 4096

typedef struct _RS_VOLUME_JOB {
    WCHAR Root[4];
    DWORD SectorSize;
    UCHAR OriginalSector[RS_VOLUME_SECTOR_MAX];
    DWORD OriginalSerial;
    DWORD ReplacementSerial;
} RS_VOLUME_JOB;

int rs_volume_capture(
    const wchar_t* root,
    int allow_system_volume,
    RS_VOLUME_JOB* job,
    wchar_t* error,
    size_t error_capacity);

int rs_volume_apply(
    RS_VOLUME_JOB* job,
    DWORD replacement,
    wchar_t* error,
    size_t error_capacity);

int rs_volume_restore(
    RS_VOLUME_JOB* job,
    wchar_t* error,
    size_t error_capacity);

/* Returns zero when the root is invalid or GetVolumeInformationW fails. */
DWORD rs_volume_current_serial(const wchar_t* root);
/* Read-only raw NTFS boot-sector serial for verification; zero on failure. */
DWORD rs_volume_raw_serial(const wchar_t* root);

#ifdef __cplusplus
}
#endif

#endif
