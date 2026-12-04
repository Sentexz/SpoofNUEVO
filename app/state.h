#ifndef FELONIOUS_STATE_H
#define FELONIOUS_STATE_H

#include <windows.h>
#include "../shared/protocol.h"
#include "volume.h"

#define RS_BACKUP_MAGIC   0x5253424BUL /* RSBK */
#define RS_BACKUP_VERSION 2UL
#define RS_REGISTRY_COUNT 5
#define RS_REG_DATA_CAP 512

#define RS_REG_SYSTEM_SERIAL 0
#define RS_REG_BOARD_SERIAL  1
#define RS_REG_CHASSIS_SERIAL 2
#define RS_REG_MACHINE_GUID  3
#define RS_REG_PRODUCT_ID    4

typedef struct _RS_REGISTRY_STATE {
    ULONG Captured;
    ULONG Exists;
    ULONG Applied;
    DWORD Type;
    DWORD DataSize;
    DWORD AppliedSize;
    UCHAR Data[RS_REG_DATA_CAP];
    UCHAR AppliedData[RS_REG_DATA_CAP];
} RS_REGISTRY_STATE;

typedef struct _RS_DISK_STATE {
    ULONG Captured;
    ULONG Attempted;
    ULONG Applied;
    CHAR Original[RS_SERIAL_CAP];
    CHAR Replacement[RS_SERIAL_CAP];
    CHAR OriginalModel[RS_MODEL_CAP];
    CHAR ReplacementModel[RS_MODEL_CAP];
    CHAR OriginalRevision[RS_REVISION_CAP];
    CHAR ReplacementRevision[RS_REVISION_CAP];
} RS_DISK_STATE;

typedef struct _RS_FIRMWARE_STATE {
    ULONG Captured;
    ULONG Attempted;
    ULONG AppliedMask;
    RS_SMBIOS_PAIR System;
    RS_SMBIOS_PAIR Board;
    RS_SMBIOS_PAIR Chassis;
} RS_FIRMWARE_STATE;

typedef struct _RS_VOLUME_STATE {
    ULONG Captured;
    ULONG Applied;
    RS_VOLUME_JOB Job;
} RS_VOLUME_STATE;

typedef struct _RS_BACKUP {
    ULONG Magic;
    ULONG Version;
    ULONG Size;
    ULONG Checksum;
    RS_REGISTRY_STATE Registry[RS_REGISTRY_COUNT];
    RS_DISK_STATE Disks[RS_MAX_DISKS];
    RS_FIRMWARE_STATE Firmware;
    RS_VOLUME_STATE Volume;
} RS_BACKUP;

int rs_backup_load(const wchar_t* path, RS_BACKUP* backup);
int rs_backup_save(const wchar_t* path, const RS_BACKUP* backup);

int rs_registry_capture(int index, RS_REGISTRY_STATE* state);
int rs_registry_prepare(int index, RS_REGISTRY_STATE* state,
    wchar_t* error, size_t error_capacity);
int rs_registry_spoof(int index, RS_REGISTRY_STATE* state,
    wchar_t* error, size_t error_capacity);
int rs_registry_restore(int index, RS_REGISTRY_STATE* state,
    wchar_t* error, size_t error_capacity);
int rs_registry_compare(int index, const RS_REGISTRY_STATE* state);
void rs_registry_print(int index, const RS_REGISTRY_STATE* state,
    const wchar_t* prefix);

void rs_random_text(char* output, size_t length);
ULONG rs_random_u32(void);
void rs_set_error(wchar_t* error, size_t capacity, const wchar_t* format, ...);

#endif /* FELONIOUS_STATE_H */
