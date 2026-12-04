/* state.c - journals.
 *
 * Lesson: a journal is only useful if it is trustworthy. Each file carries a
 * magic value, a version, a length and a checksum; a file from another version
 * is re-captured rather than misread. Journals are flushed to disk before the
 * matching change is applied, so a crash cannot leave a change without a way
 * back.
 */
#include "state.h"
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#pragma comment(lib, "bcrypt.lib")

static const wchar_t* const kKeyPaths[RS_REGISTRY_COUNT] = {
    L"HARDWARE\\DESCRIPTION\\System\\BIOS",
    L"HARDWARE\\DESCRIPTION\\System\\BIOS",
    L"HARDWARE\\DESCRIPTION\\System\\BIOS",
    L"SOFTWARE\\Microsoft\\Cryptography",
    L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"
};

static const wchar_t* const kValueNames[RS_REGISTRY_COUNT] = {
    L"SystemSerialNumber",
    L"BaseBoardSerialNumber",
    L"ChassisSerialNumber",
    L"MachineGuid",
    L"ProductId"
};

static const wchar_t* const kLabels[RS_REGISTRY_COUNT] = {
    L"BIOS system serial",
    L"BIOS baseboard serial",
    L"BIOS chassis serial",
    L"MachineGuid",
    L"Windows ProductId"
};

void rs_set_error(wchar_t* error, size_t capacity, const wchar_t* format, ...)
{
    va_list args;
    if (!error || !capacity)
        return;
    va_start(args, format);
    _vsnwprintf_s(error, capacity, _TRUNCATE, format, args);
    va_end(args);
}

static UCHAR rs_random_byte(void)
{
    UCHAR Value = 0;
    if (BCryptGenRandom(NULL, &Value, sizeof(Value),
            BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        Value = (UCHAR)(GetTickCount() ^ GetCurrentProcessId());
    return Value;
}

void rs_random_text(char* output, size_t length)
{
    static const char Alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    size_t Index;
    for (Index = 0; Index < length; ++Index)
        output[Index] = Alphabet[rs_random_byte() % 36];
    output[length] = 0;
}

ULONG rs_random_u32(void)
{
    ULONG Value = ((ULONG)rs_random_byte() << 24) |
        ((ULONG)rs_random_byte() << 16) |
        ((ULONG)rs_random_byte() << 8) | (ULONG)rs_random_byte();
    return Value;
}

static ULONG rs_checksum(const RS_BACKUP* backup)
{
    const UCHAR* Bytes = (const UCHAR*)backup;
    ULONG Hash = 2166136261UL;
    size_t Index;
    for (Index = 0; Index < sizeof(*backup); ++Index) {
        Hash ^= Bytes[Index];
        Hash *= 16777619UL;
    }
    return Hash;
}

int rs_backup_load(const wchar_t* path, RS_BACKUP* backup)
{
    HANDLE File;
    DWORD Read = 0;
    ULONG Expected;
    LARGE_INTEGER Size;

    if (!path || !backup)
        return -1;
    ZeroMemory(backup, sizeof(*backup));
    File = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    if (!GetFileSizeEx(File, &Size) || Size.QuadPart != (LONGLONG)sizeof(*backup) ||
        !ReadFile(File, backup, (DWORD)sizeof(*backup), &Read, NULL) ||
        Read != sizeof(*backup)) {
        CloseHandle(File);
        ZeroMemory(backup, sizeof(*backup));
        return -1;
    }
    CloseHandle(File);
    if (backup->Magic != RS_BACKUP_MAGIC ||
        backup->Version != RS_BACKUP_VERSION ||
        backup->Size != sizeof(*backup)) {
        ZeroMemory(backup, sizeof(*backup));
        return -1;
    }
    Expected = backup->Checksum;
    backup->Checksum = 0;
    if (rs_checksum(backup) != Expected) {
        ZeroMemory(backup, sizeof(*backup));
        return -1;
    }
    backup->Checksum = Expected;
    return 1;
}

int rs_backup_save(const wchar_t* path, const RS_BACKUP* backup)
{
    RS_BACKUP Copy;
    wchar_t Temporary[MAX_PATH * 2];
    HANDLE File;
    DWORD Written = 0;
    BOOL Ok;

    if (!path || !backup)
        return 0;
    Copy = *backup;
    Copy.Magic = RS_BACKUP_MAGIC;
    Copy.Version = RS_BACKUP_VERSION;
    Copy.Size = sizeof(Copy);
    Copy.Checksum = 0;
    Copy.Checksum = rs_checksum(&Copy);

    _snwprintf_s(Temporary, _countof(Temporary), _TRUNCATE,
        L"%s.tmp.%lu", path, GetCurrentProcessId());
    File = CreateFileW(Temporary, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return 0;
    Ok = WriteFile(File, &Copy, (DWORD)sizeof(Copy), &Written, NULL) &&
        Written == sizeof(Copy) && FlushFileBuffers(File);
    CloseHandle(File);
    if (!Ok) {
        DeleteFileW(Temporary);
        return 0;
    }
    if (!MoveFileExW(Temporary, path,
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(Temporary);
        return 0;
    }
    return 1;
}

static int rs_read_value(int index, RS_REGISTRY_STATE* state)
{
    HKEY Key = NULL;
    LONG Status;
    DWORD Size = RS_REG_DATA_CAP;

    ZeroMemory(state, sizeof(*state));
    Status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, kKeyPaths[index], 0,
        KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key);
    if (Status == ERROR_FILE_NOT_FOUND) {
        state->Captured = 1;
        state->Exists = 0;
        return 1;
    }
    if (Status != ERROR_SUCCESS)
        return 0;

    Status = RegQueryValueExW(Key, kValueNames[index], NULL, &state->Type,
        state->Data, &Size);
    RegCloseKey(Key);
    if (Status == ERROR_FILE_NOT_FOUND) {
        state->Captured = 1;
        state->Exists = 0;
        state->Type = REG_NONE;
        state->DataSize = 0;
        return 1;
    }
    if (Status != ERROR_SUCCESS || Size > RS_REG_DATA_CAP)
        return 0;
    state->Captured = 1;
    state->Exists = 1;
    state->DataSize = Size;
    return 1;
}

int rs_registry_capture(int index, RS_REGISTRY_STATE* state)
{
    if (index < 0 || index >= RS_REGISTRY_COUNT || !state)
        return 0;
    if (state->Captured)
        return 1;
    return rs_read_value(index, state);
}

static wchar_t rs_random_wide(int digit_only)
{
    UCHAR Value;
    if (digit_only)
        return (wchar_t)(L'0' + rs_random_byte() % 10);
    Value = rs_random_byte() % 36;
    return (wchar_t)(Value < 10 ? L'0' + Value : L'A' + (Value - 10));
}

static int rs_make_guid(wchar_t* output, size_t capacity)
{
    UCHAR Bytes[16];
    int Index;
    static const wchar_t Hex[] = L"0123456789abcdef";
    size_t Position = 0;

    if (capacity < 37)
        return 0;
    for (Index = 0; Index < 16; ++Index)
        Bytes[Index] = rs_random_byte();
    Bytes[6] = (UCHAR)((Bytes[6] & 0x0F) | 0x40);
    Bytes[8] = (UCHAR)((Bytes[8] & 0x3F) | 0x80);
    for (Index = 0; Index < 16; ++Index) {
        if (Index == 4 || Index == 6 || Index == 8 || Index == 10)
            output[Position++] = L'-';
        output[Position++] = Hex[Bytes[Index] >> 4];
        output[Position++] = Hex[Bytes[Index] & 15];
    }
    output[Position] = 0;
    return Position == 36;
}

static int rs_make_new_bios_serial(wchar_t* output, size_t capacity)
{
    static const wchar_t Alphabet[] = L"0123456789ABCDEF";
    size_t Index;
    if (capacity < 13)
        return 0;
    for (Index = 0; Index < 12; ++Index)
        output[Index] = Alphabet[rs_random_byte() & 0x0F];
    output[12] = 0;
    return 1;
}

static int rs_make_replacement(int index, const wchar_t* original,
    wchar_t* output, size_t capacity)
{
    size_t Length = wcslen(original);
    size_t Index;

    if (!Length || Length + 1 > capacity)
        return 0;
    if (index == RS_REG_MACHINE_GUID && Length == 36 &&
        original[8] == L'-' && original[13] == L'-' &&
        original[18] == L'-' && original[23] == L'-')
        return rs_make_guid(output, capacity);

    for (Index = 0; Index < Length; ++Index) {
        wchar_t Value = original[Index];
        if (Value >= L'0' && Value <= L'9')
            output[Index] = rs_random_wide(index == RS_REG_PRODUCT_ID);
        else if ((Value >= L'A' && Value <= L'Z') ||
                 (Value >= L'a' && Value <= L'z')) {
            static const wchar_t Alphabet[] = L"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
            output[Index] = index == RS_REG_PRODUCT_ID ? Value :
                Alphabet[rs_random_byte() % 36];
        } else {
            output[Index] = Value;
        }
    }
    output[Length] = 0;
    return wcscmp(original, output) != 0;
}

static int rs_current_matches(int index, DWORD type, const UCHAR* data, DWORD size)
{
    RS_REGISTRY_STATE Current;
    if (!rs_read_value(index, &Current))
        return 0;
    if (!Current.Exists)
        return size == 0;
    return Current.Type == type && Current.DataSize == size &&
        (size == 0 || memcmp(Current.Data, data, size) == 0);
}

int rs_registry_prepare(int index, RS_REGISTRY_STATE* state,
    wchar_t* error, size_t error_capacity)
{
    wchar_t Original[RS_REG_DATA_CAP / sizeof(wchar_t)];
    wchar_t Replacement[RS_REG_DATA_CAP / sizeof(wchar_t)];
    DWORD Size;

    if (index < 0 || index >= RS_REGISTRY_COUNT || !state ||
        !rs_registry_capture(index, state)) {
        rs_set_error(error, error_capacity, L"Could not capture %s.", kLabels[index]);
        return 0;
    }
    if (state->AppliedSize)
        return 1; /* Retry the persisted pending replacement, never replace its journal. */
    if (!state->Exists && index >= RS_REG_SYSTEM_SERIAL &&
        index <= RS_REG_CHASSIS_SERIAL) {
        if (!rs_make_new_bios_serial(Replacement, _countof(Replacement))) {
            rs_set_error(error, error_capacity,
                L"Could not create a replacement for %s.", kLabels[index]);
            return 0;
        }
        Size = (DWORD)((wcslen(Replacement) + 1) * sizeof(wchar_t));
        memcpy(state->AppliedData, Replacement, Size);
        state->AppliedSize = Size;
        return 1;
    }
    if (!state->Exists || state->Type != REG_SZ || !state->DataSize)
        return 2;

    Size = state->DataSize / sizeof(wchar_t);
    if ((state->DataSize % sizeof(wchar_t)) != 0 ||
        Size == 0 || Size >= _countof(Original))
        return 2;
    memcpy(Original, state->Data, state->DataSize);
    Original[Size] = 0;
    if (!Original[0] || !rs_make_replacement(index, Original,
            Replacement, _countof(Replacement))) {
        rs_set_error(error, error_capacity,
            L"%s has an unsupported format; left unchanged.", kLabels[index]);
        return 2;
    }

    Size = (DWORD)((wcslen(Replacement) + 1) * sizeof(wchar_t));
    memcpy(state->AppliedData, Replacement, Size);
    state->AppliedSize = Size;
    return 1;
}

int rs_registry_spoof(int index, RS_REGISTRY_STATE* state,
    wchar_t* error, size_t error_capacity)
{
    HKEY Key = NULL;
    LONG Status;
    RS_REGISTRY_STATE Current;

    if (index < 0 || index >= RS_REGISTRY_COUNT || !state ||
        !state->Captured || !state->AppliedSize)
        return 2;
    if (!rs_read_value(index, &Current)) {
        rs_set_error(error, error_capacity, L"Could not revalidate %s before apply.",
            kLabels[index]);
        return 0;
    }
    if (Current.Exists && Current.Type == REG_SZ &&
        Current.DataSize == state->AppliedSize &&
        memcmp(Current.Data, state->AppliedData, Current.DataSize) == 0) {
        state->Applied = 1;
        return 1;
    }
    if (Current.Exists != state->Exists ||
        (Current.Exists && (Current.Type != state->Type ||
         Current.DataSize != state->DataSize ||
         (Current.DataSize &&
          memcmp(Current.Data, state->Data, Current.DataSize) != 0)))) {
        rs_set_error(error, error_capacity,
            L"%s no longer matches the captured original; left unchanged.",
            kLabels[index]);
        return 0;
    }

    Status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, kKeyPaths[index], 0,
        KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key);
    if (Status != ERROR_SUCCESS) {
        rs_set_error(error, error_capacity, L"Open %s failed (%ld).",
            kLabels[index], Status);
        return 0;
    }
    Status = RegSetValueExW(Key, kValueNames[index], 0, REG_SZ,
        state->AppliedData, state->AppliedSize);
    RegCloseKey(Key);
    if (Status != ERROR_SUCCESS) {
        rs_set_error(error, error_capacity, L"Write %s failed (%ld).",
            kLabels[index], Status);
        return 0;
    }

    /* The replacement was persisted by rs_registry_prepare before this write.
     * Keep the applied marker even if verification fails so restore can run. */
    state->Applied = 1;
    if (!rs_current_matches(index, REG_SZ, state->AppliedData,
            state->AppliedSize)) {
        rs_set_error(error, error_capacity, L"Verification failed for %s.",
            kLabels[index]);
        return 0;
    }
    return 1;
}

int rs_registry_restore(int index, RS_REGISTRY_STATE* state,
    wchar_t* error, size_t error_capacity)
{
    HKEY Key = NULL;
    LONG Status;
    RS_REGISTRY_STATE Current;

    if (index < 0 || index >= RS_REGISTRY_COUNT || !state ||
        !state->Captured || (!state->Applied && !state->AppliedSize))
        return 2;
    if (!rs_read_value(index, &Current)) {
        rs_set_error(error, error_capacity, L"Could not read %s before restore.",
            kLabels[index]);
        return 0;
    }
    if (Current.Exists == state->Exists &&
        (!Current.Exists ||
         (Current.Type == state->Type && Current.DataSize == state->DataSize &&
          (Current.DataSize == 0 ||
           memcmp(Current.Data, state->Data, Current.DataSize) == 0)))) {
        state->Applied = 0;
        state->AppliedSize = 0;
        ZeroMemory(state->AppliedData, sizeof(state->AppliedData));
        return 2;
    }
    if (!state->AppliedSize || !Current.Exists || Current.Type != REG_SZ ||
        Current.DataSize != state->AppliedSize ||
        memcmp(Current.Data, state->AppliedData, Current.DataSize) != 0) {
        rs_set_error(error, error_capacity,
            L"%s no longer matches the recorded spoof; refusing to overwrite an unexpected change.",
            kLabels[index]);
        return 0;
    }
    Status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, kKeyPaths[index], 0,
        KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, &Key);
    if (Status != ERROR_SUCCESS) {
        rs_set_error(error, error_capacity, L"Open %s for restore failed (%ld).",
            kLabels[index], Status);
        return 0;
    }
    if (state->Exists) {
        Status = RegSetValueExW(Key, kValueNames[index], 0, state->Type,
            state->Data, state->DataSize);
    } else {
        Status = RegDeleteValueW(Key, kValueNames[index]);
        if (Status == ERROR_FILE_NOT_FOUND)
            Status = ERROR_SUCCESS;
    }
    RegCloseKey(Key);
    if (Status != ERROR_SUCCESS) {
        rs_set_error(error, error_capacity, L"Restore %s failed (%ld).",
            kLabels[index], Status);
        return 0;
    }

    if (state->Exists) {
        if (!rs_current_matches(index, state->Type, state->Data, state->DataSize)) {
            rs_set_error(error, error_capacity, L"Restore verification failed for %s.",
                kLabels[index]);
            return 0;
        }
    } else {
        RS_REGISTRY_STATE After;
        if (!rs_read_value(index, &After) || After.Exists) {
            rs_set_error(error, error_capacity, L"%s still exists after restore.",
                kLabels[index]);
            return 0;
        }
    }
    state->Applied = 0;
    state->AppliedSize = 0;
    ZeroMemory(state->AppliedData, sizeof(state->AppliedData));
    return 1;
}

int rs_registry_compare(int index, const RS_REGISTRY_STATE* state)
{
    RS_REGISTRY_STATE Current;
    if (index < 0 || index >= RS_REGISTRY_COUNT || !state || !state->Captured ||
        !rs_read_value(index, &Current))
        return -2;
    if (state->AppliedSize && Current.Exists && Current.Type == REG_SZ &&
        Current.DataSize == state->AppliedSize &&
        memcmp(Current.Data, state->AppliedData, Current.DataSize) == 0)
        return 1;
    if (Current.Exists != state->Exists)
        return -1;
    if (!Current.Exists)
        return 0;
    if (Current.Type == state->Type && Current.DataSize == state->DataSize &&
        (Current.DataSize == 0 ||
         memcmp(Current.Data, state->Data, Current.DataSize) == 0))
        return 0;
    return -1;
}

void rs_registry_print(int index, const RS_REGISTRY_STATE* state,
    const wchar_t* prefix)
{
    RS_REGISTRY_STATE Current;
    UNREFERENCED_PARAMETER(state);
    if (!rs_read_value(index, &Current) || !Current.Exists) {
        wprintf(L"%s%s: <missing>\n", prefix, kLabels[index]);
        return;
    }
    if (Current.Type == REG_SZ && Current.DataSize < RS_REG_DATA_CAP) {
        wchar_t* Text = (wchar_t*)Current.Data;
        Text[Current.DataSize / sizeof(wchar_t)] = 0;
        wprintf(L"%s%s: %s\n", prefix, kLabels[index], Text);
    } else {
        wprintf(L"%s%s: <type %lu, %lu bytes>\n", prefix, kLabels[index],
            Current.Type, Current.DataSize);
    }
}
