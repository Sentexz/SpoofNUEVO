/* winid.c - Windows install identity.
 *
 * Lesson: MachineGuid, ProductId and the install timestamps describe the
 * installation, not the machine, and several are cached by WMI. Change the
 * value, keep related values consistent, then refresh the cache.
 */
#include "winid.h"
#include "state.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

#define RS_WINID_MAGIC 0x44494E57UL /* WNID */
#define RS_WINID_VERSION 1UL
#define RS_SQM_KEY L"SOFTWARE\\Microsoft\\SQMClient"
#define RS_CV_KEY L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion"

typedef struct _RS_WINID_FILE {
    ULONG Magic;
    ULONG Version;
    ULONG Size;
    ULONG Checksum;
    RS_WINID_STATE State;
} RS_WINID_FILE;

static const wchar_t* rs_key(int index)
{
    return index == 0 ? RS_SQM_KEY : RS_CV_KEY;
}

static const wchar_t* rs_name(int index)
{
    static const wchar_t* names[RS_WINID_COUNT] = {
        L"MachineId", L"InstallDate", L"InstallTime", L"DigitalProductId"
    };
    return names[index];
}

static ULONG rs_checksum(const void* data, size_t size)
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

static void rs_error(wchar_t* error, size_t capacity, const wchar_t* text)
{
    if (error && capacity)
        wcsncpy_s(error, capacity, text, _TRUNCATE);
}

int rs_winid_load(const wchar_t* path, RS_WINID_STATE* state)
{
    RS_WINID_FILE file;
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
    if (file.Magic != RS_WINID_MAGIC || file.Version != RS_WINID_VERSION ||
        file.Size != sizeof(file))
        return -1;
    checksum = file.Checksum;
    file.Checksum = 0;
    if (rs_checksum(&file, sizeof(file)) != checksum)
        return -1;
    *state = file.State;
    return 1;
}

int rs_winid_save(const wchar_t* path, const RS_WINID_STATE* state)
{
    RS_WINID_FILE file;
    wchar_t temporary[MAX_PATH * 2];
    HANDLE handle;
    DWORD written = 0;
    BOOL ok;
    if (!path || !state)
        return 0;
    ZeroMemory(&file, sizeof(file));
    file.Magic = RS_WINID_MAGIC;
    file.Version = RS_WINID_VERSION;
    file.Size = sizeof(file);
    file.State = *state;
    file.Checksum = rs_checksum(&file, sizeof(file));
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

static int rs_read_value(int index, RS_WINID_VALUE* value)
{
    HKEY key = NULL;
    LONG status;
    DWORD type = 0;
    DWORD size = RS_WINID_CAP;
    status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, rs_key(index), 0,
        KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (status != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, rs_name(index), NULL, &type,
        value->Data, &size);
    RegCloseKey(key);
    if (status == ERROR_FILE_NOT_FOUND) {
        value->Exists = 0;
        value->Type = REG_NONE;
        value->Size = 0;
        return 2;
    }
    if (status != ERROR_SUCCESS || size > RS_WINID_CAP)
        return 0;
    value->Exists = 1;
    value->Type = type;
    value->Size = size;
    return 1;
}

static void rs_make_guid(wchar_t output[39])
{
    static const wchar_t hex[] = L"0123456789abcdef";
    UCHAR bytes[16];
    size_t index;
    size_t position = 0;
    for (index = 0; index < 16; ++index)
        bytes[index] = (UCHAR)rs_random_u32();
    bytes[6] = (UCHAR)((bytes[6] & 0x0F) | 0x40);
    bytes[8] = (UCHAR)((bytes[8] & 0x3F) | 0x80);
    output[position++] = L'{';
    for (index = 0; index < 16; ++index) {
        if (index == 4 || index == 6 || index == 8 || index == 10)
            output[position++] = L'-';
        output[position++] = hex[bytes[index] >> 4];
        output[position++] = hex[bytes[index] & 15];
    }
    output[position++] = L'}';
    output[position] = 0;
}

int rs_winid_capture(RS_WINID_STATE* state, wchar_t* error,
    size_t error_capacity)
{
    ULONG index;
    FILETIME now_file;
    ULONGLONG now;
    ULONGLONG chosen;
    ULONGLONG install_file;
    DWORD install_unix;
    if (!state)
        return 0;
    if (state->Captured)
        return 1;
    ZeroMemory(state, sizeof(*state));
    for (index = 0; index < RS_WINID_COUNT; ++index) {
        if (rs_read_value(index, &state->Value[index]) == 0) {
            rs_error(error, error_capacity,
                L"Could not read a Windows identity value.");
            return 0;
        }
        state->Value[index].Captured = 1;
    }

    {
        wchar_t guid[39];
        RS_WINID_VALUE* value = &state->Value[0];
        rs_make_guid(guid);
        value->ReplacementSize = (DWORD)((wcslen(guid) + 1) * sizeof(WCHAR));
        memcpy(value->Replacement, guid, value->ReplacementSize);
    }

    GetSystemTimeAsFileTime(&now_file);
    now = ((ULONGLONG)now_file.dwHighDateTime << 32) | now_file.dwLowDateTime;
    chosen = now - ((ULONGLONG)(7 + (rs_random_u32() % 700)) * 864000000000ULL);
    install_file = chosen;
    install_unix = (DWORD)(chosen / 10000000ULL - 11644473600ULL);
    state->Value[1].ReplacementSize = sizeof(DWORD);
    memcpy(state->Value[1].Replacement, &install_unix, sizeof(DWORD));
    state->Value[2].ReplacementSize = sizeof(ULONGLONG);
    memcpy(state->Value[2].Replacement, &install_file, sizeof(ULONGLONG));

    {
        RS_WINID_VALUE* value = &state->Value[3];
        DWORD size = value->Size;
        DWORD offset;
        if (size < 16 || size > RS_WINID_CAP)
            size = 128;
        value->ReplacementSize = size;
        memcpy(value->Replacement, value->Data,
            value->Size < size ? value->Size : size);
        for (offset = 8; offset < size && offset < 80; ++offset)
            value->Replacement[offset] ^= (UCHAR)rs_random_u32();
    }
    state->Captured = 1;
    return 1;
}

static int rs_matches_value(int index, const UCHAR* data, DWORD size)
{
    RS_WINID_VALUE current;
    ZeroMemory(&current, sizeof(current));
    return rs_read_value(index, &current) == 1 &&
        current.Size == size &&
        (size == 0 || memcmp(current.Data, data, size) == 0);
}

static int rs_matches_original(int index, const RS_WINID_VALUE* expected)
{
    RS_WINID_VALUE current;
    ZeroMemory(&current, sizeof(current));
    if (!expected->Exists)
        return rs_read_value(index, &current) == 2;
    return rs_read_value(index, &current) == 1 &&
        current.Type == expected->Type && current.Size == expected->Size &&
        (current.Size == 0 ||
         memcmp(current.Data, expected->Data, current.Size) == 0);
}

static int rs_write_value(int index, const RS_WINID_VALUE* value,
    int replacement)
{
    HKEY key = NULL;
    LONG status;
    status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, rs_key(index), 0,
        KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (status != ERROR_SUCCESS)
        return 0;
    status = RegSetValueExW(key, rs_name(index), 0,
        replacement ? (index == 0 ? REG_SZ :
            index == 1 ? REG_DWORD :
            index == 2 ? REG_QWORD : REG_BINARY) : value->Type,
        replacement ? value->Replacement : value->Data,
        replacement ? value->ReplacementSize : value->Size);
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

int rs_winid_apply(RS_WINID_STATE* state, const wchar_t* path,
    wchar_t* error, size_t error_capacity)
{
    ULONG index;
    int failures = 0;
    for (index = 0; index < RS_WINID_COUNT; ++index) {
        RS_WINID_VALUE* value = &state->Value[index];
        if (!value->Captured || !value->ReplacementSize)
            continue;
        if (rs_matches_value(index, value->Replacement,
                value->ReplacementSize)) {
            value->Applied = 1;
            continue;
        }
        if (!rs_matches_original(index, value)) {
            fwprintf(stderr, L"  Windows identity value %ls changed; left unchanged.\n",
                rs_name(index));
            ++failures;
            continue;
        }
        if (!rs_write_value(index, value, 1) ||
            !rs_matches_value(index, value->Replacement,
                value->ReplacementSize)) {
            fwprintf(stderr, L"  Windows identity value %ls write failed.\n",
                rs_name(index));
            ++failures;
            continue;
        }
        value->Applied = 1;
    }
    if (!rs_winid_save(path, state))
        ++failures;
    if (failures)
        rs_error(error, error_capacity,
            L"One or more Windows identity values failed.");
    return failures;
}

int rs_winid_restore(RS_WINID_STATE* state, const wchar_t* path,
    wchar_t* error, size_t error_capacity)
{
    ULONG index;
    int failures = 0;
    for (index = 0; index < RS_WINID_COUNT; ++index) {
        RS_WINID_VALUE* value = &state->Value[index];
        if (!value->Applied || !value->ReplacementSize)
            continue;
        if (!rs_matches_value(index, value->Replacement,
                value->ReplacementSize)) {
            fwprintf(stderr, L"  Windows identity value %ls changed; left unchanged.\n",
                rs_name(index));
            ++failures;
            continue;
        }
        if (!rs_write_value(index, value, 0) ||
            !rs_matches_original(index, value)) {
            fwprintf(stderr, L"  Windows identity value %ls restore failed.\n",
                rs_name(index));
            ++failures;
            continue;
        }
        value->Applied = 0;
    }
    if (!rs_winid_save(path, state))
        ++failures;
    if (failures)
        rs_error(error, error_capacity,
            L"One or more Windows identity values failed to restore.");
    return failures;
}

int rs_winid_verify(const RS_WINID_STATE* state, int require_original)
{
    ULONG index;
    int failures = 0;
    for (index = 0; index < RS_WINID_COUNT; ++index) {
        const RS_WINID_VALUE* value = &state->Value[index];
        int spoofed;
        int original;
        if (!value->Captured || !value->ReplacementSize)
            continue;
        spoofed = rs_matches_value(index, value->Replacement,
            value->ReplacementSize);
        original = rs_matches_original(index, value);
        if (require_original ? original : spoofed)
            continue;
        ++failures;
    }
    return failures;
}

void rs_winid_print_scan(void)
{
    RS_WINID_VALUE sqm;
    RS_WINID_VALUE date;
    RS_WINID_VALUE time;
    wchar_t text[64];
    ZeroMemory(&sqm, sizeof(sqm));
    ZeroMemory(&date, sizeof(date));
    ZeroMemory(&time, sizeof(time));
    wprintf(L"Windows install identity:\n");
    if (rs_read_value(1, &date) == 1 && date.Size == sizeof(DWORD)) {
        time_t value = *(DWORD*)date.Data;
        struct tm tm_value;
        if (gmtime_s(&tm_value, &value) == 0)
            wcsftime(text, _countof(text), L"%Y-%m-%d %H:%M:%S UTC", &tm_value);
        else
            wcscpy_s(text, _countof(text), L"<invalid>");
        wprintf(L"  InstallDate: %ls\n", text);
    } else {
        wprintf(L"  InstallDate: <missing>\n");
    }
    if (rs_read_value(0, &sqm) == 1 && sqm.Size < RS_WINID_CAP) {
        wprintf(L"  SQM MachineId: %ls\n", (wchar_t*)sqm.Data);
    } else {
        wprintf(L"  SQM MachineId: <missing>\n");
    }
}
