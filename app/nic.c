/* nic.c - network identity.
 *
 * Lesson: the MAC is only part of it. A checker also reads the interface name
 * and the device description, and a restart is required for both. The restart
 * must resolve the adapter's current name from its GUID, because the name may
 * already have been replaced.
 */
#include "nic.h"
#include "nicfilt.h"
#include "state.h"
#include "transport.h"

#include <winsock2.h>
#include <iphlpapi.h>
#include <setupapi.h>
#include <devguid.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#ifndef IF_TYPE_ETHERNET_CSMACD
#define IF_TYPE_ETHERNET_CSMACD 6
#endif
#ifndef IF_TYPE_IEEE80211
#define IF_TYPE_IEEE80211 71
#endif

#define RS_NIC_MAGIC   0x4B4E5352UL /* RSNK */
#define RS_NIC_VERSION 2UL
#define RS_NIC_CLASS L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e972-e325-11ce-bfc1-08002be10318}"

typedef struct _RS_NIC_FILE {
    ULONG Magic;
    ULONG Version;
    ULONG Size;
    ULONG Checksum;
    ULONG Count;
    ULONG Pad;
    RS_NIC_STATE Items[RS_NIC_MAX];
} RS_NIC_FILE;

typedef struct _RS_ACTIVE_NIC {
    WCHAR Guid[64];
    WCHAR Friendly[256];
    CHAR Mac[13];
    IF_OPER_STATUS Status;
} RS_ACTIVE_NIC;

static ULONG rs_nic_checksum(const void* data, size_t size)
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

static void rs_nic_error(wchar_t* error, size_t capacity, const wchar_t* text)
{
    if (error && capacity)
        wcsncpy_s(error, capacity, text, _TRUNCATE);
}

static void rs_nic_win32_error(wchar_t* error, size_t capacity,
    const wchar_t* operation, DWORD code)
{
    if (error && capacity)
        _snwprintf_s(error, capacity, _TRUNCATE,
            L"%ls (Win32 error %lu)", operation, code);
}

int rs_nic_load(const wchar_t* path, RS_NIC_STATE* items, ULONG* count)
{
    RS_NIC_FILE File;
    HANDLE handle;
    DWORD read = 0;
    LARGE_INTEGER size;
    ULONG expected;

    if (!path || !items || !count)
        return -1;
    *count = 0;
    handle = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (handle == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    if (!GetFileSizeEx(handle, &size) || size.QuadPart != sizeof(File) ||
        !ReadFile(handle, &File, sizeof(File), &read, NULL) ||
        read != sizeof(File)) {
        CloseHandle(handle);
        return -1;
    }
    CloseHandle(handle);
    if (File.Magic != RS_NIC_MAGIC || File.Version != RS_NIC_VERSION ||
        File.Size != sizeof(File) || File.Count > RS_NIC_MAX)
        return -1;
    expected = File.Checksum;
    File.Checksum = 0;
    if (rs_nic_checksum(&File, sizeof(File)) != expected)
        return -1;
    memcpy(items, File.Items, File.Count * sizeof(RS_NIC_STATE));
    *count = File.Count;
    return 1;
}

int rs_nic_save(const wchar_t* path, const RS_NIC_STATE* items, ULONG count)
{
    RS_NIC_FILE File;
    wchar_t temporary[MAX_PATH * 2];
    HANDLE handle;
    DWORD written = 0;
    BOOL ok;

    if (!path || !items || count > RS_NIC_MAX)
        return 0;
    ZeroMemory(&File, sizeof(File));
    File.Magic = RS_NIC_MAGIC;
    File.Version = RS_NIC_VERSION;
    File.Size = sizeof(File);
    File.Count = count;
    memcpy(File.Items, items, count * sizeof(RS_NIC_STATE));
    File.Checksum = rs_nic_checksum(&File, sizeof(File));

    _snwprintf_s(temporary, _countof(temporary), _TRUNCATE,
        L"%s.tmp.%lu", path, GetCurrentProcessId());
    handle = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (handle == INVALID_HANDLE_VALUE)
        return 0;
    ok = WriteFile(handle, &File, sizeof(File), &written, NULL) &&
        written == sizeof(File) && FlushFileBuffers(handle);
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

static int rs_nic_active(RS_ACTIVE_NIC* items, ULONG* count,
    wchar_t* error, size_t error_capacity)
{
    ULONG size = 16384;
    ULONG attempt;
    PIP_ADAPTER_ADDRESSES addresses = NULL;
    PIP_ADAPTER_ADDRESSES current;
    DWORD result = ERROR_BUFFER_OVERFLOW;

    *count = 0;
    for (attempt = 0; attempt < 4; ++attempt) {
        addresses = (PIP_ADAPTER_ADDRESSES)malloc(size);
        if (!addresses) {
            rs_nic_error(error, error_capacity, L"Out of memory enumerating adapters.");
            return 0;
        }
        result = GetAdaptersAddresses(AF_UNSPEC,
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
            GAA_FLAG_SKIP_DNS_SERVER, NULL, addresses, &size);
        if (result != ERROR_BUFFER_OVERFLOW)
            break;
        free(addresses);
        addresses = NULL;
    }
    if (result != NO_ERROR || !addresses) {
        rs_nic_win32_error(error, error_capacity,
            L"Could not enumerate network adapters", result);
        free(addresses);
        return 0;
    }

    for (current = addresses; current && *count < RS_NIC_MAX;
         current = current->Next) {
        ULONG index;
        if (current->OperStatus != IfOperStatusUp ||
            current->PhysicalAddressLength != 6 ||
            (current->IfType != IF_TYPE_ETHERNET_CSMACD &&
             current->IfType != IF_TYPE_IEEE80211))
            continue;
        ZeroMemory(&items[*count], sizeof(items[*count]));
        if (!current->AdapterName ||
            !MultiByteToWideChar(CP_ACP, 0, current->AdapterName, -1,
                items[*count].Guid, _countof(items[*count].Guid)))
            continue;
        if (current->FriendlyName)
            wcsncpy_s(items[*count].Friendly,
                _countof(items[*count].Friendly), current->FriendlyName,
                _TRUNCATE);
        for (index = 0; index < 6; ++index) {
            static const char hex[] = "0123456789ABCDEF";
            items[*count].Mac[index * 2] = hex[current->PhysicalAddress[index] >> 4];
            items[*count].Mac[index * 2 + 1] =
                hex[current->PhysicalAddress[index] & 15];
        }
        items[*count].Mac[12] = 0;
        items[*count].Status = current->OperStatus;
        ++*count;
    }
    free(addresses);
    if (!*count) {
        rs_nic_error(error, error_capacity,
            L"No active Ethernet or Wi-Fi adapters were found.");
        return 0;
    }
    return 1;
}

static int rs_nic_find_key(const wchar_t* guid,
    wchar_t* key_path, size_t key_capacity)
{
    HKEY root = NULL;
    DWORD index;
    LONG status;

    status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, RS_NIC_CLASS, 0,
        KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_WOW64_64KEY, &root);
    if (status != ERROR_SUCCESS)
        return 0;

    for (index = 0; ; ++index) {
        WCHAR subkey[256];
        DWORD subkey_length = _countof(subkey);
        HKEY key = NULL;
        WCHAR value[64];
        DWORD value_length = sizeof(value);
        DWORD type = 0;

        status = RegEnumKeyExW(root, index, subkey, &subkey_length,
            NULL, NULL, NULL, NULL);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status != ERROR_SUCCESS)
            continue;
        status = RegOpenKeyExW(root, subkey, 0,
            KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY, &key);
        if (status != ERROR_SUCCESS)
            continue;
        status = RegQueryValueExW(key, L"NetCfgInstanceId", NULL, &type,
            (BYTE*)value, &value_length);
        RegCloseKey(key);
        if (status == ERROR_SUCCESS && type == REG_SZ &&
            _wcsicmp(value, guid) == 0) {
            _snwprintf_s(key_path, key_capacity, _TRUNCATE,
                L"%s\\%s", RS_NIC_CLASS, subkey);
            RegCloseKey(root);
            return 1;
        }
    }
    RegCloseKey(root);
    return 0;
}

static int rs_nic_read_value(const RS_NIC_STATE* item)
{
    HKEY key = NULL;
    LONG status;
    DWORD type = 0;
    DWORD size = RS_NIC_DATA_CAP;
    UCHAR data[RS_NIC_DATA_CAP];

    status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, item->KeyPath, 0,
        KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (status != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, L"NetworkAddress", NULL, &type,
        data, &size);
    RegCloseKey(key);
    if (status == ERROR_FILE_NOT_FOUND)
        return 2;
    if (status != ERROR_SUCCESS || size > RS_NIC_DATA_CAP)
        return 0;
    if (type != REG_SZ)
        return 0;
    return 1;
}

static int rs_nic_value_matches(const RS_NIC_STATE* item, int* exists)
{
    HKEY key = NULL;
    LONG status;
    DWORD type = 0;
    DWORD size = RS_NIC_DATA_CAP;
    UCHAR data[RS_NIC_DATA_CAP];

    status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, item->KeyPath, 0,
        KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (status != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, L"NetworkAddress", NULL, &type,
        data, &size);
    RegCloseKey(key);
    if (status == ERROR_FILE_NOT_FOUND) {
        *exists = 0;
        return !item->Exists;
    }
    if (status != ERROR_SUCCESS || type != item->Type ||
        size != item->DataSize)
        return 0;
    *exists = 1;
    return size == 0 || memcmp(data, item->Data, size) == 0;
}

void rs_nic_generate_mac(const char* original, char replacement[13])
{
    ULONG attempt;
    for (attempt = 0; attempt < 32; ++attempt) {
        ULONG random = rs_random_u32();
        UCHAR bytes[6];
        ULONG index;
        static const char hex[] = "0123456789ABCDEF";
        for (index = 0; index < 6; ++index) {
            bytes[index] = (UCHAR)(random >> (index * 5));
            random ^= random >> 7;
        }
        bytes[0] = (UCHAR)((bytes[0] & 0xFC) | 0x02);
        for (index = 0; index < 6; ++index) {
            replacement[index * 2] = hex[bytes[index] >> 4];
            replacement[index * 2 + 1] = hex[bytes[index] & 15];
        }
        replacement[12] = 0;
        if (_stricmp(replacement, original) != 0)
            return;
    }
    memcpy(replacement, "020000000001", 13);
}

static void rs_nic_capture_identity(RS_NIC_STATE* item);

int rs_nic_capture(RS_NIC_STATE* items, ULONG* count,
    wchar_t* error, size_t error_capacity)
{
    RS_ACTIVE_NIC active[RS_NIC_MAX];
    ULONG active_count = 0;
    ULONG index;

    *count = 0;
    if (!rs_nic_active(active, &active_count, error, error_capacity))
        return 0;

    for (index = 0; index < active_count && *count < RS_NIC_MAX; ++index) {
        RS_NIC_STATE item;
        ZeroMemory(&item, sizeof(item));
        if (!rs_nic_find_key(active[index].Guid, item.KeyPath,
                _countof(item.KeyPath)))
            continue;
        wcsncpy_s(item.Guid, _countof(item.Guid), active[index].Guid, _TRUNCATE);
        wcsncpy_s(item.Friendly, _countof(item.Friendly),
            active[index].Friendly, _TRUNCATE);
        strcpy_s(item.OriginalMac, sizeof(item.OriginalMac), active[index].Mac);
        rs_nic_generate_mac(item.OriginalMac, item.ReplacementMac);

        {
            HKEY key = NULL;
            DWORD type = 0;
            DWORD size = RS_NIC_DATA_CAP;
            LONG status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, item.KeyPath, 0,
                KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
            if (status != ERROR_SUCCESS)
                continue;
            status = RegQueryValueExW(key, L"NetworkAddress", NULL, &type,
                item.Data, &size);
            RegCloseKey(key);
            if (status == ERROR_SUCCESS) {
                if (type != REG_SZ || size > RS_NIC_DATA_CAP)
                    continue;
                item.Exists = 1;
                item.Type = type;
                item.DataSize = size;
            } else if (status == ERROR_FILE_NOT_FOUND) {
                item.Exists = 0;
                item.Type = REG_NONE;
                item.DataSize = 0;
            } else {
                continue;
            }
        }
        item.Captured = 1;
        rs_nic_capture_identity(&item);
        items[(*count)++] = item;
    }
    if (!*count) {
        rs_nic_error(error, error_capacity,
            L"No supported adapter configuration keys were found.");
        return 0;
    }
    return 1;
}

static int rs_nic_read_text(const wchar_t* path, const wchar_t* name,
    wchar_t* text, DWORD capacity)
{
    HKEY key = NULL;
    DWORD size = capacity * sizeof(wchar_t);
    DWORD type = 0;
    LONG status;

    text[0] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, name, NULL, &type, (LPBYTE)text, &size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_SZ)
        return 0;
    text[capacity - 1] = 0;
    return 1;
}

static int rs_nic_write_text(const wchar_t* path, const wchar_t* name,
    const wchar_t* text)
{
    HKEY key = NULL;
    LONG status;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
            KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY,
            &key) != ERROR_SUCCESS)
        return 0;
    status = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE*)text,
        (DWORD)((wcslen(text) + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

/* Interface name and device description: what Network Connections, netsh and
 * Get-NetAdapter show next to the MAC. */
static void rs_nic_capture_identity(RS_NIC_STATE* item)
{
    static const wchar_t* const kDescriptions[] = {
        L"Intel(R) Ethernet Connection I219-V",
        L"Realtek PCIe GbE Family Controller",
        L"Intel(R) I211 Gigabit Network Connection",
        L"Realtek Gaming 2.5GbE Family Controller",
        L"Intel(R) Ethernet Connection I225-V"
    };
    wchar_t candidate[128];

    item->NameKeyPath[0] = 0;
    _snwprintf_s(item->NameKeyPath, _countof(item->NameKeyPath), _TRUNCATE,
        L"SYSTEM\\CurrentControlSet\\Control\\Network\\"
        L"{4d36e972-e325-11ce-bfc1-08002be10318}\\%s\\Connection",
        item->Guid);
    if (!rs_nic_read_text(item->NameKeyPath, L"Name", item->OriginalName,
            _countof(item->OriginalName)) || !item->OriginalName[0])
        return;
    if (!rs_nic_read_text(item->KeyPath, L"DriverDesc", item->OriginalDesc,
            _countof(item->OriginalDesc)))
        item->OriginalDesc[0] = 0;

    _snwprintf_s(item->SpoofedName, _countof(item->SpoofedName), _TRUNCATE,
        L"Ethernet %lu", (unsigned long)(2 + rs_random_u32() % 8));
    if (wcscmp(item->SpoofedName, item->OriginalName) == 0)
        _snwprintf_s(item->SpoofedName, _countof(item->SpoofedName),
            _TRUNCATE, L"Ethernet %lu", (unsigned long)(2 + rs_random_u32() % 8));
    wcsncpy_s(candidate, _countof(candidate),
        kDescriptions[rs_random_u32() % _countof(kDescriptions)], _TRUNCATE);
    if (item->OriginalDesc[0] &&
        wcscmp(candidate, item->OriginalDesc) == 0)
        wcsncpy_s(candidate, _countof(candidate),
            kDescriptions[(rs_random_u32() + 1) % _countof(kDescriptions)],
            _TRUNCATE);
    wcsncpy_s(item->SpoofedDesc, _countof(item->SpoofedDesc), candidate,
        _TRUNCATE);
    item->NameCaptured = 1;
}

static int rs_nic_get_mac(const wchar_t* guid, char mac[13], int* up)
{
    ULONG size = 16384;
    ULONG attempt;
    PIP_ADAPTER_ADDRESSES addresses = NULL;
    PIP_ADAPTER_ADDRESSES current;
    DWORD result = ERROR_BUFFER_OVERFLOW;

    *up = 0;
    mac[0] = 0;
    for (attempt = 0; attempt < 4; ++attempt) {
        addresses = (PIP_ADAPTER_ADDRESSES)malloc(size);
        if (!addresses)
            return 0;
        result = GetAdaptersAddresses(AF_UNSPEC,
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
            GAA_FLAG_SKIP_DNS_SERVER, NULL, addresses, &size);
        if (result != ERROR_BUFFER_OVERFLOW)
            break;
        free(addresses);
        addresses = NULL;
    }
    if (result != NO_ERROR || !addresses) {
        free(addresses);
        return 0;
    }
    for (current = addresses; current; current = current->Next) {
        WCHAR current_guid[64];
        if (!current->AdapterName ||
            !MultiByteToWideChar(CP_ACP, 0, current->AdapterName, -1,
                current_guid, _countof(current_guid)))
            continue;
        if (_wcsicmp(current_guid, guid) == 0) {
            ULONG index;
            static const char hex[] = "0123456789ABCDEF";
            *up = current->OperStatus == IfOperStatusUp;
            if (current->PhysicalAddressLength == 6) {
                for (index = 0; index < 6; ++index) {
                    mac[index * 2] = hex[current->PhysicalAddress[index] >> 4];
                    mac[index * 2 + 1] =
                        hex[current->PhysicalAddress[index] & 15];
                }
                mac[12] = 0;
            }
            free(addresses);
            return 1;
        }
    }
    free(addresses);
    return 1;
}

static int rs_nic_netsh_admin(const wchar_t* friendly, const wchar_t* state)
{
    WCHAR command[1024];
    STARTUPINFOW startup;
    PROCESS_INFORMATION process;
    DWORD wait;

    _snwprintf_s(command, _countof(command), _TRUNCATE,
        L"powershell.exe -NoProfile -NonInteractive -Command "
        L"\"%ls-NetAdapter -Name '%ls' -Confirm:$false\"",
        state[0] == L'd' ? L"Disable" : L"Enable", friendly);
    ZeroMemory(&startup, sizeof(startup));
    ZeroMemory(&process, sizeof(process));
    startup.cb = sizeof(startup);
    if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
            NULL, NULL, &startup, &process))
        return 0;
    wait = WaitForSingleObject(process.hProcess, 20000);
    {
        DWORD exit_code = 1;
        if (wait == WAIT_OBJECT_0)
            GetExitCodeProcess(process.hProcess, &exit_code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return wait == WAIT_OBJECT_0 && exit_code == 0;
    }
}

static int rs_nic_restart(const RS_NIC_STATE* item)
{
    RS_ACTIVE_NIC active[RS_NIC_MAX];
    ULONG count = 0;
    ULONG index;
    wchar_t error[128];
    const wchar_t* name = item->Friendly;

    /* The interface name can have been spoofed, so resolve it from the GUID. */
    ZeroMemory(error, sizeof(error));
    if (item->Guid[0] && rs_nic_active(active, &count, error,
            _countof(error))) {
        for (index = 0; index < count; ++index) {
            if (_wcsicmp(active[index].Guid, item->Guid) == 0 &&
                active[index].Friendly[0]) {
                name = active[index].Friendly;
                break;
            }
        }
    }
    if (!name[0])
        return 0;
    if (!rs_nic_netsh_admin(name, L"disabled"))
        return 0;
    Sleep(1000);
    return rs_nic_netsh_admin(name, L"enabled");
}

static int rs_nic_replacement_in_registry(const RS_NIC_STATE* item)
{
    HKEY key = NULL;
    LONG status;
    DWORD type = 0;
    WCHAR data[32];
    WCHAR expected[13];
    DWORD size = sizeof(data);
    int index;

    status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, item->KeyPath, 0,
        KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (status != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, L"NetworkAddress", NULL, &type,
        (BYTE*)data, &size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || type != REG_SZ)
        return 0;
    for (index = 0; index < 13; ++index)
        expected[index] = (WCHAR)(UCHAR)item->ReplacementMac[index];
    return size == 13 * sizeof(WCHAR) &&
        memcmp(data, expected, sizeof(expected)) == 0;
}

static int rs_nic_wait_mac(const wchar_t* guid, const char* expected)
{
    ULONG attempt;
    for (attempt = 0; attempt < 60; ++attempt) {
        char current[13];
        int up = 0;
        if (rs_nic_get_mac(guid, current, &up) && up &&
            _stricmp(current, expected) == 0)
            return 1;
        Sleep(250);
    }
    return 0;
}

/* Adapters can re-enumerate with a new interface GUID and a new configuration
 * key after a restart.  Refresh both from the live adapter list. */
static void rs_nic_refresh_key(RS_NIC_STATE* item)
{
    RS_ACTIVE_NIC active[RS_NIC_MAX];
    ULONG count = 0;
    ULONG index;
    char current[13];
    int up = 0;
    wchar_t error[128];
    wchar_t key_path[512];

    if (!rs_nic_get_mac(item->Guid, current, &up) || !up) {
        ZeroMemory(error, sizeof(error));
        if (rs_nic_active(active, &count, error, _countof(error))) {
            for (index = 0; index < count; ++index) {
                if (item->Friendly[0] &&
                    _wcsicmp(active[index].Friendly, item->Friendly) == 0) {
                    wcsncpy_s(item->Guid, _countof(item->Guid),
                        active[index].Guid, _TRUNCATE);
                    break;
                }
            }
        }
    }
    if (item->Guid[0] &&
        rs_nic_find_key(item->Guid, key_path, _countof(key_path)))
        wcsncpy_s(item->KeyPath, _countof(item->KeyPath), key_path,
            _TRUNCATE);
}

static int rs_nic_hex_matches(const char* hex, const UCHAR* bytes)
{
    ULONG index;
    if (!hex || strlen(hex) != 12 || !bytes)
        return 0;
    for (index = 0; index < 6; ++index) {
        char pair[3];
        char* end = NULL;
        unsigned long value;
        pair[0] = hex[index * 2];
        pair[1] = hex[index * 2 + 1];
        pair[2] = 0;
        value = strtoul(pair, &end, 16);
        if (!end || *end || value != bytes[index])
            return 0;
    }
    return 1;
}

/* Confirms the permanent NDIS address through the adapter filter.  Returns -1
 * when the address cannot be read. */
static int rs_nic_check_permanent(const wchar_t* guid, const char* expected)
{
    UCHAR permanent[6];
    if (!rs_nicf_query_permanent(guid, permanent))
        return -1;
    return rs_nic_hex_matches(expected, permanent);
}

static int rs_nic_wait_permanent(const wchar_t* guid, const char* expected)
{
    ULONG attempt;
    for (attempt = 0; attempt < 20; ++attempt) {
        int result = rs_nic_check_permanent(guid, expected);
        if (result != 0)
            return result;
        Sleep(250);
    }
    return 0;
}

static int rs_nic_write_value(const RS_NIC_STATE* item, int create,
    const UCHAR* data, DWORD size)
{
    HKEY key = NULL;
    LONG status;

    status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, item->KeyPath, 0,
        KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (status != ERROR_SUCCESS)
        return 0;
    if (create)
        status = RegSetValueExW(key, L"NetworkAddress", 0, REG_SZ,
            data, size);
    else
        status = RegDeleteValueW(key, L"NetworkAddress");
    RegCloseKey(key);
    return status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND;
}

int rs_nic_apply(RS_NIC_STATE* items, ULONG count, const wchar_t* path,
    wchar_t* error, size_t error_capacity)
{
    ULONG index;
    int failures = 0;
    wchar_t filter_error[512];

    ZeroMemory(filter_error, sizeof(filter_error));
    if (count && !rs_driver_ensure(filter_error, _countof(filter_error))) {
        fwprintf(stderr, L"  Permanent MAC filter unavailable: %ls\n",
            filter_error);
        ZeroMemory(filter_error, sizeof(filter_error));
    }

    for (index = 0; index < count; ++index) {
        RS_NIC_STATE* item = &items[index];
        char current[13];
        int up = 0;
        int exists = 0;

        if (!item->Captured)
            continue;
        rs_nic_refresh_key(item);
        if (!rs_nic_get_mac(item->Guid, current, &up) || !up) {
            fwprintf(stderr, L"  NIC %ls is unavailable; left unchanged.\n",
                item->Friendly);
            ++failures;
            continue;
        }
        if (item->Applied && _stricmp(current, item->ReplacementMac) == 0) {
            wchar_t filter_error[512];
            ZeroMemory(filter_error, sizeof(filter_error));
            /* Re-attach the permanent filter in case the driver was remapped. */
            if (!rs_nicf_apply(item, 1, filter_error,
                    _countof(filter_error)))
                fwprintf(stderr, L"  NIC %ls: permanent MAC filter failed. %ls\n",
                    item->Friendly, filter_error);
            wprintf(L"  NIC %ls: already applied (%S)\n",
                item->Friendly, current);
            continue;
        }
        if (_stricmp(current, item->OriginalMac) != 0) {
            fwprintf(stderr, L"  NIC %ls has an unexpected MAC (%S); left unchanged.\n",
                item->Friendly, current);
            ++failures;
            continue;
        }
        if (!rs_nic_value_matches(item, &exists)) {
            fwprintf(stderr, L"  NIC %ls registry value changed; left unchanged.\n",
                item->Friendly);
            ++failures;
            continue;
        }

        {
            WCHAR data[13];
            DWORD size = (DWORD)((strlen(item->ReplacementMac) + 1) *
                sizeof(WCHAR));
            ULONG inner;
            for (inner = 0; inner <= strlen(item->ReplacementMac); ++inner)
                data[inner] = (WCHAR)(UCHAR)item->ReplacementMac[inner];
            if (!rs_nic_write_value(item, 1, (UCHAR*)data, size)) {
                fwprintf(stderr, L"  NIC %ls: could not write NetworkAddress.\n",
                    item->Friendly);
                ++failures;
                continue;
            }
        }
        if (item->NameCaptured && !item->NameApplied) {
            wchar_t current[128];
            int ok = 1;
            if (item->SpoofedName[0] &&
                !rs_nic_write_text(item->NameKeyPath, L"Name",
                    item->SpoofedName))
                ok = 0;
            if (item->OriginalDesc[0] && item->SpoofedDesc[0] &&
                !rs_nic_write_text(item->KeyPath, L"DriverDesc",
                    item->SpoofedDesc))
                ok = 0;
            if (!ok || !rs_nic_read_text(item->NameKeyPath, L"Name", current,
                    _countof(current)) ||
                wcscmp(current, item->SpoofedName) != 0) {
                fwprintf(stderr,
                    L"  NIC %ls: interface identity update failed.\n",
                    item->Friendly);
                ++failures;
            } else {
                item->NameApplied = 1;
                wprintf(L"  NIC %ls: interface identity updated\n",
                    item->Friendly);
            }
        }
        if (!rs_nic_save(path, items, count))
            ++failures;

        {
            int restarted = rs_nic_restart(item);
            int waited = restarted ? rs_nic_wait_mac(item->Guid,
                item->ReplacementMac) : 0;
            if (!restarted || !waited) {
                char after[13];
                int after_up = 0;
                rs_nic_get_mac(item->Guid, after, &after_up);
                fwprintf(stderr,
                    L"  NIC %ls did not verify (wanted %S, saw %S up=%d restart=%d wait=%d); rolling back.\n",
                    item->Friendly, item->ReplacementMac, after, after_up,
                    restarted, waited);
                if (item->Exists)
                    rs_nic_write_value(item, 1, item->Data, item->DataSize);
                else
                    rs_nic_write_value(item, 0, NULL, 0);
                rs_nic_restart(item);
                rs_nic_wait_mac(item->Guid, item->OriginalMac);
                ++failures;
                continue;
            }
        }
        {
            wchar_t filter_error[512];
            ZeroMemory(filter_error, sizeof(filter_error));
            if (!rs_nicf_apply(item, 1, filter_error, _countof(filter_error)))
                fwprintf(stderr,
                    L"  NIC %ls: permanent MAC filter failed. %ls\n",
                    item->Friendly, filter_error);
            else if (rs_nic_wait_permanent(item->Guid,
                         item->ReplacementMac) == 0) {
                fwprintf(stderr,
                    L"  NIC %ls permanent address did not follow; rolling back.\n",
                    item->Friendly);
                if (item->Exists)
                    rs_nic_write_value(item, 1, item->Data, item->DataSize);
                else
                    rs_nic_write_value(item, 0, NULL, 0);
                rs_nic_restart(item);
                rs_nic_wait_mac(item->Guid, item->OriginalMac);
                ++failures;
                continue;
            }
        }
        item->Applied = 1;
        wprintf(L"  NIC %ls: %S -> %S, applied and verified\n",
            item->Friendly, item->OriginalMac, item->ReplacementMac);
        if (!rs_nic_save(path, items, count))
            ++failures;
    }
    return failures;
}

int rs_nic_restore(RS_NIC_STATE* items, ULONG count, const wchar_t* path,
    wchar_t* error, size_t error_capacity)
{
    ULONG index;
    int failures = 0;
    wchar_t filter_error[512];

    ZeroMemory(filter_error, sizeof(filter_error));
    if (!rs_nicf_clear(filter_error, _countof(filter_error))) {
        fwprintf(stderr, L"  Permanent MAC filter: %ls\n", filter_error);
        ++failures;
    }

    for (index = 0; index < count; ++index) {
        RS_NIC_STATE* item = &items[index];
        char current[13];
        int up = 0;
        int exists = 0;

        if (!item->Captured || !item->Applied)
            continue;
        rs_nic_refresh_key(item);
        if (!rs_nic_get_mac(item->Guid, current, &up) || !up) {
            fwprintf(stderr, L"  NIC %ls is unavailable; left unchanged.\n",
                item->Friendly);
            ++failures;
            continue;
        }
        if (_stricmp(current, item->OriginalMac) == 0) {
            if (rs_nic_replacement_in_registry(item))
                rs_nic_write_value(item, item->Exists, item->Data,
                    item->DataSize);
            else if (!rs_nic_value_matches(item, &exists)) {
                fwprintf(stderr, L"  NIC %ls registry value changed; left unchanged.\n",
                    item->Friendly);
                ++failures;
                continue;
            }
            item->Applied = 0;
            wprintf(L"  NIC %ls: original MAC already active\n", item->Friendly);
            if (!rs_nic_save(path, items, count))
                ++failures;
            continue;
        }
        if (_stricmp(current, item->ReplacementMac) != 0) {
            fwprintf(stderr, L"  NIC %ls has an unexpected MAC (%S); left unchanged.\n",
                item->Friendly, current);
            ++failures;
            continue;
        }
        if (!rs_nic_replacement_in_registry(item)) {
            fwprintf(stderr, L"  NIC %ls registry value changed; left unchanged.\n",
                item->Friendly);
            ++failures;
            continue;
        }

        /* Restore the interface identity before the restart so one restart
         * applies both the MAC and the original name. */
        if (item->NameCaptured && item->NameApplied) {
            if (rs_nic_write_text(item->NameKeyPath, L"Name",
                    item->OriginalName) &&
                (!item->OriginalDesc[0] ||
                    rs_nic_write_text(item->KeyPath, L"DriverDesc",
                        item->OriginalDesc))) {
                item->NameApplied = 0;
            } else {
                ++failures;
            }
        }

        if (!rs_nic_write_value(item, item->Exists, item->Data,
                item->DataSize) ||
            !rs_nic_restart(item) ||
            !rs_nic_wait_mac(item->Guid, item->OriginalMac)) {
            fwprintf(stderr, L"  NIC %ls restore failed.\n", item->Friendly);
            ++failures;
            continue;
        }
        {
            int permanent = rs_nic_wait_permanent(item->Guid,
                item->OriginalMac);
            if (permanent == 0) {
                fwprintf(stderr,
                    L"  NIC %ls permanent address did not restore.\n",
                    item->Friendly);
                ++failures;
                continue;
            }
        }
        item->Applied = 0;
        wprintf(L"  NIC %ls: original MAC restored and verified\n",
            item->Friendly);
        if (!rs_nic_save(path, items, count))
            ++failures;
    }
    return failures;
}

int rs_nic_compare(const RS_NIC_STATE* item)
{
    char current[13];
    int up = 0;
    int permanent;
    if (!item || !item->Captured ||
        !rs_nic_get_mac(item->Guid, current, &up) || !up)
        return -2;
    if (item->Applied && _stricmp(current, item->ReplacementMac) == 0) {
        permanent = rs_nic_check_permanent(item->Guid, item->ReplacementMac);
        return permanent == 0 ? -1 : 1;
    }
    if (_stricmp(current, item->OriginalMac) == 0) {
        permanent = rs_nic_check_permanent(item->Guid, item->OriginalMac);
        return permanent == 0 ? -1 : 0;
    }
    return -1;
}

void rs_nic_print_scan(void)
{
    RS_ACTIVE_NIC active[RS_NIC_MAX];
    ULONG count = 0;
    ULONG index;
    wchar_t error[256];
    if (!rs_nic_active(active, &count, error, _countof(error))) {
        wprintf(L"Network adapters: <unavailable>\n");
        return;
    }
    wprintf(L"Active network adapters:\n");
    for (index = 0; index < count; ++index)
        wprintf(L"  %ls: %S\n",
            active[index].Friendly[0] ? active[index].Friendly : active[index].Guid,
            active[index].Mac);
    rs_nicf_print_state();
}
