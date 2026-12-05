/* bios.c - SMBIOS policy.
 *
 * Lesson: the driver knows how to patch a table; this module decides which
 * fields, which replacement, and what the original was. Verification compares
 * against the same table a checker reads, and reports the field by name when
 * something does not match.
 */
#include "bios.h"
#include "state.h"
#include "../shared/smbios_format.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#define RS_BIOS_MAGIC   0x534F4942UL /* BIOS */
#define RS_BIOS_VERSION 2UL
#define RS_BIOS_KEY L"HARDWARE\\DESCRIPTION\\System\\BIOS"
#define RS_CPU_KEY L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0"

typedef struct _RS_BIOS_FILE {
    ULONG Magic;
    ULONG Version;
    ULONG Size;
    ULONG Checksum;
    ULONG Pad;
    RS_BIOS_STATE State;
} RS_BIOS_FILE;

static const UCHAR kTypes[RS_BIOS_FIELD_COUNT] = {
    0, 0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3,
    4, 4, 4, 4, 4, 4,
    17, 17, 17, 17, 17, 17,
    17, 17, 17, 17, 17, 17,
    17, 17, 17, 17, 17, 17
};
static const UCHAR kOffsets[RS_BIOS_FIELD_COUNT] = {
    4, 5, 4, 5, 6, 0x19, 0x1A, 4, 5, 6, 8, 4, 6, 8,
    0x04, 0x07, 0x10, 0x20, 0x21, 0x22,
    0x10, 0x11, 0x17, 0x18, 0x19, 0x1A,
    0x10, 0x11, 0x17, 0x18, 0x19, 0x1A,
    0x10, 0x11, 0x17, 0x18, 0x19, 0x1A
};
static const UCHAR kInstances[RS_BIOS_FIELD_COUNT] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0,
    1, 1, 1, 1, 1, 1,
    2, 2, 2, 2, 2, 2
};
static const UCHAR kKeyIds[RS_BIOS_FIELD_COUNT] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    1, 1, 1, 1, 1, 1,
    0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0
};
static const wchar_t* const kNames[RS_BIOS_FIELD_COUNT] = {
    L"BIOSVendor", L"BIOSVersion", L"SystemManufacturer",
    L"SystemProductName", L"SystemVersion", L"SystemSKU",
    L"SystemFamily", L"BaseBoardManufacturer", L"BaseBoardProduct",
    L"BaseBoardVersion", L"BaseBoardAssetTag", L"ChassisManufacturer",
    L"ChassisVersion", L"ChassisAssetTag",
    L"ProcessorSocket", L"VendorIdentifier", L"ProcessorNameString",
    L"ProcessorSerialNumber", L"ProcessorAssetTag", L"ProcessorPartNumber",
    L"MemoryDevice0Locator", L"MemoryDevice0Bank",
    L"MemoryDevice0Manufacturer", L"MemoryDevice0Serial",
    L"MemoryDevice0AssetTag", L"MemoryDevice0PartNumber",
    L"MemoryDevice1Locator", L"MemoryDevice1Bank",
    L"MemoryDevice1Manufacturer", L"MemoryDevice1Serial",
    L"MemoryDevice1AssetTag", L"MemoryDevice1PartNumber",
    L"MemoryDevice2Locator", L"MemoryDevice2Bank",
    L"MemoryDevice2Manufacturer", L"MemoryDevice2Serial",
    L"MemoryDevice2AssetTag", L"MemoryDevice2PartNumber"
};

static const wchar_t* rs_bios_key(int index)
{
    return kKeyIds[index] ? RS_CPU_KEY : RS_BIOS_KEY;
}

static ULONG rs_bios_checksum(const void* data, size_t size)
{
    const UCHAR* bytes = (const UCHAR*)data;
    ULONG hash = 2166136261UL;
    size_t index;
    for (index = 0; index < size; ++index) {
        hash ^= bytes[index];
        hash *= 16777619UL;
    }
    return hash;
}

static void rs_bios_error(wchar_t* error, size_t capacity, const wchar_t* text)
{
    if (error && capacity)
        wcsncpy_s(error, capacity, text, _TRUNCATE);
}

int rs_bios_load(const wchar_t* path, RS_BIOS_STATE* state)
{
    RS_BIOS_FILE file;
    HANDLE handle;
    DWORD read = 0;
    LARGE_INTEGER size;
    ULONG checksum;

    if (!path || !state)
        return -1;
    ZeroMemory(state, sizeof(*state));
    handle = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (handle == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    if (!GetFileSizeEx(handle, &size) || size.QuadPart != sizeof(file) ||
        !ReadFile(handle, &file, sizeof(file), &read, NULL) ||
        read != sizeof(file)) {
        CloseHandle(handle);
        return -1;
    }
    CloseHandle(handle);
    if (file.Magic != RS_BIOS_MAGIC || file.Size != sizeof(file))
        return -1;
    if (file.Version != RS_BIOS_VERSION)
        return 0;
    checksum = file.Checksum;
    file.Checksum = 0;
    if (rs_bios_checksum(&file, sizeof(file)) != checksum)
        return -1;
    *state = file.State;
    return 1;
}

int rs_bios_save(const wchar_t* path, const RS_BIOS_STATE* state)
{
    RS_BIOS_FILE file;
    wchar_t temporary[MAX_PATH * 2];
    HANDLE handle;
    DWORD written = 0;
    BOOL ok;

    if (!path || !state)
        return 0;
    ZeroMemory(&file, sizeof(file));
    file.Magic = RS_BIOS_MAGIC;
    file.Version = RS_BIOS_VERSION;
    file.Size = sizeof(file);
    file.State = *state;
    file.Checksum = rs_bios_checksum(&file, sizeof(file));

    _snwprintf_s(temporary, _countof(temporary), _TRUNCATE,
        L"%s.tmp.%lu", path, GetCurrentProcessId());
    handle = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (handle == INVALID_HANDLE_VALUE)
        return 0;
    ok = WriteFile(handle, &file, sizeof(file), &written, NULL) &&
        written == sizeof(file) && FlushFileBuffers(handle);
    CloseHandle(handle);
    if (!ok) {
        DeleteFileW(temporary);
        return 0;
    }
    if (!MoveFileExW(temporary, path,
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary);
        return 0;
    }
    return 1;
}

static int rs_bios_same_shape(char output[RS_SERIAL_CAP],
    const char* original)
{
    size_t length = strlen(original);
    size_t index;

    if (!length || length >= RS_SERIAL_CAP)
        return 0;
    for (index = 0; index < length; ++index) {
        char value = original[index];
        if (value >= 'A' && value <= 'Z')
            value = (char)('A' + (rs_random_u32() % 26));
        else if (value >= 'a' && value <= 'z')
            value = (char)('A' + (rs_random_u32() % 26));
        else if (value >= '0' && value <= '9')
            value = (char)('0' + (rs_random_u32() % 10));
        output[index] = value;
    }
    output[length] = 0;
    return 1;
}

static void rs_bios_uuid(unsigned char output[16])
{
    ULONG index;
    for (index = 0; index < 16; index += 4) {
        ULONG value = rs_random_u32();
        output[index] = (unsigned char)value;
        output[index + 1] = (unsigned char)(value >> 8);
        output[index + 2] = (unsigned char)(value >> 16);
        output[index + 3] = (unsigned char)(value >> 24);
    }
    output[6] = (unsigned char)((output[6] & 0x0F) | 0x40);
    output[8] = (unsigned char)((output[8] & 0x3F) | 0x80);
}

static int rs_bios_read_reg(int index, DWORD* type, UCHAR* data,
    DWORD* size)
{
    HKEY key = NULL;
    LONG status;
    DWORD value_type = 0;
    DWORD value_size = 128;

    status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, rs_bios_key(index), 0,
        KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (status != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, kNames[index], NULL, &value_type,
        data, &value_size);
    RegCloseKey(key);
    if (status == ERROR_FILE_NOT_FOUND)
        return 2;
    if (status != ERROR_SUCCESS || value_type != REG_SZ || value_size > 128)
        return 0;
    *type = value_type;
    *size = value_size;
    return 1;
}

int rs_bios_capture(RS_BIOS_STATE* state, const void* table, size_t table_size,
    wchar_t* error, size_t error_capacity)
{
    ULONG index;
    int any = 0;

    if (!state)
        return 0;
    if (state->Captured)
        return 1;
    ZeroMemory(state, sizeof(*state));

    for (index = 0; index < RS_BIOS_FIELD_COUNT; ++index) {
        RS_BIOS_FIELD_STATE* field = &state->Field[index];
        int raw = rs_smbios_get_field_instance(table, table_size,
            kTypes[index], kOffsets[index], kInstances[index],
            field->RawCurrent, sizeof(field->RawCurrent));
        if (raw == 1 && field->RawCurrent[0]) {
            field->RawCaptured = 1;
            if (!rs_bios_same_shape(field->RawReplacement,
                    field->RawCurrent)) {
                rs_bios_error(error, error_capacity,
                    L"Could not create a BIOS replacement value.");
                ZeroMemory(state, sizeof(*state));
                return 0;
            }
            any = 1;
        }
        {
            DWORD type = 0;
            DWORD size = 0;
            UCHAR data[128];
            int reg = rs_bios_read_reg(index, &type, data, &size);
            if (reg == 1) {
                field->RegCaptured = 1;
                field->RegExists = 1;
                field->RegType = type;
                field->RegDataSize = size;
                if (size > 0 && size < sizeof(field->RegData)) {
                    size_t chars;
                    size_t offset;
                    memcpy(field->RegData, data, size);
                    chars = size / sizeof(WCHAR);
                    if (chars && data[(chars - 1) * 2] == 0 &&
                        chars <= RS_SERIAL_CAP) {
                        for (offset = 0; offset + 1 < chars; ++offset)
                            field->RegCurrent[offset] =
                                (char)data[offset * 2];
                        field->RegCurrent[offset] = 0;
                    }
                }
            } else if (reg == 2) {
                field->RegCaptured = 1;
                field->RegExists = 0;
            } else {
                continue;
            }
        }
        if (field->RegExists && field->RegCurrent[0]) {
            if (!rs_bios_same_shape(field->RegReplacement,
                    field->RegCurrent)) {
                rs_bios_error(error, error_capacity,
                    L"Could not create a BIOS registry replacement value.");
                ZeroMemory(state, sizeof(*state));
                return 0;
            }
        } else if (index >= RS_BIOS_CPU_SOCKET && field->RawCaptured) {
            strcpy_s(field->RegReplacement,
                sizeof(field->RegReplacement), field->RawReplacement);
        } else if (!field->RegExists && field->RawCaptured) {
            strcpy_s(field->RegReplacement,
                sizeof(field->RegReplacement), field->RawReplacement);
        }
    }

    {
        int uuid = rs_smbios_get_uuid(table, table_size,
            state->UuidCurrent);
        if (uuid == 1) {
            state->UuidCaptured = 1;
            rs_bios_uuid(state->UuidReplacement);
            any = 1;
        }
    }
    if (!any) {
        rs_bios_error(error, error_capacity,
            L"No supported SMBIOS identity fields were found.");
        ZeroMemory(state, sizeof(*state));
        return 0;
    }
    state->Captured = 1;
    return 1;
}

static int rs_bios_write_reg(int index, int create, const UCHAR* data,
    DWORD size)
{
    HKEY key = NULL;
    LONG status;
    status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, rs_bios_key(index), 0,
        KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (status != ERROR_SUCCESS)
        return 0;
    if (create)
        status = RegSetValueExW(key, kNames[index], 0, REG_SZ, data, size);
    else
        status = RegDeleteValueW(key, kNames[index]);
    RegCloseKey(key);
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
}

static int rs_bios_reg_matches(int index, int exists, const char* text)
{
    DWORD type = 0;
    DWORD size = 0;
    UCHAR data[128];
    int result = rs_bios_read_reg(index, &type, data, &size);
    WCHAR expected[RS_SERIAL_CAP];
    size_t length;
    size_t offset;

    if (!exists)
        return result == 2;
    if (result != 1)
        return 0;
    length = text ? strlen(text) : 0;
    for (offset = 0; offset <= length; ++offset)
        expected[offset] = (WCHAR)(UCHAR)text[offset];
    return size == (length + 1) * sizeof(WCHAR) &&
        memcmp(data, expected, size) == 0;
}

int rs_bios_apply_registry(RS_BIOS_STATE* state, wchar_t* error,
    size_t error_capacity)
{
    ULONG index;
    int failures = 0;

    for (index = 0; index < RS_BIOS_FIELD_COUNT; ++index) {
        RS_BIOS_FIELD_STATE* field = &state->Field[index];
        WCHAR data[RS_SERIAL_CAP];
        size_t length;
        size_t offset;
        DWORD size;
        if (!field->RegCaptured || !field->RegReplacement[0])
            continue;
        if (rs_bios_reg_matches(index, 1, field->RegReplacement)) {
            field->RegApplied = 1;
            continue;
        }
        if (!field->RegExists) {
            if (!rs_bios_reg_matches(index, 0, NULL)) {
                fwprintf(stderr, L"  BIOS %ls registry value changed; left unchanged.\n",
                    kNames[index]);
                ++failures;
                continue;
            }
        } else if (!rs_bios_reg_matches(index, 1, field->RegCurrent)) {
            fwprintf(stderr, L"  BIOS %ls registry value changed; left unchanged.\n",
                kNames[index]);
            ++failures;
            continue;
        }
        length = strlen(field->RegReplacement);
        for (offset = 0; offset <= length; ++offset)
            data[offset] = (WCHAR)(UCHAR)field->RegReplacement[offset];
        size = (DWORD)((length + 1) * sizeof(WCHAR));
        if (!rs_bios_write_reg(index, 1, (UCHAR*)data, size) ||
            !rs_bios_reg_matches(index, 1, field->RegReplacement)) {
            fwprintf(stderr, L"  BIOS %ls registry write failed.\n",
                kNames[index]);
            ++failures;
            continue;
        }
        field->RegApplied = 1;
    }
    if (failures)
        rs_bios_error(error, error_capacity,
            L"One or more BIOS registry identity values failed.");
    return failures;
}

/* The values under HARDWARE\DESCRIPTION are rebuilt from the firmware table at
 * every boot, so they are frequently already original even though the journal
 * still marks them applied. Anything already original is therefore accepted and
 * cleared, and the recorded original is written only when the live value is not
 * it; requiring the spoofed value first would leave every rebuilt value behind
 * with a false "changed" notice. */
int rs_bios_restore_registry(RS_BIOS_STATE* state, wchar_t* error,
    size_t error_capacity)
{
    ULONG index;
    int failures = 0;

    for (index = 0; index < RS_BIOS_FIELD_COUNT; ++index) {
        RS_BIOS_FIELD_STATE* field = &state->Field[index];
        UCHAR data[sizeof(field->RegData)];
        DWORD size;
        if (!field->RegCaptured)
            continue;

        if (field->RegExists ?
                rs_bios_reg_matches(index, 1, field->RegCurrent) :
                rs_bios_reg_matches(index, 0, NULL)) {
            field->RegApplied = 0;
            continue;
        }

        if (!field->RegExists) {
            if (!rs_bios_write_reg(index, 0, NULL, 0) ||
                !rs_bios_reg_matches(index, 0, NULL)) {
                fwprintf(stderr, L"  BIOS %ls restore failed.\n",
                    kNames[index]);
                ++failures;
                continue;
            }
            field->RegApplied = 0;
            continue;
        }

        size = field->RegDataSize;
        if (size == 0 || size > sizeof(field->RegData)) {
            size_t length = strlen(field->RegCurrent);
            size_t offset;
            if (length + 1 > sizeof(data) / sizeof(WCHAR)) {
                fwprintf(stderr, L"  BIOS %ls restore failed.\n",
                    kNames[index]);
                ++failures;
                continue;
            }
            for (offset = 0; offset <= length; ++offset)
                ((WCHAR*)data)[offset] =
                    (WCHAR)(UCHAR)field->RegCurrent[offset];
            size = (DWORD)((length + 1) * sizeof(WCHAR));
        } else {
            memcpy(data, field->RegData, size);
        }

        if (!rs_bios_write_reg(index, 1, data, size) ||
            !rs_bios_reg_matches(index, 1, field->RegCurrent)) {
            fwprintf(stderr, L"  BIOS %ls restore failed.\n", kNames[index]);
            ++failures;
            continue;
        }
        field->RegApplied = 0;
    }
    if (failures)
        rs_bios_error(error, error_capacity,
            L"One or more BIOS registry identity values failed to restore.");
    return failures;
}

int rs_bios_verify_registry(const RS_BIOS_STATE* state, int require_original,
    wchar_t* error, size_t error_capacity)
{
    ULONG index;
    int failures = 0;

    for (index = 0; index < RS_BIOS_FIELD_COUNT; ++index) {
        const RS_BIOS_FIELD_STATE* field = &state->Field[index];
        int spoofed;
        int original;
        if (!field->RegCaptured || !field->RegReplacement[0])
            continue;
        spoofed = rs_bios_reg_matches(index, 1, field->RegReplacement);
        original = field->RegExists ?
            rs_bios_reg_matches(index, 1, field->RegCurrent) :
            rs_bios_reg_matches(index, 0, NULL);
        if (spoofed && !require_original)
            continue;
        if (original && require_original)
            continue;
        fwprintf(stderr, L"  BIOS registry %ls did not verify.\n",
            kNames[index]);
        ++failures;
    }
    if (failures)
        rs_bios_error(error, error_capacity,
            L"One or more BIOS registry identity values did not verify.");
    return failures;
}

int rs_bios_verify_raw(const RS_BIOS_STATE* state, const void* table,
    size_t table_size, int require_original, wchar_t* error,
    size_t error_capacity)
{
    ULONG index;
    int failures = 0;

    for (index = 0; index < RS_BIOS_FIELD_COUNT; ++index) {
        const RS_BIOS_FIELD_STATE* field = &state->Field[index];
        char current[RS_SERIAL_CAP];
        const char* expected;
        if (!field->RawCaptured || !field->RawReplacement[0])
            continue;
        if (rs_smbios_get_field_instance(table, table_size, kTypes[index],
                kOffsets[index], kInstances[index], current,
                sizeof(current)) != 1) {
            ++failures;
            continue;
        }
        expected = require_original ? field->RawCurrent :
            field->RawReplacement;
        if (strcmp(current, expected) != 0) {
            fwprintf(stderr, L"    field %ls: current=[%S] expected=[%S]\n",
                kNames[index], current, expected);
            ++failures;
        }
    }
    if (state->UuidCaptured) {
        UCHAR current[16];
        const UCHAR* expected = require_original ?
            state->UuidCurrent : state->UuidReplacement;
        if (rs_smbios_get_uuid(table, table_size, current) != 1) {
            fwprintf(stderr, L"    uuid: not present in the firmware table\n");
            ++failures;
        } else if (memcmp(current, expected, 16) != 0) {
            fwprintf(stderr,
                L"    uuid: current=%02X%02X%02X%02X-%02X%02X-%02X%02X expected=%02X%02X%02X%02X-%02X%02X-%02X%02X\n",
                current[0], current[1], current[2], current[3], current[4],
                current[5], current[6], current[7], expected[0], expected[1],
                expected[2], expected[3], expected[4], expected[5],
                expected[6], expected[7]);
            ++failures;
        }
    }
    if (failures)
        rs_bios_error(error, error_capacity,
            L"One or more SMBIOS identity values did not verify.");
    return failures;
}

/* True when a journaled original no longer matches the live table and the live
 * value is not the recorded replacement either: the machine changed since the
 * journal was written, so applying against it would fail to verify. */
int rs_bios_check_drift(const RS_BIOS_STATE* state, const void* table,
    size_t table_size)
{
    ULONG index;
    int drifted = 0;

    for (index = 0; index < RS_BIOS_FIELD_COUNT; ++index) {
        const RS_BIOS_FIELD_STATE* field = &state->Field[index];
        char current[RS_SERIAL_CAP];
        if (!field->RawCaptured || !field->RawCurrent[0])
            continue;
        if (rs_smbios_get_field_instance(table, table_size, kTypes[index],
                kOffsets[index], kInstances[index], current,
                sizeof(current)) != 1)
            continue;
        if (strcmp(current, field->RawCurrent) != 0 &&
            strcmp(current, field->RawReplacement) != 0) {
            fwprintf(stderr,
                L"  journal drift: %ls is [%S], recorded original [%S]\n",
                kNames[index], current, field->RawCurrent);
            ++drifted;
        }
    }
    if (state->UuidCaptured) {
        UCHAR current[16];
        if (rs_smbios_get_uuid(table, table_size, current) == 1 &&
            memcmp(current, state->UuidCurrent, 16) != 0 &&
            memcmp(current, state->UuidReplacement, 16) != 0) {
            fwprintf(stderr,
                L"  journal drift: system UUID differs from the recorded original\n");
            ++drifted;
        }
    }
    return drifted;
}

void rs_bios_fill_request(const RS_BIOS_STATE* state,
    RS_SMBIOS_REQUEST* request, int restore)
{
    ULONG index;
    if (!state || !request)
        return;
    for (index = 0; index < RS_BIOS_FIELD_COUNT; ++index) {
        const RS_BIOS_FIELD_STATE* field = &state->Field[index];
        if (!field->RawCaptured || !field->RawReplacement[0])
            continue;
        strcpy_s(request->Identity[index].Current,
            sizeof(request->Identity[index].Current),
            restore ? field->RawReplacement : field->RawCurrent);
        strcpy_s(request->Identity[index].Replacement,
            sizeof(request->Identity[index].Replacement),
            restore ? field->RawCurrent : field->RawReplacement);
    }
    if (state->UuidCaptured) {
        memcpy(request->SystemUuidCurrent,
            restore ? state->UuidReplacement : state->UuidCurrent, 16);
        memcpy(request->SystemUuidReplacement,
            restore ? state->UuidCurrent : state->UuidReplacement, 16);
    }
}

int rs_bios_has_smbios(const RS_BIOS_STATE* state)
{
    ULONG index;
    if (!state)
        return 0;
    if (state->UuidCaptured)
        return 1;
    for (index = 0; index < RS_BIOS_FIELD_COUNT; ++index) {
        if (state->Field[index].RawCaptured &&
            state->Field[index].RawReplacement[0])
            return 1;
    }
    return 0;
}