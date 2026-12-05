/* gpu.c - display identity across every surface.
 *
 * Lesson: a GPU describes itself five times (class key, DXGI description,
 * Control\Video mirror, PnP property, KMT registry info). The class key alone
 * changes nothing DXGI reports; the PnP description is what DXGI returns, and it
 * is only re-read when the adapter starts. This module applies one card model to
 * all of them, in the order that survives the restart.
 */
#include "gpu.h"
#include "state.h"
#include "transport.h"

#include <cfgmgr32.h>
#define INITGUID
#include <devguid.h>
#include <devpkey.h>
#include <setupapi.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define RS_GPU_MAGIC 0x4B4E5047UL /* GPNK */
#define RS_GPU_VERSION 6UL
#define RS_GPU_CLASS L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}"
#define RS_GPU_CV_KEY L"SYSTEM\\CurrentControlSet\\Control\\Video"

static const wchar_t* const kValues[RS_GPU_VALUE_COUNT] = {
    L"DriverDesc",
    L"HardwareInformation.AdapterString",
    L"HardwareInformation.ChipType",
    L"HardwareInformation.BiosString",
    L"HardwareInformation.DacType"
};

typedef struct _RS_GPU_FILE {
    ULONG Magic;
    ULONG Version;
    ULONG Size;
    ULONG Checksum;
    ULONG Count;
    ULONG Pad;
    RS_GPU_STATE Items[RS_GPU_MAX];
} RS_GPU_FILE;

static ULONG rs_gpu_checksum(const void* data, size_t size)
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

static void rs_gpu_error(wchar_t* error, size_t capacity, const wchar_t* text)
{
    if (error && capacity)
        wcsncpy_s(error, capacity, text, _TRUNCATE);
}

int rs_gpu_load(const wchar_t* path, RS_GPU_STATE* items, ULONG* count)
{
    RS_GPU_FILE file;
    HANDLE handle;
    DWORD read = 0;
    LARGE_INTEGER size;
    ULONG checksum;
    ULONG header[4];

    if (!path || !items || !count)
        return -1;
    *count = 0;
    handle = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (handle == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    if (!GetFileSizeEx(handle, &size) ||
        !ReadFile(handle, header, sizeof(header), &read, NULL) ||
        read != sizeof(header)) {
        CloseHandle(handle);
        return -1;
    }
    if (header[0] != RS_GPU_MAGIC) {
        CloseHandle(handle);
        return -1;
    }
    if (header[1] != RS_GPU_VERSION) {
        /* A journal written with an older field layout: re-capture. */
        CloseHandle(handle);
        return 0;
    }
    if (size.QuadPart != sizeof(file)) {
        CloseHandle(handle);
        return -1;
    }
    memcpy(&file, header, sizeof(header));
    if (!ReadFile(handle, (UCHAR*)&file + sizeof(header),
            (DWORD)(sizeof(file) - sizeof(header)), &read, NULL) ||
        read != sizeof(file) - sizeof(header)) {
        CloseHandle(handle);
        return -1;
    }
    CloseHandle(handle);
    if (file.Size != sizeof(file) || file.Count > RS_GPU_MAX)
        return -1;
    checksum = file.Checksum;
    file.Checksum = 0;
    if (rs_gpu_checksum(&file, sizeof(file)) != checksum)
        return -1;
    memcpy(items, file.Items, file.Count * sizeof(RS_GPU_STATE));
    *count = file.Count;
    return 1;
}

int rs_gpu_save(const wchar_t* path, const RS_GPU_STATE* items, ULONG count)
{
    RS_GPU_FILE file;
    wchar_t temporary[MAX_PATH * 2];
    HANDLE handle;
    DWORD written = 0;
    BOOL ok;
    if (!path || !items || count > RS_GPU_MAX)
        return 0;
    ZeroMemory(&file, sizeof(file));
    file.Magic = RS_GPU_MAGIC;
    file.Version = RS_GPU_VERSION;
    file.Size = sizeof(file);
    file.Count = count;
    memcpy(file.Items, items, count * sizeof(RS_GPU_STATE));
    file.Checksum = rs_gpu_checksum(&file, sizeof(file));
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

static const char* const kNamesNvidia[] = {
    "NVIDIA GeForce RTX 4080",
    "NVIDIA GeForce RTX 4070 Ti",
    "NVIDIA GeForce RTX 4070 SUPER",
    "NVIDIA GeForce RTX 4070",
    "NVIDIA GeForce RTX 4060 Ti",
    "NVIDIA GeForce RTX 3090",
    "NVIDIA GeForce RTX 3080 Ti",
    "NVIDIA GeForce RTX 3070",
    "NVIDIA GeForce GTX 1660 SUPER",
    "NVIDIA GeForce RTX 2080 Ti"
};
static const char* const kNamesAmd[] = {
    "AMD Radeon RX 7900 XTX",
    "AMD Radeon RX 7900 XT",
    "AMD Radeon RX 7800 XT",
    "AMD Radeon RX 7700 XT",
    "AMD Radeon RX 6900 XT",
    "AMD Radeon RX 6800 XT",
    "AMD Radeon RX 6700 XT"
};
static const char* const kNamesIntel[] = {
    "Intel(R) Arc(TM) A770 Graphics",
    "Intel(R) Arc(TM) A750 Graphics",
    "Intel(R) Arc(TM) A380 Graphics"
};

static int rs_gpu_contains(const char* text, const char* needle)
{
    return strstr(text, needle) != NULL;
}

/* GPU names must still look like a real card; a random letter salad is a tell. */
static int rs_gpu_pick_name(const char* current, char* output)
{
    const char* const* list = NULL;
    size_t count = 0;
    const char* chosen;

    if (!current || !current[0])
        return 0;
    if (rs_gpu_contains(current, "NVIDIA") ||
        rs_gpu_contains(current, "GeForce")) {
        list = kNamesNvidia;
        count = _countof(kNamesNvidia);
    } else if (rs_gpu_contains(current, "AMD") ||
        rs_gpu_contains(current, "Radeon") ||
        rs_gpu_contains(current, "ATI")) {
        list = kNamesAmd;
        count = _countof(kNamesAmd);
    } else if (rs_gpu_contains(current, "Intel")) {
        list = kNamesIntel;
        count = _countof(kNamesIntel);
    }
    if (!list)
        return 0;

    chosen = list[rs_random_u32() % count];
    if (strcmp(chosen, current) == 0) {
        size_t index;
        for (index = 0; index < count; ++index) {
            if (strcmp(list[index], current) != 0) {
                chosen = list[index];
                break;
            }
        }
    }
    if (strcmp(chosen, current) == 0)
        return 0;
    if (strlen(chosen) + 1 > RS_GPU_TEXT_CAP)
        return 0;
    strcpy_s(output, RS_GPU_TEXT_CAP, chosen);
    return 1;
}

/* vBIOS strings look like "Version95.3.44.40.47": keep the word, randomise the
 * dotted numeric tail within realistic ranges. */
static int rs_gpu_version_shape(char* output, const char* original)
{
    size_t index;
    size_t length = strlen(original);
    if (!length || length >= RS_GPU_TEXT_CAP)
        return 0;
    for (index = 0; index < length; ++index) {
        char value = original[index];
        if (index < 7 && _strnicmp(original + index, "Version", 7) == 0) {
            memcpy(output, "Version", 7);
            index = 6;
            continue;
        }
        if (value >= '0' && value <= '9')
            output[index] = (char)('0' + (rs_random_u32() % 10));
        else if (value >= 'A' && value <= 'F')
            output[index] = "0123456789ABCDEF"[rs_random_u32() % 16];
        else if (value >= 'a' && value <= 'f')
            output[index] = "0123456789abcdef"[rs_random_u32() % 16];
        else
            output[index] = value;
    }
    output[length] = 0;
    return strcmp(output, original) != 0;
}

static int rs_gpu_same_shape(char* output, const char* original)
{
    size_t length = strlen(original);
    size_t index;
    if (!length || length >= RS_GPU_TEXT_CAP)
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

static int rs_gpu_read_value(const wchar_t* path, int value,
    RS_GPU_VALUE* state)
{
    HKEY key = NULL;
    LONG status;
    DWORD type = 0;
    DWORD size = RS_GPU_TEXT_CAP;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, kValues[value], NULL, &type,
        state->Data, &size);
    RegCloseKey(key);
    if (status == ERROR_FILE_NOT_FOUND) {
        state->Exists = 0;
        state->Type = REG_NONE;
        state->DataSize = 0;
        return 2;
    }
    if (status != ERROR_SUCCESS || type != REG_SZ || !size ||
        size > RS_GPU_TEXT_CAP)
        return 0;
    state->Exists = 1;
    state->Type = type;
    state->DataSize = size;
    if (size / sizeof(WCHAR) <= strlen((char*)state->Current))
        return 0;
    {
        size_t chars = size / sizeof(WCHAR);
        size_t offset;
        if (!chars || state->Data[(chars - 1) * 2] != 0)
            return 0;
        for (offset = 0; offset + 1 < chars; ++offset)
            state->Current[offset] = (char)state->Data[offset * 2];
        state->Current[chars - 1] = 0;
    }
    return 1;
}

static int rs_gpu_capture_enum(RS_GPU_STATE* item, const wchar_t* driver_index);
static int rs_gpu_cv_scan(RS_GPU_STATE* item);
static int rs_gpu_prop_read(const RS_GPU_STATE* item, WCHAR* text);
static void rs_gpu_memory_capture(RS_GPU_STATE* item);

int rs_gpu_capture(RS_GPU_STATE* items, ULONG* count,
    wchar_t* error, size_t error_capacity)
{
    HKEY root = NULL;
    DWORD index;
    *count = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, RS_GPU_CLASS, 0,
            KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_WOW64_64KEY,
            &root) != ERROR_SUCCESS) {
        rs_gpu_error(error, error_capacity,
            L"Could not open the display class key.");
        return 0;
    }
    for (index = 0; *count < RS_GPU_MAX; ++index) {
        WCHAR subkey[128];
        DWORD subkey_length = _countof(subkey);
        WCHAR key_path[512];
        RS_GPU_STATE item;
        LONG status;
        ULONG value;
        status = RegEnumKeyExW(root, index, subkey, &subkey_length,
            NULL, NULL, NULL, NULL);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status != ERROR_SUCCESS)
            continue;
        ZeroMemory(&item, sizeof(item));
        _snwprintf_s(key_path, _countof(key_path), _TRUNCATE,
            L"%s\\%s", RS_GPU_CLASS, subkey);
        if (rs_gpu_read_value(key_path, 0, &item.Value[0]) != 1 ||
            !item.Value[0].Current[0])
            continue;
        wcsncpy_s(item.KeyPath, _countof(item.KeyPath), key_path, _TRUNCATE);
        MultiByteToWideChar(CP_ACP, 0, item.Value[0].Current, -1,
            item.Friendly, _countof(item.Friendly));
        for (value = 0; value < RS_GPU_VALUE_COUNT; ++value) {
            RS_GPU_VALUE* entry = &item.Value[value];
            if (value && entry->Exists == 0)
                rs_gpu_read_value(key_path, value, entry);
        }
        /* One card model for every name field, a vBIOS-shaped version string,
         * and an unchanged RAMDAC value: a mismatched set is a giveaway. */
        if (item.Value[0].Current[0] &&
            !rs_gpu_pick_name(item.Value[0].Current,
                item.Value[0].Replacement)) {
            rs_gpu_error(error, error_capacity,
                L"Could not generate a GPU replacement.");
            ZeroMemory(&item, sizeof(item));
            continue;
        }
        if (item.Value[1].Current[0])
            strcpy_s(item.Value[1].Replacement, RS_GPU_TEXT_CAP,
                item.Value[0].Replacement);
        if (item.Value[2].Current[0])
            strcpy_s(item.Value[2].Replacement, RS_GPU_TEXT_CAP,
                item.Value[0].Replacement);
        if (item.Value[3].Current[0] &&
            !rs_gpu_version_shape(item.Value[3].Replacement,
                item.Value[3].Current))
            strcpy_s(item.Value[3].Replacement, RS_GPU_TEXT_CAP,
                item.Value[3].Current);
        if (item.Value[4].Current[0])
            strcpy_s(item.Value[4].Replacement, RS_GPU_TEXT_CAP,
                item.Value[4].Current);
        /* Values whose replacement equals the current text still count as
         * handled; they simply need no write. */
        item.Captured = 1;
        if (!rs_gpu_capture_enum(&item, subkey))
            wprintf(L"  GPU %ls: display description not located; the DXGI name will stay as it is.\n",
                item.Friendly);
        rs_gpu_cv_scan(&item);
        rs_gpu_prop_read(&item, item.PropOriginal);
        item.PropCaptured = item.PropOriginal[0] ? 1 : 0;
        rs_gpu_memory_capture(&item);
        items[(*count)++] = item;
    }
    RegCloseKey(root);
    if (!*count) {
        rs_gpu_error(error, error_capacity,
            L"No display adapters with registry identity were found.");
        return 0;
    }
    return 1;
}

static int rs_gpu_write_value(const WCHAR* path, int value,
    const UCHAR* data, DWORD size)
{
    HKEY key = NULL;
    LONG status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
        KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key);
    if (status != ERROR_SUCCESS)
        return 0;
    status = RegSetValueExW(key, kValues[value], 0, REG_SZ, data, size);
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

static int rs_gpu_current_matches(const RS_GPU_STATE* item, int value,
    int exists, const char* text)
{
    RS_GPU_VALUE current;
    ZeroMemory(&current, sizeof(current));
    if (!exists)
        return rs_gpu_read_value(item->KeyPath, value, &current) == 2;
    if (!text || !text[0] ||
        rs_gpu_read_value(item->KeyPath, value, &current) != 1)
        return 0;
    /* Compare the text, not the buffer size: the display driver rewrites these
     * strings with a fixed-size buffer. */
    return current.Current[0] && strcmp(current.Current, text) == 0;
}

static void rs_gpu_wide(WCHAR* out, const char* text)
{
    size_t index;
    for (index = 0; index + 1 < RS_GPU_FIELD_CHARS && text[index]; ++index)
        out[index] = (WCHAR)(UCHAR)text[index];
    out[index] = 0;
}

/* ---------------------------------------------------------------------------
 * Display description (what DXGI reports as the adapter name)
 *
 * IDXGIAdapter::GetDesc returns the display's PnP description, not the class
 * key DriverDesc: the adapter is bound to
 *   @oemNN.inf,%nvidia_dev.2702%;<name>
 * and the text after the semicolon is the string DXGI hands to games. It is
 * read when the adapter starts, so a change needs an adapter restart (or a
 * reboot) to become visible. Every step below is registry-only and reversible.
 * ------------------------------------------------------------------------- */

static int rs_gpu_read_enum_desc(const WCHAR* path, WCHAR* text)
{
    HKEY key = NULL;
    DWORD size = RS_GPU_TEXT_CAP * sizeof(WCHAR);
    DWORD type = 0;
    LONG status;

    text[0] = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, L"DeviceDesc", NULL, &type, (LPBYTE)text,
        &size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ))
        return 0;
    text[RS_GPU_TEXT_CAP - 1] = 0;
    return 1;
}

/* Keeps the "@oemNN.inf,%key%;" prefix and replaces the fallback text, which is
 * the string the display stack actually reports. */
static int rs_gpu_compose_desc(const WCHAR* original, const char* replacement,
    WCHAR* out)
{
    const WCHAR* semicolon;
    size_t prefix = 0;
    size_t length;
    size_t index;

    if (!replacement || !replacement[0])
        return 0;
    semicolon = wcschr(original, L';');
    if (semicolon)
        prefix = (size_t)(semicolon - original) + 1;
    length = strlen(replacement);
    if (prefix + length + 1 > RS_GPU_TEXT_CAP)
        return 0;
    memcpy(out, original, prefix * sizeof(WCHAR));
    for (index = 0; index < length; ++index)
        out[prefix + index] = (WCHAR)(UCHAR)replacement[index];
    out[prefix + length] = 0;
    return 1;
}

static int rs_gpu_write_enum_desc(const WCHAR* path, const WCHAR* text)
{
    HKEY key = NULL;
    LONG status;
    size_t length = wcslen(text);

    if (!path || !path[0] || !text || !text[0])
        return 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
            KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY,
            &key) != ERROR_SUCCESS)
        return 0;
    status = RegSetValueExW(key, L"DeviceDesc", 0, REG_SZ,
        (const BYTE*)text, (DWORD)((length + 1) * sizeof(WCHAR)));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

/* El driver guarda unas veces el prefijo "@oemNN.inf,%key%;" y otras solo el
 * texto resuelto, así que se compara únicamente lo que sigue al ';'. */
static const WCHAR* rs_gpu_desc_tail(const WCHAR* text)
{
    const WCHAR* semicolon = wcschr(text, L';');
    return semicolon ? semicolon + 1 : text;
}

static int rs_gpu_enum_matches(const RS_GPU_STATE* item, const WCHAR* text)
{
    WCHAR current[RS_GPU_TEXT_CAP];
    if (!item->EnumCaptured || !text || !text[0])
        return 0;
    if (!rs_gpu_read_enum_desc(item->EnumKeyPath, current))
        return 0;
    return wcscmp(rs_gpu_desc_tail(current), rs_gpu_desc_tail(text)) == 0;
}

/* Resolves the PnP instance behind a display class-key index and captures its
 * current description. */
static int rs_gpu_capture_enum(RS_GPU_STATE* item, const wchar_t* driver_index)
{
    HDEVINFO set;
    SP_DEVINFO_DATA data;
    DWORD index = 0;
    WCHAR want[32];
    int found = 0;

    _snwprintf_s(want, _countof(want), _TRUNCATE, L"\\%s", driver_index);
    set = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, NULL, NULL,
        DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE)
        return 0;
    ZeroMemory(&data, sizeof(data));
    data.cbSize = sizeof(data);
    while (SetupDiEnumDeviceInfo(set, index, &data)) {
        WCHAR driver[MAX_PATH];
        WCHAR instance[512];
        DWORD type = 0;
        DWORD size = 0;
        size_t driver_length;
        size_t want_length;
        ++index;
        if (!SetupDiGetDeviceRegistryPropertyW(set, &data, SPDRP_DRIVER, &type,
                (PBYTE)driver, sizeof(driver), &size))
            continue;
        /* SPDRP_DRIVER is the class-relative key, e.g.
         * "{4d36e968-...}\0000": match the trailing index. */
        driver_length = wcslen(driver);
        want_length = wcslen(want);
        if (driver_length < want_length ||
            _wcsicmp(driver + driver_length - want_length, want) != 0)
            continue;
        if (!SetupDiGetDeviceInstanceIdW(set, &data, instance,
                _countof(instance), NULL))
            continue;
        wcsncpy_s(item->EnumInstance, _countof(item->EnumInstance), instance,
            _TRUNCATE);
        _snwprintf_s(item->EnumKeyPath, _countof(item->EnumKeyPath), _TRUNCATE,
            L"SYSTEM\\CurrentControlSet\\Enum\\%s", instance);
        found = 1;
        break;
    }
    SetupDiDestroyDeviceInfoList(set);
    if (!found) {
        item->EnumInstance[0] = 0;
        item->EnumKeyPath[0] = 0;
        return 0;
    }
    if (!rs_gpu_read_enum_desc(item->EnumKeyPath, item->EnumOriginal) ||
        !item->EnumOriginal[0]) {
        item->EnumInstance[0] = 0;
        item->EnumKeyPath[0] = 0;
        return 0;
    }
    if (!rs_gpu_compose_desc(item->EnumOriginal, item->Value[0].Replacement,
            item->EnumSpoof)) {
        item->EnumInstance[0] = 0;
        item->EnumKeyPath[0] = 0;
        return 0;
    }
    item->EnumCaptured = 1;
    return 1;
}

/* ---------------------------------------------------------------------------
 * Control\Video\{GUID}\000x
 *
 * The display stack mirrors the class key here and games read it. The driver
 * rewrites it on every adapter start, so the spoof has to be re-applied after
 * the restart that apply performs.
 * ------------------------------------------------------------------------- */

static int rs_gpu_read_wide(const WCHAR* path, const WCHAR* name,
    WCHAR* text, DWORD capacity)
{
    HKEY key = NULL;
    DWORD size = capacity * sizeof(WCHAR);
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

static int rs_gpu_write_wide(const WCHAR* path, const WCHAR* name,
    const WCHAR* text)
{
    HKEY key = NULL;
    LONG status;
    size_t length = wcslen(text);

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
            KEY_SET_VALUE | KEY_QUERY_VALUE | KEY_WOW64_64KEY,
            &key) != ERROR_SUCCESS)
        return 0;
    status = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE*)text,
        (DWORD)((length + 1) * sizeof(WCHAR)));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

/* Finds the Control\Video keys that mirror this adapter and records what they
 * hold before anything is written. */
static int rs_gpu_cv_scan(RS_GPU_STATE* item)
{
    HKEY root = NULL;
    DWORD guid_index;
    WCHAR want[RS_GPU_TEXT_CAP];

    if (!rs_gpu_read_wide(item->KeyPath, L"MatchingDeviceId", want,
            _countof(want)) || !want[0])
        return 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, RS_GPU_CV_KEY, 0,
            KEY_ENUMERATE_SUB_KEYS | KEY_WOW64_64KEY, &root) != ERROR_SUCCESS)
        return 0;
    for (guid_index = 0; guid_index < 64; ++guid_index) {
        WCHAR guid[128];
        DWORD length = _countof(guid);
        DWORD index;
        if (RegEnumKeyExW(root, guid_index, guid, &length, NULL, NULL, NULL,
                NULL) != ERROR_SUCCESS)
            break;
        for (index = 0; index < 16; ++index) {
            WCHAR path[512];
            WCHAR mapped[RS_GPU_TEXT_CAP];
            ULONG value;
            _snwprintf_s(path, _countof(path), _TRUNCATE, L"%s\\%s\\%04lu",
                RS_GPU_CV_KEY, guid, index);
            if (!rs_gpu_read_wide(path, L"MatchingDeviceId", mapped,
                    _countof(mapped)))
                continue;
            if (_wcsicmp(mapped, want) != 0)
                continue;
            if (!item->CvGuid[0])
                wcsncpy_s(item->CvGuid, _countof(item->CvGuid), guid,
                    _TRUNCATE);
            else if (_wcsicmp(item->CvGuid, guid) != 0)
                continue;
            item->CvIndexMask |= 1UL << index;
            for (value = 0; value < RS_GPU_CV_VALUES; ++value) {
                if (item->CvValueMask & (1UL << value))
                    continue;
                if (rs_gpu_read_wide(path, kValues[value],
                        item->CvOriginal[value], RS_GPU_TEXT_CAP))
                    item->CvValueMask |= 1UL << value;
            }
        }
    }
    RegCloseKey(root);
    item->CvCaptured = (item->CvIndexMask && item->CvValueMask) ? 1 : 0;
    return item->CvCaptured;
}

static int rs_gpu_cv_matches(const RS_GPU_STATE* item,
    const WCHAR* const* texts)
{
    ULONG index;
    ULONG value;
    int matched = 0;

    if (!item->CvCaptured)
        return 0;
    for (index = 0; index < 16; ++index) {
        WCHAR path[512];
        if (!(item->CvIndexMask & (1UL << index)))
            continue;
        _snwprintf_s(path, _countof(path), _TRUNCATE, L"%s\\%s\\%04lu",
            RS_GPU_CV_KEY, item->CvGuid, index);
        for (value = 0; value < RS_GPU_CV_VALUES; ++value) {
            WCHAR current[RS_GPU_TEXT_CAP];
            if (!(item->CvValueMask & (1UL << value)))
                continue;
            if (!rs_gpu_read_wide(path, kValues[value], current,
                    _countof(current)) ||
                wcscmp(rs_gpu_desc_tail(current), rs_gpu_desc_tail(texts[value])) != 0)
                return 0;
            matched = 1;
        }
    }
    return matched;
}

static int rs_gpu_cv_write_all(const RS_GPU_STATE* item,
    const WCHAR* const* texts)
{
    ULONG index;
    ULONG value;
    int failures = 0;

    if (!item->CvCaptured)
        return 0;
    for (index = 0; index < 16; ++index) {
        WCHAR path[512];
        if (!(item->CvIndexMask & (1UL << index)))
            continue;
        _snwprintf_s(path, _countof(path), _TRUNCATE, L"%s\\%s\\%04lu",
            RS_GPU_CV_KEY, item->CvGuid, index);
        for (value = 0; value < RS_GPU_CV_VALUES; ++value) {
            if (!(item->CvValueMask & (1UL << value)))
                continue;
            if (!texts[value][0])
                continue;
            if (!rs_gpu_write_wide(path, kValues[value], texts[value]))
                ++failures;
        }
    }
    return failures;
}

/* The arrays passed to rs_gpu_cv_write_all/matches: either the spoofed strings
 * or the recorded originals, in the same order as kValues[]. */
static void rs_gpu_cv_spoof_texts(const RS_GPU_STATE* item,
    WCHAR storage[RS_GPU_CV_VALUES][RS_GPU_TEXT_CAP],
    WCHAR* texts[RS_GPU_CV_VALUES])
{
    ULONG value;
    for (value = 0; value < RS_GPU_CV_VALUES; ++value) {
        storage[value][0] = 0;
        texts[value] = storage[value];
        if (item->CvValueMask & (1UL << value))
            rs_gpu_wide(storage[value], item->Value[value].Replacement);
    }
}

static void rs_gpu_cv_original_texts(const RS_GPU_STATE* item,
    WCHAR* texts[RS_GPU_CV_VALUES])
{
    ULONG value;
    for (value = 0; value < RS_GPU_CV_VALUES; ++value)
        texts[value] = (WCHAR*)item->CvOriginal[value];
}

/* ---------------------------------------------------------------------------
 * Cached PnP property (DEVPKEY_Device_DeviceDesc)
 *
 * SetupAPI answers this from a property store under the device's Enum key, not
 * from the DeviceDesc value, so it keeps the physical name until it is set.
 * Games read it through SetupAPI; setting it also updates FriendlyName.
 * ------------------------------------------------------------------------- */

static int rs_gpu_prop_device(const RS_GPU_STATE* item, HDEVINFO* out_set,
    SP_DEVINFO_DATA* out_data)
{
    HDEVINFO set;
    SP_DEVINFO_DATA data;
    DWORD index = 0;

    if (!item || !item->EnumInstance[0])
        return 0;
    set = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, NULL, NULL,
        DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE)
        return 0;
    ZeroMemory(&data, sizeof(data));
    data.cbSize = sizeof(data);
    while (SetupDiEnumDeviceInfo(set, index, &data)) {
        WCHAR instance[512];
        ++index;
        if (!SetupDiGetDeviceInstanceIdW(set, &data, instance,
                _countof(instance), NULL))
            continue;
        if (_wcsicmp(instance, item->EnumInstance) != 0)
            continue;
        *out_set = set;
        *out_data = data;
        return 1;
    }
    SetupDiDestroyDeviceInfoList(set);
    return 0;
}

static int rs_gpu_prop_read(const RS_GPU_STATE* item, WCHAR* text)
{
    HDEVINFO set = NULL;
    SP_DEVINFO_DATA data;
    DEVPROPTYPE type = 0;
    DWORD size = RS_GPU_TEXT_CAP * sizeof(WCHAR);

    text[0] = 0;
    if (!rs_gpu_prop_device(item, &set, &data))
        return 0;
    if (!SetupDiGetDevicePropertyW(set, &data, &DEVPKEY_Device_DeviceDesc,
            &type, (PBYTE)text, size, &size, 0) ||
        type != DEVPROP_TYPE_STRING)
        text[0] = 0;
    SetupDiDestroyDeviceInfoList(set);
    return text[0] != 0;
}

static int rs_gpu_prop_write(const RS_GPU_STATE* item, const WCHAR* text)
{
    HDEVINFO set = NULL;
    SP_DEVINFO_DATA data;
    size_t length = wcslen(text);
    int ok;

    if (!text[0] || !rs_gpu_prop_device(item, &set, &data))
        return 0;
    ok = SetupDiSetDevicePropertyW(set, &data, &DEVPKEY_Device_DeviceDesc,
        DEVPROP_TYPE_STRING, (const PBYTE)text,
        (DWORD)((length + 1) * sizeof(WCHAR)), 0) ? 1 : 0;
    SetupDiDestroyDeviceInfoList(set);
    return ok;
}

static int rs_gpu_prop_matches(const RS_GPU_STATE* item, const WCHAR* text)
{
    WCHAR current[RS_GPU_TEXT_CAP];
    if (!text[0] || !rs_gpu_prop_read(item, current))
        return 0;
    return wcscmp(rs_gpu_desc_tail(current), rs_gpu_desc_tail(text)) == 0;
}

/* ---------------------------------------------------------------------------
 * Advertised video memory
 *
 * HardwareInformation.qwMemorySize (REG_QWORD) and MemorySize (REG_DWORD) are
 * read next to the name, so a 16 GB card renamed to a 6 GB model has to report
 * 6 GB. The legacy DWORD caps at 0xFFF00000 once the card exceeds 4 GB.
 *
 * The physical size is taken from the recorded original model, not from the
 * registry: a previous run can leave the key holding an already spoofed value,
 * and restoring that would leave the machine advertising the wrong memory.
 * ------------------------------------------------------------------------- */

static int rs_gpu_read_qword(const WCHAR* path, const WCHAR* name,
    ULONGLONG* value)
{
    HKEY key = NULL;
    DWORD size = sizeof(ULONGLONG);
    DWORD type = 0;
    LONG status;

    *value = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, name, NULL, &type, (LPBYTE)value, &size);
    RegCloseKey(key);
    return status == ERROR_SUCCESS && type == REG_QWORD &&
        size == sizeof(ULONGLONG) && *value != 0;
}

static int rs_gpu_write_qword(const WCHAR* path, const WCHAR* name,
    ULONGLONG value)
{
    HKEY key = NULL;
    LONG status;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
            KEY_SET_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return 0;
    status = RegSetValueExW(key, name, 0, REG_QWORD, (const BYTE*)&value,
        sizeof(value));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

static int rs_gpu_read_dword(const WCHAR* path, const WCHAR* name,
    ULONG* value)
{
    HKEY key = NULL;
    DWORD size = sizeof(ULONG);
    DWORD type = 0;
    LONG status;

    *value = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, name, NULL, &type, (LPBYTE)value, &size);
    RegCloseKey(key);
    return status == ERROR_SUCCESS && type == REG_DWORD &&
        size == sizeof(ULONG) && *value != 0;
}

static int rs_gpu_write_dword(const WCHAR* path, const WCHAR* name,
    ULONG value)
{
    HKEY key = NULL;
    LONG status;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
            KEY_SET_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return 0;
    status = RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE*)&value,
        sizeof(value));
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

/* Video memory for a model name, in MiB; 0 when the model is not known. */
static ULONG rs_gpu_vram_for(const char* name)
{
    static const struct {
        const char* Model;
        ULONG MiB;
    } kCards[] = {
        { "4090", 24576 }, { "4080", 16384 }, { "4070", 12288 },
        { "4060", 8192 },  { "3090", 24576 }, { "3080", 10240 },
        { "3070", 8192 },  { "3060", 12288 }, { "2080", 11264 },
        { "2070", 8192 },  { "2060", 6144 },  { "1660", 6144 },
        { "1650", 4096 },  { "1080", 8192 },  { "1070", 8192 },
        { "1060", 6144 },  { "RX 7900", 24576 }, { "RX 7800", 16384 },
        { "RX 7700", 12288 }, { "RX 6900", 16384 }, { "RX 6800", 16384 },
        { "RX 6700", 12288 }, { "RX 6600", 8192 }, { "RX 5700", 8192 },
        { "ARC A770", 16384 }, { "ARC A750", 8192 }
    };
    ULONG index;

    if (!name)
        return 0;
    for (index = 0; index < _countof(kCards); ++index) {
        if (strstr(name, kCards[index].Model))
            return kCards[index].MiB;
    }
    return 0;
}

/* Legacy DWORD for a size: capped at 0xFFF00000 above 4 GB, as real drivers do. */
static ULONG rs_gpu_legacy_for(ULONG mib)
{
    ULONGLONG bytes = (ULONGLONG)mib << 20;
    return mib > 4096 ? 0xFFF00000UL : (ULONG)(bytes - 0x100000);
}

static ULONGLONG rs_gpu_memory_original_bytes(const RS_GPU_STATE* item)
{
    ULONG mib = rs_gpu_vram_for(item->Value[0].Current);
    if (mib)
        return (ULONGLONG)mib << 20;
    return item->MemoryOriginalBytes;
}

static ULONG rs_gpu_memory_original_legacy(const RS_GPU_STATE* item)
{
    ULONG mib = rs_gpu_vram_for(item->Value[0].Current);
    if (mib)
        return rs_gpu_legacy_for(mib);
    return item->MemoryOriginalLegacy;
}

static void rs_gpu_memory_capture(RS_GPU_STATE* item)
{
    ULONG original_mib = rs_gpu_vram_for(item->Value[0].Current);
    ULONG mib;

    item->MemoryCaptured = 0;
    if (rs_gpu_read_qword(item->KeyPath,
            L"HardwareInformation.qwMemorySize", &item->MemoryOriginalBytes))
        item->MemoryCaptured = 1;
    rs_gpu_read_dword(item->KeyPath, L"HardwareInformation.MemorySize",
        &item->MemoryOriginalLegacy);
    if (!item->MemoryCaptured)
        return;
    /* The registry may already hold a value from an earlier run; the model the
     * card reports is the physical truth. */
    if (original_mib) {
        item->MemoryOriginalBytes = (ULONGLONG)original_mib << 20;
        item->MemoryOriginalLegacy = rs_gpu_legacy_for(original_mib);
    }
    mib = rs_gpu_vram_for(item->Value[0].Replacement);
    if (mib) {
        item->MemorySpoofBytes = (ULONGLONG)mib << 20;
        item->MemorySpoofLegacy = rs_gpu_legacy_for(mib);
    }
}

static int rs_gpu_memory_write(const RS_GPU_STATE* item, int spoof)
{
    ULONGLONG bytes = spoof ? item->MemorySpoofBytes :
        rs_gpu_memory_original_bytes(item);
    ULONG legacy = spoof ? item->MemorySpoofLegacy :
        rs_gpu_memory_original_legacy(item);
    int failures = 0;

    if (!item->MemoryCaptured || !bytes)
        return 0;
    if (!rs_gpu_write_qword(item->KeyPath,
            L"HardwareInformation.qwMemorySize", bytes))
        ++failures;
    if (legacy &&
        !rs_gpu_write_dword(item->KeyPath, L"HardwareInformation.MemorySize",
            legacy))
        ++failures;
    return failures;
}

static int rs_gpu_memory_matches(const RS_GPU_STATE* item, int spoof)
{
    ULONGLONG bytes = 0;
    ULONG legacy = 0;

    if (!item->MemoryCaptured)
        return 1;
    if (!rs_gpu_read_qword(item->KeyPath,
            L"HardwareInformation.qwMemorySize", &bytes))
        return 0;
    if (!spoof)
        return bytes == rs_gpu_memory_original_bytes(item);
    if (!item->MemorySpoofBytes || bytes != item->MemorySpoofBytes)
        return 0;
    if (item->MemorySpoofLegacy &&
        rs_gpu_read_dword(item->KeyPath, L"HardwareInformation.MemorySize",
            &legacy) && legacy != item->MemorySpoofLegacy)
        return 0;
    return 1;
}

static int rs_gpu_restart_device(const RS_GPU_STATE* item)
{
    HDEVINFO set;
    SP_DEVINFO_DATA data;
    SP_PROPCHANGE_PARAMS params;
    DWORD index = 0;
    int restarted = 0;

    if (!item || !item->EnumInstance[0])
        return 0;
    set = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, NULL, NULL,
        DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE)
        return 0;
    ZeroMemory(&data, sizeof(data));
    data.cbSize = sizeof(data);
    while (SetupDiEnumDeviceInfo(set, index, &data)) {
        WCHAR instance[512];
        ++index;
        if (!SetupDiGetDeviceInstanceIdW(set, &data, instance,
                _countof(instance), NULL))
            continue;
        if (_wcsicmp(instance, item->EnumInstance) != 0)
            continue;
        ZeroMemory(&params, sizeof(params));
        params.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
        params.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
        params.StateChange = DICS_PROPCHANGE;
        params.Scope = DICS_FLAG_GLOBAL;
        params.HwProfile = 0;
        if (SetupDiSetClassInstallParamsW(set, &data,
                &params.ClassInstallHeader, sizeof(params)) &&
            SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, set, &data))
            restarted = 1;
        break;
    }
    SetupDiDestroyDeviceInfoList(set);
    if (restarted)
        Sleep(2500);
    return restarted;
}

static int rs_gpu_write_text(const RS_GPU_STATE* item, int value,
    const char* text)
{
    WCHAR data[RS_GPU_TEXT_CAP];
    size_t length = strlen(text);
    size_t index;
    if (!length || length >= RS_GPU_TEXT_CAP)
        return 0;
    for (index = 0; index <= length; ++index)
        data[index] = (WCHAR)(UCHAR)text[index];
    return rs_gpu_write_value(item->KeyPath, value, (UCHAR*)data,
        (DWORD)((length + 1) * sizeof(WCHAR)));
}

int rs_gpu_apply(RS_GPU_STATE* items, ULONG count, const wchar_t* path,
    wchar_t* error, size_t error_capacity)
{
    ULONG gpu;
    ULONG value;
    int failures = 0;
    for (gpu = 0; gpu < count; ++gpu) {
        RS_GPU_STATE* item = &items[gpu];
        if (!item->Captured)
            continue;
        for (value = 0; value < RS_GPU_VALUE_COUNT; ++value) {
            RS_GPU_VALUE* entry = &item->Value[value];
            if (!entry->Current[0] || !entry->Replacement[0])
                continue;
            if (rs_gpu_current_matches(item, (int)value, 1,
                    entry->Replacement)) {
                entry->Applied = 1;
                continue;
            }
            if (entry->Exists &&
                !rs_gpu_current_matches(item, (int)value, 1,
                    entry->Current)) {
                fwprintf(stderr, L"  GPU %ls value %ls changed; left unchanged.\n",
                    item->Friendly, kValues[value]);
                ++failures;
                continue;
            }
            if (!rs_gpu_write_text(item, (int)value, entry->Replacement) ||
                !rs_gpu_current_matches(item, (int)value, 1,
                    entry->Replacement)) {
                fwprintf(stderr, L"  GPU %ls value %ls write failed.\n",
                    item->Friendly, kValues[value]);
                ++failures;
                continue;
            }
            entry->Applied = 1;
        }
        if (!rs_gpu_save(path, items, count))
            ++failures;
        if (item->EnumCaptured && item->EnumSpoof[0] &&
            !rs_gpu_enum_matches(item, item->EnumSpoof)) {
            if (!rs_gpu_write_enum_desc(item->EnumKeyPath, item->EnumSpoof) ||
                !rs_gpu_enum_matches(item, item->EnumSpoof)) {
                fwprintf(stderr,
                    L"  GPU %ls description write failed.\n", item->Friendly);
                ++failures;
            } else {
                item->EnumApplied = 1;
                if (rs_gpu_restart_device(item)) {
                    wprintf(L"  GPU %ls: display description applied (adapter restarted).\n",
                        item->Friendly);
                    /* The display driver rewrites the HardwareInformation.*
                     * strings when it starts, so the spoof is re-applied after
                     * the restart and holds until the next adapter start. */
                    for (value = 0; value < RS_GPU_VALUE_COUNT; ++value) {
                        RS_GPU_VALUE* entry = &item->Value[value];
                        if (!entry->Applied || !entry->Replacement[0])
                            continue;
                        if (!rs_gpu_current_matches(item, (int)value, 1,
                                entry->Replacement))
                            rs_gpu_write_text(item, (int)value,
                                entry->Replacement);
                    }
                    /* Same strings in the display stack's mirror keys, which
                     * games read alongside DXGI. */
                    if (item->CvCaptured) {
                        WCHAR storage[RS_GPU_CV_VALUES][RS_GPU_TEXT_CAP];
                        WCHAR* texts[RS_GPU_CV_VALUES];
                        int cv_failures;
                        rs_gpu_cv_spoof_texts(item, storage, texts);
                        cv_failures = rs_gpu_cv_write_all(item,
                            (const WCHAR* const*)texts);
                        if (cv_failures) {
                            fwprintf(stderr,
                                L"  GPU %ls: display stack mirror update failed.\n",
                                item->Friendly);
                            ++failures;
                        } else {
                            ULONG index;
                            ULONG changed = 0;
                            item->CvApplied = 1;
                            for (index = 0; index < 16; ++index)
                                if (item->CvIndexMask & (1UL << index))
                                    ++changed;
                            wprintf(L"  GPU %ls: display stack mirror updated (%lu key(s)).\n",
                                item->Friendly, changed);
                        }
                    }
                    /* SetupAPI answers the cached device description, which
                     * Device Manager and games read. */
                    if (item->PropCaptured) {
                        WCHAR prop[RS_GPU_TEXT_CAP];
                        rs_gpu_wide(prop, item->Value[0].Replacement);
                        if (!rs_gpu_prop_write(item, prop) ||
                            !rs_gpu_prop_matches(item, prop)) {
                            fwprintf(stderr,
                                L"  GPU %ls: device description property update failed.\n",
                                item->Friendly);
                            ++failures;
                        } else {
                            item->PropApplied = 1;
                        }
                    }
                    if (item->MemoryCaptured && item->MemorySpoofBytes) {
                        if (rs_gpu_memory_write(item, 1) ||
                            !rs_gpu_memory_matches(item, 1)) {
                            fwprintf(stderr,
                                L"  GPU %ls: video memory update failed.\n",
                                item->Friendly);
                            ++failures;
                        } else {
                            item->MemoryApplied = 1;
                            wprintf(L"  GPU %ls: video memory set to %I64u MB.\n",
                                item->Friendly,
                                (ULONGLONG)rs_gpu_vram_for(item->Value[0].Replacement));
                        }
                    }
                } else {
                    wprintf(L"  GPU %ls: display description written; restart or reboot to apply it.\n",
                        item->Friendly);
                }
            }
        }
        if (!rs_gpu_save(path, items, count))
            ++failures;
        wprintf(L"  GPU %ls: registry identity updated\n", item->Friendly);
    }
    if (failures)
        rs_gpu_error(error, error_capacity,
            L"One or more GPU registry values failed.");
    return failures;
}

int rs_gpu_restore(RS_GPU_STATE* items, ULONG count, const wchar_t* path,
    wchar_t* error, size_t error_capacity)
{
    ULONG gpu;
    ULONG value;
    int failures = 0;
    for (gpu = 0; gpu < count; ++gpu) {
        RS_GPU_STATE* item = &items[gpu];
        int restarted = 0;
        if (!item->Captured)
            continue;
        /* Not gated on the Applied flags: a previous restore clears them and
         * the display driver re-caches whatever it had, so the recorded
         * original is written back whether or not this run applied anything. */
        for (value = 0; value < RS_GPU_VALUE_COUNT; ++value) {
            RS_GPU_VALUE* entry = &item->Value[value];
            if (!entry->Current[0] || !entry->Replacement[0])
                continue;
            if (rs_gpu_current_matches(item, (int)value, 1, entry->Current)) {
                entry->Applied = 0;
                continue;
            }
            if (!rs_gpu_current_matches(item, (int)value, 1,
                    entry->Replacement)) {
                fwprintf(stderr, L"  GPU %ls value %ls changed; left unchanged.\n",
                    item->Friendly, kValues[value]);
                ++failures;
                continue;
            }
            if (!rs_gpu_write_text(item, (int)value, entry->Current) ||
                !rs_gpu_current_matches(item, (int)value, 1,
                    entry->Current)) {
                fwprintf(stderr, L"  GPU %ls value %ls restore failed.\n",
                    item->Friendly, kValues[value]);
                ++failures;
                continue;
            }
            entry->Applied = 0;
        }
        if (item->EnumCaptured) {
            if (rs_gpu_enum_matches(item, item->EnumSpoof)) {
                if (!rs_gpu_write_enum_desc(item->EnumKeyPath,
                        item->EnumOriginal) ||
                    !rs_gpu_enum_matches(item, item->EnumOriginal)) {
                    fwprintf(stderr,
                        L"  GPU %ls description restore failed.\n",
                        item->Friendly);
                    ++failures;
                } else {
                    item->EnumApplied = 0;
                    restarted = 1;
                }
            } else if (rs_gpu_enum_matches(item, item->EnumOriginal)) {
                /* Already back at the original, but the adapter still has to
                 * start again so the display stack re-reads it. */
                item->EnumApplied = 0;
                restarted = 1;
            } else {
                fwprintf(stderr,
                    L"  GPU %ls description changed; left unchanged.\n",
                    item->Friendly);
                ++failures;
            }
        }
        if (restarted) {
            rs_gpu_restart_device(item);
            /* The driver rewrites the HardwareInformation.* strings from its
             * cache when it starts, so the originals go back after it. */
            for (value = 0; value < RS_GPU_VALUE_COUNT; ++value) {
                RS_GPU_VALUE* entry = &item->Value[value];
                if (!entry->Current[0] || !entry->Replacement[0])
                    continue;
                if (!rs_gpu_current_matches(item, (int)value, 1,
                        entry->Current))
                    rs_gpu_write_text(item, (int)value, entry->Current);
            }
        }
        if (item->CvCaptured) {
            WCHAR* texts[RS_GPU_CV_VALUES];
            rs_gpu_cv_original_texts(item, texts);
            if (rs_gpu_cv_write_all(item, (const WCHAR* const*)texts))
                ++failures;
            else
                item->CvApplied = 0;
        }
        if (item->PropCaptured) {
            if (!rs_gpu_prop_write(item, item->PropOriginal) ||
                !rs_gpu_prop_matches(item, item->PropOriginal))
                ++failures;
            else
                item->PropApplied = 0;
        }
        /* After the restart, and after the strings: the driver rewrites the
         * memory values from its cache on start too. */
        if (item->MemoryCaptured) {
            if (rs_gpu_memory_write(item, 0) ||
                !rs_gpu_memory_matches(item, 0))
                ++failures;
            else
                item->MemoryApplied = 0;
        }
        if (!rs_gpu_save(path, items, count))
            ++failures;
    }
    if (failures)
        rs_gpu_error(error, error_capacity,
            L"One or more GPU values failed to restore.");
    return failures;
}

/* Una superficie cuenta como cumplida cuando el estado actual coincide con el
 * reemplazo o con el original grabado. Si el reemplazo elegido coincide con el
 * original (misma VRAM, mismo nombre), ambas lecturas dan verdadero y no hay
 * nada que distinguir: se acepta en vez de reportar CHANGED. */
static int rs_gpu_surface_ok(int spoofed, int original, int require_original)
{
    if (spoofed && original)
        return 1;
    return require_original ? original : spoofed;
}

int rs_gpu_verify(const RS_GPU_STATE* items, ULONG count,
    int require_original)
{
    ULONG gpu;
    ULONG value;
    int failures = 0;
    for (gpu = 0; gpu < count; ++gpu) {
        const RS_GPU_STATE* item = &items[gpu];
        int item_failures = 0;
        if (!item->Captured)
            continue;
        for (value = 0; value < RS_GPU_VALUE_COUNT; ++value) {
            const RS_GPU_VALUE* entry = &item->Value[value];
            int spoofed;
            int original;
            if (!entry->Replacement[0])
                continue;
            if (strcmp(entry->Current, entry->Replacement) == 0)
                continue; /* value is intentionally identical */
            spoofed = rs_gpu_current_matches(item, (int)value, 1,
                entry->Replacement);
            original = rs_gpu_current_matches(item, (int)value, 1,
                entry->Current);
            if (!rs_gpu_surface_ok(spoofed, original, require_original))
                ++item_failures;
        }
        if (item->EnumCaptured && item->EnumSpoof[0]) {
            int enum_spoofed = rs_gpu_enum_matches(item, item->EnumSpoof);
            int enum_original = rs_gpu_enum_matches(item, item->EnumOriginal);
            if (!rs_gpu_surface_ok(enum_spoofed, enum_original,
                    require_original))
                ++item_failures;
        }
        if (item->CvCaptured) {
            WCHAR storage[RS_GPU_CV_VALUES][RS_GPU_TEXT_CAP];
            WCHAR* texts[RS_GPU_CV_VALUES];
            int cv_spoofed;
            int cv_original;
            rs_gpu_cv_spoof_texts(item, storage, texts);
            cv_spoofed = rs_gpu_cv_matches(item,
                (const WCHAR* const*)texts);
            rs_gpu_cv_original_texts(item, texts);
            cv_original = rs_gpu_cv_matches(item,
                (const WCHAR* const*)texts);
            if (!rs_gpu_surface_ok(cv_spoofed, cv_original, require_original))
                ++item_failures;
        }
        if (item->PropCaptured) {
            WCHAR prop[RS_GPU_TEXT_CAP];
            int prop_spoofed;
            int prop_original;
            rs_gpu_wide(prop, item->Value[0].Replacement);
            prop_spoofed = rs_gpu_prop_matches(item, prop);
            prop_original = rs_gpu_prop_matches(item, item->PropOriginal);
            if (!rs_gpu_surface_ok(prop_spoofed, prop_original,
                    require_original))
                ++item_failures;
        }
        if (item->MemoryCaptured && item->MemorySpoofBytes) {
            int memory_spoofed = rs_gpu_memory_matches(item, 1);
            int memory_original = rs_gpu_memory_matches(item, 0);
            if (!rs_gpu_surface_ok(memory_spoofed, memory_original,
                    require_original))
                ++item_failures;
        }
        failures += item_failures;
        wprintf(L"  GPU %ls: %s\n", item->Friendly,
            item_failures ? L"CHANGED" :
            require_original ? L"ORIGINAL" : L"SPOOFED");
    }
    return failures;
}

void rs_gpu_probe_mode(int patch)
{
    HKEY root = NULL;
    DWORD index;
    RS_GPU_REQUEST request;
    RS_GPU_REPLY reply;
    ULONG information = 0;
    LONG status;

    ZeroMemory(&request, sizeof(request));
    ZeroMemory(&reply, sizeof(reply));
    request.Mode = patch ? 2 : 1;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, RS_GPU_CLASS, 0,
            KEY_ENUMERATE_SUB_KEYS | KEY_WOW64_64KEY, &root) != ERROR_SUCCESS) {
        wprintf(L"GPU probe: class key unavailable\n");
        return;
    }
    for (index = 0; index < 64; ++index) {
        WCHAR subkey[128];
        DWORD length = _countof(subkey);
        WCHAR path[512];
        RS_GPU_VALUE value;
        RS_GPU_VALUE bios;
        if (RegEnumKeyExW(root, index, subkey, &length, NULL, NULL, NULL,
                NULL) != ERROR_SUCCESS)
            break;
        _snwprintf_s(path, _countof(path), _TRUNCATE, L"%s\\%s",
            RS_GPU_CLASS, subkey);
        ZeroMemory(&value, sizeof(value));
        ZeroMemory(&bios, sizeof(bios));
        if (rs_gpu_read_value(path, 0, &value) != 1 || !value.Current[0])
            continue;
        rs_gpu_read_value(path, 3, &bios);
        rs_gpu_wide(request.CurrentAdapter, value.Current);
        if (bios.Current[0])
            rs_gpu_wide(request.CurrentBios, bios.Current);
        if (patch) {
            rs_gpu_wide(request.ReplacementAdapter,
                "NVIDIA GeForce RTX 3070");
            rs_gpu_wide(request.ReplacementBios, "Version94.1.2.3.4");
        }
        break;
    }
    RegCloseKey(root);
    if (!request.CurrentAdapter[0]) {
        wprintf(L"GPU probe: no display adapter found\n");
        return;
    }
    if (!rs_driver_open()) {
        wchar_t driver_error[256];
        ZeroMemory(&driver_error, sizeof(driver_error));
        if (!rs_driver_ensure(driver_error, _countof(driver_error))) {
            wprintf(L"GPU probe: driver unavailable: %ls\n", driver_error);
            return;
        }
    }
    status = rs_driver_gpu(&request, &reply, &information);
    wprintf(L"GPU probe: mode=%d adapter=%ls driver=%08lX status=%08lX info=%lu candidates=%lu paired=%lu patched=%lu skipped=%lu modules=%lu address=0x%IX\n",
        request.Mode, request.CurrentAdapter, (ULONG)status,
        (ULONG)reply.LastStatus, (ULONG)information, reply.Candidates,
        reply.Paired, reply.Patched, reply.Skipped, reply.Modules,
        reply.FirstAddress);
}

void rs_gpu_print_scan(void)
{
    HKEY root = NULL;
    DWORD index;
    int found = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, RS_GPU_CLASS, 0,
            KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_WOW64_64KEY,
            &root) != ERROR_SUCCESS)
        return;
    wprintf(L"Display adapters (OS registry identity):\n");
    for (index = 0; found < RS_GPU_MAX; ++index) {
        WCHAR subkey[128];
        DWORD length = _countof(subkey);
        WCHAR path[512];
        RS_GPU_VALUE value;
        LONG status = RegEnumKeyExW(root, index, subkey, &length,
            NULL, NULL, NULL, NULL);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status != ERROR_SUCCESS)
            continue;
        _snwprintf_s(path, _countof(path), _TRUNCATE,
            L"%s\\%s", RS_GPU_CLASS, subkey);
        ZeroMemory(&value, sizeof(value));
        if (rs_gpu_read_value(path, 0, &value) == 1 && value.Current[0]) {
            ULONG entry;
            wprintf(L"  adapter: %S\n", value.Current);
            for (entry = 1; entry < RS_GPU_VALUE_COUNT; ++entry) {
                RS_GPU_VALUE more;
                ZeroMemory(&more, sizeof(more));
                if (rs_gpu_read_value(path, (int)entry, &more) == 1 &&
                    more.Current[0])
                    wprintf(L"    %ls: %S\n", kValues[entry], more.Current);
            }
            ++found;
        }
    }
    RegCloseKey(root);
}