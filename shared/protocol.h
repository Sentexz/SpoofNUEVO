/* Wire contract for the standalone spoofer driver. */
#ifndef FELONIOUS_PROTOCOL_H
#define FELONIOUS_PROTOCOL_H

#include "identity.h"

#define RS_PROTOCOL_VERSION 27UL
#define RS_PROBE_MAGIC     0x52535046UL /* RSPF */
#define RS_REPLY_MAGIC     0x5253504FUL /* RSPO */
#define RS_SERIAL_CAP      64UL
#define RS_MODEL_CAP       40UL
#define RS_REVISION_CAP    16UL
#define RS_MAX_DISKS       16UL
#define RS_SMBIOS_MAX      65536UL

#pragma pack(push, 1)

typedef struct _RS_PROBE_REQUEST {
    ULONG Key;
    ULONG Magic;
} RS_PROBE_REQUEST, *PRS_PROBE_REQUEST;

typedef struct _RS_PROBE_REPLY {
    ULONG Magic;
    ULONG Version;
} RS_PROBE_REPLY, *PRS_PROBE_REPLY;

typedef struct _RS_SERIAL_REQUEST {
    ULONG Key;
    ULONG Disk;
    CHAR  Serial[RS_SERIAL_CAP];
    CHAR  Model[RS_MODEL_CAP];
    CHAR  Revision[RS_REVISION_CAP];
} RS_SERIAL_REQUEST, *PRS_SERIAL_REQUEST;

typedef struct _RS_SMBIOS_PAIR {
    CHAR Current[RS_SERIAL_CAP];
    CHAR Replacement[RS_SERIAL_CAP];
} RS_SMBIOS_PAIR, *PRS_SMBIOS_PAIR;

#define RS_BIOS_BIOS_VENDOR          0
#define RS_BIOS_BIOS_VERSION         1
#define RS_BIOS_SYSTEM_MANUFACTURER  2
#define RS_BIOS_SYSTEM_PRODUCT       3
#define RS_BIOS_SYSTEM_VERSION       4
#define RS_BIOS_SYSTEM_SKU           5
#define RS_BIOS_SYSTEM_FAMILY        6
#define RS_BIOS_BOARD_MANUFACTURER   7
#define RS_BIOS_BOARD_PRODUCT        8
#define RS_BIOS_BOARD_VERSION        9
#define RS_BIOS_BOARD_ASSET_TAG      10
#define RS_BIOS_CHASSIS_MANUFACTURER 11
#define RS_BIOS_CHASSIS_VERSION      12
#define RS_BIOS_CHASSIS_ASSET_TAG    13
#define RS_BIOS_CPU_SOCKET           14
#define RS_BIOS_CPU_MANUFACTURER     15
#define RS_BIOS_CPU_VERSION          16
#define RS_BIOS_CPU_SERIAL           17
#define RS_BIOS_CPU_ASSET_TAG        18
#define RS_BIOS_CPU_PART_NUMBER      19
#define RS_BIOS_RAM0_LOCATOR         20
#define RS_BIOS_RAM0_BANK            21
#define RS_BIOS_RAM0_MANUFACTURER    22
#define RS_BIOS_RAM0_SERIAL          23
#define RS_BIOS_RAM0_ASSET_TAG       24
#define RS_BIOS_RAM0_PART_NUMBER     25
#define RS_BIOS_RAM1_LOCATOR         26
#define RS_BIOS_RAM1_BANK            27
#define RS_BIOS_RAM1_MANUFACTURER    28
#define RS_BIOS_RAM1_SERIAL          29
#define RS_BIOS_RAM1_ASSET_TAG       30
#define RS_BIOS_RAM1_PART_NUMBER     31
#define RS_BIOS_RAM2_LOCATOR         32
#define RS_BIOS_RAM2_BANK            33
#define RS_BIOS_RAM2_MANUFACTURER    34
#define RS_BIOS_RAM2_SERIAL          35
#define RS_BIOS_RAM2_ASSET_TAG       36
#define RS_BIOS_RAM2_PART_NUMBER     37
#define RS_BIOS_FIELD_COUNT          38

typedef struct _RS_SMBIOS_REQUEST {
    ULONG Key;
    ULONG Reserved;
    RS_SMBIOS_PAIR System;
    RS_SMBIOS_PAIR Board;
    RS_SMBIOS_PAIR Chassis;
    RS_SMBIOS_PAIR Identity[RS_BIOS_FIELD_COUNT];
    UCHAR SystemUuidCurrent[16];
    UCHAR SystemUuidReplacement[16];
    UCHAR TablePrefix[16];
    ULONG TablePrefixLength;
} RS_SMBIOS_REQUEST, *PRS_SMBIOS_REQUEST;

typedef struct _RS_SMBIOS_REPLY {
    ULONG FoundMask;
    ULONG AppliedMask;
} RS_SMBIOS_REPLY, *PRS_SMBIOS_REPLY;

typedef struct _RS_KEY_REQUEST {
    ULONG Key;
} RS_KEY_REQUEST, *PRS_KEY_REQUEST;

#define RS_MAX_NICS 16UL
#define RS_NIC_GUID_CAP 64UL

typedef struct _RS_NIC_ENTRY {
    WCHAR Guid[RS_NIC_GUID_CAP];
    UCHAR Mac[6];
    UCHAR Reserved[2];
} RS_NIC_ENTRY, *PRS_NIC_ENTRY;

typedef struct _RS_NIC_REQUEST {
    ULONG Key;
    ULONG Clear;
    ULONG Count;
    RS_NIC_ENTRY Entry[RS_MAX_NICS];
} RS_NIC_REQUEST, *PRS_NIC_REQUEST;

#define RS_GPU_FIELD_CHARS 64UL

typedef struct _RS_GPU_REQUEST {
    ULONG Key;
    ULONG Mode; /* 1 = report only, 2 = rewrite */
    WCHAR CurrentAdapter[RS_GPU_FIELD_CHARS];
    WCHAR ReplacementAdapter[RS_GPU_FIELD_CHARS];
    WCHAR CurrentBios[RS_GPU_FIELD_CHARS];
    WCHAR ReplacementBios[RS_GPU_FIELD_CHARS];
    WCHAR CurrentChip[RS_GPU_FIELD_CHARS];
} RS_GPU_REQUEST, *PRS_GPU_REQUEST;

typedef struct _RS_GPU_REPLY {
    ULONG Candidates;
    ULONG Paired;
    ULONG Patched;
    ULONG Skipped;
    ULONG Modules;
    ULONG_PTR FirstAddress;
    LONG LastStatus;
} RS_GPU_REPLY, *PRS_GPU_REPLY;

typedef struct _RS_STATUS_REPLY {
    ULONG Filters;
    ULONG ActiveSerials;
    ULONG AttachFailures;
    ULONG SmbiosTables;
    LONG  LastSmbiosStatus;
    ULONG Closed;
    ULONG Candidates;
    ULONG ValidTables;
    ULONG BigPoolCount;
    ULONG BigPoolStride;
    LONG  BigPoolStatus;
    LONG  ExtensionStatus;
    LONG  ImageStatus;
    ULONG BigPoolPages;
    ULONG PhysicalPages;
    LONG  PhysicalStatus;
    ULONG_PTR NtosBase;
    ULONG64 PhysicalVariable0;
    ULONG64 PhysicalValue0;
    ULONG64 PhysicalVariable1;
    ULONG64 PhysicalValue1;
    ULONG PhysicalAvailable0;
    ULONG PhysicalAvailable1;
    ULONG PhysicalLength0;
    ULONG PhysicalLength1;
    LONG  PhysicalMapStatus0;
    LONG  PhysicalMapStatus1;
    LONG  PhysicalValidate0;
    LONG  PhysicalValidate1;
    UCHAR PhysicalProbe0[32];
    UCHAR PhysicalProbe1[32];
    LONG  PhysicalResult0;
    LONG  PhysicalResult1;
    ULONG PhysicalFound0;
    ULONG PhysicalFound1;
    ULONG PhysicalApplied0;
    ULONG PhysicalApplied1;
    LONG  PhysicalWrite0;
    LONG  PhysicalWrite1;
    UCHAR PhysicalSystem0[RS_SERIAL_CAP];
    UCHAR PhysicalSystem1[RS_SERIAL_CAP];
    LONG  FirmwareHookStatus;
    ULONG FirmwareCalls;
    ULONG FirmwarePrefixMatches;
    ULONG FirmwareProvider;
    ULONG64 FirmwareBuffer;
    ULONG FirmwareBufferLength;
    ULONG NicFilters;
    ULONG NicAttachFailures;
    /* El bit de test signing en g_CiOptions.  El apply lo consulta para avisar
     * cuando la limpieza no pudo hacerse: sin ella EAC responde 30007 y el
     * sintoma no diria nada por si solo. */
    LONG  CiCleanStatus;
    ULONG CiActive;
} RS_STATUS_REPLY, *PRS_STATUS_REPLY;
#pragma pack(pop)

C_ASSERT(sizeof(RS_PROBE_REQUEST) == 8);
C_ASSERT(sizeof(RS_PROBE_REPLY) == 8);
C_ASSERT(sizeof(RS_SERIAL_REQUEST) == 128);
C_ASSERT(sizeof(RS_SMBIOS_PAIR) == 128);
C_ASSERT(sizeof(RS_SMBIOS_REQUEST) == 5308);
C_ASSERT(sizeof(RS_SMBIOS_REPLY) == 8);
C_ASSERT(sizeof(RS_KEY_REQUEST) == 4);
C_ASSERT(sizeof(RS_NIC_ENTRY) == 136);
C_ASSERT(sizeof(RS_NIC_REQUEST) == 2188);
C_ASSERT(sizeof(RS_GPU_REQUEST) == 648);
C_ASSERT(sizeof(RS_GPU_REPLY) == 32);
C_ASSERT(sizeof(RS_STATUS_REPLY) == 404);

#endif /* FELONIOUS_PROTOCOL_H */