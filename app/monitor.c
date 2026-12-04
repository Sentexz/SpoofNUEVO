/* monitor.c - EDID override.
 *
 * Lesson: an EDID replacement must keep a valid checksum and must be written to
 * EDID_OVERRIDE, not to the cache the display stack regenerates. The monitor
 * device restart is what makes Windows read it again.
 */
#include "monitor.h"
#include "state.h"

#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define RS_MONITOR_MAGIC 0x4B4E4F4DUL /* MONK */
#define RS_MONITOR_VERSION 1UL

typedef struct _RS_MONITOR_FILE {
    ULONG Magic;
    ULONG Version;
    ULONG Size;
    ULONG Checksum;
    ULONG Count;
    ULONG Pad;
    RS_MONITOR_STATE Items[RS_MONITOR_MAX];
} RS_MONITOR_FILE;

static ULONG rs_monitor_checksum(const void* data, size_t size)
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

static void rs_monitor_error(wchar_t* error, size_t capacity,
    const wchar_t* text)
{
    if (error && capacity)
        wcsncpy_s(error, capacity, text, _TRUNCATE);
}

int rs_monitor_load(const wchar_t* path, RS_MONITOR_STATE* items,
    ULONG* count)
{
    RS_MONITOR_FILE file;
    HANDLE handle;
    DWORD read = 0;
    LARGE_INTEGER size;
    ULONG checksum;
    if (!path || !items || !count)
        return -1;
    *count = 0;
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
    if (file.Magic != RS_MONITOR_MAGIC ||
        file.Version != RS_MONITOR_VERSION || file.Size != sizeof(file) ||
        file.Count > RS_MONITOR_MAX)
        return -1;
    checksum = file.Checksum;
    file.Checksum = 0;
    if (rs_monitor_checksum(&file, sizeof(file)) != checksum)
        return -1;
    memcpy(items, file.Items, file.Count * sizeof(RS_MONITOR_STATE));
    *count = file.Count;
    return 1;
}

int rs_monitor_save(const wchar_t* path, const RS_MONITOR_STATE* items,
    ULONG count)
{
    RS_MONITOR_FILE file;
    wchar_t temporary[MAX_PATH * 2];
    HANDLE handle;
    DWORD written = 0;
    BOOL ok;
    if (!path || !items || count > RS_MONITOR_MAX)
        return 0;
    ZeroMemory(&file, sizeof(file));
    file.Magic = RS_MONITOR_MAGIC;
    file.Version = RS_MONITOR_VERSION;
    file.Size = sizeof(file);
    file.Count = count;
    memcpy(file.Items, items, count * sizeof(RS_MONITOR_STATE));
    file.Checksum = rs_monitor_checksum(&file, sizeof(file));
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

static void rs_monitor_checksum_edid(UCHAR* edid)
{
    unsigned int sum = 0;
    int index;
    for (index = 0; index < 127; ++index)
        sum = (sum + edid[index]) & 0xFF;
    edid[127] = (UCHAR)(0U - sum);
}

static int rs_monitor_mutate(UCHAR* replacement, const UCHAR* original,
    DWORD size)
{
    UCHAR l1, l2, l3;
    ULONG serial = rs_random_u32();
    int index;
    if (size < 128 || size > RS_MONITOR_EDID_CAP)
        return 0;
    memcpy(replacement, original, size);
    l1 = (UCHAR)('A' + (rs_random_u32() % 26));
    l2 = (UCHAR)('A' + (rs_random_u32() % 26));
    l3 = (UCHAR)('A' + (rs_random_u32() % 26));
    replacement[8] = (UCHAR)((l1 << 2) | (l2 >> 3));
    replacement[9] = (UCHAR)((l2 << 5) | l3);
    replacement[10] = (UCHAR)(0x10 + (rs_random_u32() % 0xE0));
    replacement[11] = (UCHAR)(0x10 + (rs_random_u32() % 0xE0));
    replacement[12] = (UCHAR)(serial >> 24);
    replacement[13] = (UCHAR)(serial >> 16);
    replacement[14] = (UCHAR)(serial >> 8);
    replacement[15] = (UCHAR)serial;
    for (index = 0x36; index + 18 <= 0x80; ++index) {
        if (replacement[index] == 0 && replacement[index + 1] == 0 &&
            replacement[index + 2] == 0 && replacement[index + 3] == 0xFF) {
            static const char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
            int inner;
            for (inner = 0; inner < 13; ++inner) {
                replacement[index + 5 + inner] =
                    (UCHAR)alphabet[rs_random_u32() % 36];
            }
            break;
        }
    }
    for (index = 0x36; index + 18 <= 0x80; ++index) {
        if (replacement[index] == 0 && replacement[index + 1] == 0 &&
            replacement[index + 2] == 0 && replacement[index + 3] == 0xFC) {
            static const char name[] = "FELONIOUS\n   ";
            memcpy(replacement + index + 5, name, 13);
            break;
        }
    }
    rs_monitor_checksum_edid(replacement);
    return memcmp(replacement, original, size) != 0;
}

static DWORD rs_monitor_get_override(const wchar_t* parameters,
    UCHAR* data, DWORD capacity)
{
    HKEY key = NULL;
    WCHAR path[600];
    LONG status;
    DWORD type = 0;
    DWORD size = capacity;
    _snwprintf_s(path, _countof(path), _TRUNCATE, L"%s\\EDID_OVERRIDE",
        parameters);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, L"0", NULL, &type, data, &size);
    RegCloseKey(key);
    return status == ERROR_SUCCESS && type == REG_BINARY ? size : 0;
}

static DWORD rs_monitor_get_value(const wchar_t* path,
    const wchar_t* name, UCHAR* data, DWORD capacity)
{
    HKEY key = NULL;
    LONG status;
    DWORD type = 0;
    DWORD size = capacity;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, name, NULL, &type, data, &size);
    RegCloseKey(key);
    return status == ERROR_SUCCESS && type == REG_BINARY ? size : 0;
}

static int rs_monitor_set_value(const wchar_t* path, const wchar_t* name,
    const UCHAR* data, DWORD size, int create)
{
    HKEY key = NULL;
    LONG status;
    status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
        KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (status != ERROR_SUCCESS)
        return 0;
    if (create)
        status = RegSetValueExW(key, name, 0, REG_BINARY, data, size);
    else
        status = RegDeleteValueW(key, name);
    RegCloseKey(key);
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
}

static int rs_monitor_set_override(const RS_MONITOR_STATE* item,
    const UCHAR* data, DWORD size)
{
    HKEY key = NULL;
    LONG status;
    WCHAR path[600];
    _snwprintf_s(path, _countof(path), _TRUNCATE, L"%s\\EDID_OVERRIDE",
        item->KeyPath);
    status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0,
        KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, NULL, &key, NULL);
    if (status != ERROR_SUCCESS)
        return 0;
    status = RegSetValueExW(key, L"0", 0, REG_BINARY, data, size);
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

static int rs_monitor_restart(const wchar_t* instance)
{
    WCHAR command[1024];
    STARTUPINFOW startup;
    PROCESS_INFORMATION process;
    DWORD wait;
    DWORD code = 1;
    _snwprintf_s(command, _countof(command), _TRUNCATE,
        L"pnputil.exe /restart-device \"%ls\"", instance);
    ZeroMemory(&startup, sizeof(startup));
    ZeroMemory(&process, sizeof(process));
    startup.cb = sizeof(startup);
    if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
            NULL, NULL, &startup, &process))
        return 0;
    wait = WaitForSingleObject(process.hProcess, 30000);
    if (wait == WAIT_OBJECT_0)
        GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return wait == WAIT_OBJECT_0 && code == 0;
}

int rs_monitor_capture(RS_MONITOR_STATE* items, ULONG* count,
    wchar_t* error, size_t error_capacity)
{
    static const WCHAR root_name[] = L"SYSTEM\\CurrentControlSet\\Enum\\DISPLAY";
    HKEY root = NULL;
    DWORD vendor_index;
    *count = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, root_name, 0,
            KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_WOW64_64KEY,
            &root) != ERROR_SUCCESS) {
        rs_monitor_error(error, error_capacity,
            L"Could not open the display enumeration key.");
        return 0;
    }
    for (vendor_index = 0; *count < RS_MONITOR_MAX; ++vendor_index) {
        WCHAR vendor[128];
        DWORD vendor_length = _countof(vendor);
        HKEY vendor_key = NULL;
        DWORD instance_index;
        if (RegEnumKeyExW(root, vendor_index, vendor, &vendor_length,
                NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
            break;
        {
            WCHAR vendor_path[512];
            _snwprintf_s(vendor_path, _countof(vendor_path), _TRUNCATE,
                L"%s\\%s", root_name, vendor);
            if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, vendor_path, 0,
                    KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE |
                    KEY_WOW64_64KEY, &vendor_key) != ERROR_SUCCESS)
                continue;
        }
        for (instance_index = 0; *count < RS_MONITOR_MAX; ++instance_index) {
            WCHAR instance[256];
            DWORD instance_length = _countof(instance);
            WCHAR parameters[768];
            WCHAR instance_id[512];
            UCHAR edid[RS_MONITOR_EDID_CAP];
            UCHAR override_data[RS_MONITOR_EDID_CAP];
            DWORD edid_size;
            DWORD override_size;
            RS_MONITOR_STATE item;
            ULONG prior;
            if (RegEnumKeyExW(vendor_key, instance_index, instance,
                    &instance_length, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;
            _snwprintf_s(parameters, _countof(parameters), _TRUNCATE,
                L"%s\\%s\\%s\\Device Parameters", root_name, vendor, instance);
            edid_size = rs_monitor_get_value(parameters, L"EDID", edid,
                sizeof(edid));
            if (!edid_size)
                continue;
            ZeroMemory(&item, sizeof(item));
            item.EdidSize = edid_size;
            memcpy(item.Original, edid, edid_size);
            for (prior = 0; prior < *count; ++prior) {
                if (items[prior].EdidSize == edid_size &&
                    memcmp(items[prior].Original, edid, edid_size) == 0) {
                    memcpy(item.Replacement, items[prior].Replacement,
                        edid_size);
                    break;
                }
            }
            if (prior == *count &&
                !rs_monitor_mutate(item.Replacement, edid, edid_size))
                continue;
            _snwprintf_s(item.KeyPath, _countof(item.KeyPath), _TRUNCATE,
                L"%s", parameters);
            _snwprintf_s(instance_id, _countof(instance_id), _TRUNCATE,
                L"DISPLAY\\%s\\%s", vendor, instance);
            wcsncpy_s(item.Friendly, _countof(item.Friendly),
                instance_id, _TRUNCATE);
            override_size = rs_monitor_get_override(parameters,
                override_data, sizeof(override_data));
            if (override_size) {
                item.OverrideExists = 1;
                item.OverrideSize = override_size;
                memcpy(item.OverrideData, override_data, override_size);
            }
            item.Captured = 1;
            items[(*count)++] = item;
        }
        RegCloseKey(vendor_key);
    }
    RegCloseKey(root);
    if (!*count) {
        rs_monitor_error(error, error_capacity,
            L"No monitor EDID records were found.");
        return 0;
    }
    return 1;
}

static int rs_monitor_value_matches(const RS_MONITOR_STATE* item,
    const UCHAR* expected, DWORD size)
{
    UCHAR data[RS_MONITOR_EDID_CAP];
    DWORD got = rs_monitor_get_value(item->KeyPath, L"EDID", data,
        sizeof(data));
    return got == size && memcmp(data, expected, size) == 0;
}

static int rs_monitor_override_matches(const RS_MONITOR_STATE* item,
    const UCHAR* expected, DWORD size)
{
    UCHAR data[RS_MONITOR_EDID_CAP];
    DWORD got = rs_monitor_get_override(item->KeyPath, data, sizeof(data));
    return got == size && memcmp(data, expected, size) == 0;
}

int rs_monitor_apply(RS_MONITOR_STATE* items, ULONG count,
    const wchar_t* path, wchar_t* error, size_t error_capacity)
{
    ULONG index;
    int failures = 0;
    for (index = 0; index < count; ++index) {
        RS_MONITOR_STATE* item = &items[index];
        if (!item->Captured || item->Applied)
            continue;
        if (!rs_monitor_value_matches(item, item->Original,
                item->EdidSize)) {
            fwprintf(stderr, L"  Monitor %ls EDID changed; left unchanged.\n",
                item->Friendly);
            ++failures;
            continue;
        }
        if (!rs_monitor_set_value(item->KeyPath, L"EDID",
                item->Replacement, item->EdidSize, 1) ||
            !rs_monitor_set_override(item, item->Replacement,
                item->EdidSize) ||
            !rs_monitor_override_matches(item, item->Replacement,
                item->EdidSize)) {
            fwprintf(stderr, L"  Monitor %ls EDID write failed.\n",
                item->Friendly);
            ++failures;
            continue;
        }
        item->Applied = 1;
        if (!rs_monitor_save(path, items, count))
            ++failures;
        rs_monitor_restart(item->Friendly);
        /* monitor.sys can rewrite the EDID cache during restart. Put the
         * registry-facing value back after enumeration settles. */
        if (!rs_monitor_set_value(item->KeyPath, L"EDID",
                item->Replacement, item->EdidSize, 1) ||
            !rs_monitor_value_matches(item, item->Replacement,
                item->EdidSize)) {
            fwprintf(stderr, L"  Monitor %ls post-restart EDID write failed.\n",
                item->Friendly);
            ++failures;
            continue;
        }
        wprintf(L"  Monitor %ls: EDID override applied\n", item->Friendly);
    }
    if (failures)
        rs_monitor_error(error, error_capacity,
            L"One or more monitor EDIDs failed.");
    return failures;
}

int rs_monitor_restore(RS_MONITOR_STATE* items, ULONG count,
    const wchar_t* path, wchar_t* error, size_t error_capacity)
{
    ULONG index;
    int failures = 0;
    for (index = 0; index < count; ++index) {
        RS_MONITOR_STATE* item = &items[index];
        if (!item->Captured || !item->Applied)
            continue;
        if (!rs_monitor_override_matches(item, item->Replacement,
                item->EdidSize)) {
            fwprintf(stderr, L"  Monitor %ls override changed; left unchanged.\n",
                item->Friendly);
            ++failures;
            continue;
        }
        if (!rs_monitor_set_value(item->KeyPath, L"EDID",
                item->Original, item->EdidSize, 1) ||
            !rs_monitor_value_matches(item, item->Original,
                item->EdidSize)) {
            fwprintf(stderr, L"  Monitor %ls EDID restore failed.\n",
                item->Friendly);
            ++failures;
            continue;
        }
        if (item->OverrideExists)
            rs_monitor_set_override(item, item->OverrideData,
                item->OverrideSize);
        else {
            WCHAR override_path[600];
            _snwprintf_s(override_path, _countof(override_path), _TRUNCATE,
                L"%s\\EDID_OVERRIDE", item->KeyPath);
            RegDeleteKeyW(HKEY_LOCAL_MACHINE, override_path);
        }
        item->Applied = 0;
        rs_monitor_restart(item->Friendly);
        if (!rs_monitor_set_value(item->KeyPath, L"EDID",
                item->Original, item->EdidSize, 1) ||
            !rs_monitor_value_matches(item, item->Original,
                item->EdidSize)) {
            fwprintf(stderr, L"  Monitor %ls post-restart restore failed.\n",
                item->Friendly);
            ++failures;
        }
        if (!rs_monitor_save(path, items, count))
            ++failures;
        wprintf(L"  Monitor %ls: original EDID restored\n", item->Friendly);
    }
    if (failures)
        rs_monitor_error(error, error_capacity,
            L"One or more monitor EDIDs failed to restore.");
    return failures;
}

int rs_monitor_verify(const RS_MONITOR_STATE* items, ULONG count,
    int require_original)
{
    ULONG index;
    int failures = 0;
    for (index = 0; index < count; ++index) {
        const RS_MONITOR_STATE* item = &items[index];
        int spoofed;
        int original;
        if (!item->Captured)
            continue;
        spoofed = rs_monitor_override_matches(item, item->Replacement,
            item->EdidSize);
        original = rs_monitor_value_matches(item, item->Original,
            item->EdidSize) &&
            !rs_monitor_override_matches(item, item->Replacement,
                item->EdidSize);
        if (require_original ? original : spoofed)
            continue;
        ++failures;
    }
    return failures;
}

void rs_monitor_print_scan(void)
{
    RS_MONITOR_STATE items[RS_MONITOR_MAX];
    ULONG count = 0;
    ULONG index;
    wchar_t error[256];
    if (!rs_monitor_capture(items, &count, error, _countof(error))) {
        wprintf(L"Monitor EDID: <unavailable>\n");
        return;
    }
    wprintf(L"Monitor EDID records:\n");
    for (index = 0; index < count; ++index) {
        wprintf(L"  %ls (%lu bytes)\n", items[index].Friendly,
            items[index].EdidSize);
    }
}
