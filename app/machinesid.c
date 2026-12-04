/* machinesid.c - read and re-seed the local machine SID.
 *
 * HKLM\SAM\SAM\Domains\Account\V holds the domain SID as the last structure of
 * the value: 01 04 00 00 00 00 00 05 15 00 00 00 <three DWORDs>. Only SYSTEM can
 * open that key, so every access runs in a one-shot SYSTEM scheduled task that
 * the tool creates, runs and deletes.
 *
 * Profile safety: only the domain SID is rewritten. Every local account keeps
 * the SID stored in its own V value (01 05 ... 05 15 00 00 00 <four DWORDs>), so
 * the user SIDs that name profiles, profile ACLs and DPAPI protect folders stay
 * exactly as they were. A machine that had a profile before the change still
 * loads it after a reboot.
 *
 * The worker saves the complete original V value to msid.bak (header, length,
 * checksum) before it writes anything, verifies every write by reading the value
 * back, and restores the byte-exact original. If a run is interrupted, the
 * backup - not a reconstructed SID - is what restore uses. */
#include "machinesid.h"
#include "state.h"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define RS_MSID_KEY L"SAM\\SAM\\Domains\\Account"
#define RS_MSID_USERS L"SAM\\SAM\\Domains\\Account\\Users"
#define RS_MSID_TASK L"FeloniousSpooferMachineSid"
#define RS_MSID_MAGIC 0x4449534DUL /* MSID */
#define RS_MSID_VERSION 2UL
#define RS_MSID_VERSION_V1 1UL
#define RS_MSID_VALUE_CAP 0x4000
#define RS_MSID_BACKUP_MAGIC 0x4B424453UL /* SDBK */
#define RS_MSID_BACKUP_VERSION 1UL
#define RS_MSID_SDDL L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FR;;;BU)"

/* v1 journals wrote only the original SID. v2 adds the replacement so a
 * half-finished apply can still be restored. */
typedef struct _RS_MSID_JOURNAL_V1 {
    ULONG Magic;
    ULONG Version;
    ULONG Applied;
    ULONG Original[3];
    ULONG Checksum;
} RS_MSID_JOURNAL_V1;

typedef struct _RS_MSID_JOURNAL {
    ULONG Magic;
    ULONG Version;
    ULONG Applied;
    ULONG Original[3];
    ULONG Replacement[3];
    ULONG Checksum;
} RS_MSID_JOURNAL;

typedef struct _RS_MSID_BACKUP_HEADER {
    ULONG Magic;
    ULONG Version;
    ULONG Size;
    ULONG Checksum;
} RS_MSID_BACKUP_HEADER;

static ULONG rs_msid_checksum(const void* data, size_t size)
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

/* The directory is created by the SYSTEM worker as well as by the elevated
 * application. Give both a full-control ACE and let ordinary users read it, so
 * a journal written by one cannot lock the other out. An older build created the
 * directory as SYSTEM with a SYSTEM-only DACL; take ownership back so the
 * elevated application can still repair it. */
static void rs_msid_enable_privilege(const wchar_t* name)
{
    LUID luid;
    TOKEN_PRIVILEGES privileges;
    HANDLE token = NULL;

    if (!LookupPrivilegeValueW(NULL, name, &luid)
        || !OpenProcessToken(GetCurrentProcess(),
            TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
        return;
    privileges.PrivilegeCount = 1;
    privileges.Privileges[0].Luid = luid;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(token, FALSE, &privileges, 0, NULL, NULL);
    CloseHandle(token);
}

static int rs_msid_make_directory(const wchar_t* directory)
{
    SECURITY_ATTRIBUTES attributes;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    BOOL present = FALSE;
    BOOL defaulted = FALSE;
    PACL dacl = NULL;
    UCHAR owner[SECURITY_MAX_SID_SIZE];
    DWORD owner_size = sizeof(owner);

    ZeroMemory(&attributes, sizeof(attributes));
    attributes.nLength = sizeof(attributes);
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(RS_MSID_SDDL,
            SDDL_REVISION_1, &descriptor, NULL)) {
        attributes.lpSecurityDescriptor = descriptor;
        GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted);
    }
    if (!CreateDirectoryW(directory, &attributes)
        && GetLastError() != ERROR_ALREADY_EXISTS) {
        if (descriptor)
            LocalFree(descriptor);
        return 0;
    }
    if (descriptor && present && dacl
        && CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, owner,
            &owner_size)) {
        rs_msid_enable_privilege(SE_RESTORE_NAME);
        rs_msid_enable_privilege(SE_TAKE_OWNERSHIP_NAME);
        /* Take ownership first; WRITE_DAC is granted through ownership, so a
         * second call can replace an older SYSTEM-only DACL. */
        SetNamedSecurityInfoW((LPWSTR)directory, SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION, owner, NULL, NULL, NULL);
        SetNamedSecurityInfoW((LPWSTR)directory, SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION, NULL, NULL, dacl, NULL);
    }
    if (descriptor)
        LocalFree(descriptor);
    return 1;
}

static int rs_msid_paths(wchar_t* directory, wchar_t* journal, wchar_t* result,
    wchar_t* backup)
{
    DWORD length = GetEnvironmentVariableW(L"ProgramData", directory,
        MAX_PATH * 2);
    if (!length || length >= MAX_PATH * 2)
        wcsncpy_s(directory, MAX_PATH * 2, L"C:\\ProgramData", _TRUNCATE);
    wcscat_s(directory, MAX_PATH * 2, L"\\FeloniousSpoofer");
    if (!rs_msid_make_directory(directory))
        return 0;
    _snwprintf_s(journal, MAX_PATH * 2, _TRUNCATE, L"%s\\msid.dat", directory);
    _snwprintf_s(result, MAX_PATH * 2, _TRUNCATE, L"%s\\msid.out", directory);
    _snwprintf_s(backup, MAX_PATH * 2, _TRUNCATE, L"%s\\msid.bak", directory);
    return 1;
}

/* --- journal ------------------------------------------------------------- */

static void rs_msid_journal_init(RS_MSID_JOURNAL* journal, const ULONG sid[3])
{
    ZeroMemory(journal, sizeof(*journal));
    journal->Magic = RS_MSID_MAGIC;
    journal->Version = RS_MSID_VERSION;
    journal->Applied = 0;
    memcpy(journal->Original, sid, sizeof(journal->Original));
}

static int rs_msid_load(const wchar_t* path, RS_MSID_JOURNAL* journal)
{
    UCHAR buffer[sizeof(RS_MSID_JOURNAL) + 8];
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD read = 0;
    LARGE_INTEGER size;
    ULONG checksum;

    ZeroMemory(journal, sizeof(*journal));
    if (file == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    if (!GetFileSizeEx(file, &size) || size.QuadPart < (LONGLONG)sizeof(RS_MSID_JOURNAL_V1)
        || size.QuadPart > (LONGLONG)sizeof(buffer)) {
        CloseHandle(file);
        return -1;
    }
    if (!ReadFile(file, buffer, (DWORD)size.QuadPart, &read, NULL)
        || read != (DWORD)size.QuadPart) {
        CloseHandle(file);
        return -1;
    }
    CloseHandle(file);

    if (read == sizeof(RS_MSID_JOURNAL_V1)) {
        RS_MSID_JOURNAL_V1* old = (RS_MSID_JOURNAL_V1*)buffer;
        if (old->Magic != RS_MSID_MAGIC || old->Version != RS_MSID_VERSION_V1)
            return 0;
        checksum = old->Checksum;
        old->Checksum = 0;
        if (rs_msid_checksum(old, sizeof(*old)) != checksum)
            return -1;
        journal->Magic = RS_MSID_MAGIC;
        journal->Version = RS_MSID_VERSION_V1;
        journal->Applied = old->Applied;
        memcpy(journal->Original, old->Original, sizeof(journal->Original));
        return 1;
    }
    if (read == sizeof(RS_MSID_JOURNAL)) {
        RS_MSID_JOURNAL* current = (RS_MSID_JOURNAL*)buffer;
        if (current->Magic != RS_MSID_MAGIC || current->Version != RS_MSID_VERSION)
            return 0;
        checksum = current->Checksum;
        current->Checksum = 0;
        if (rs_msid_checksum(current, sizeof(*current)) != checksum)
            return -1;
        *journal = *current;
        return 1;
    }
    return -1;
}

static int rs_msid_save(const wchar_t* path, RS_MSID_JOURNAL* journal)
{
    HANDLE file;
    DWORD written = 0;
    wchar_t temporary[MAX_PATH * 2];
    BOOL ok;

    journal->Magic = RS_MSID_MAGIC;
    journal->Version = RS_MSID_VERSION;
    journal->Checksum = 0;
    journal->Checksum = rs_msid_checksum(journal, sizeof(*journal));
    _snwprintf_s(temporary, _countof(temporary), _TRUNCATE,
        L"%s.tmp.%lu", path, GetCurrentProcessId());
    file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return 0;
    ok = WriteFile(file, journal, sizeof(*journal), &written, NULL)
        && written == sizeof(*journal) && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok || !MoveFileExW(temporary, path,
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary);
        return 0;
    }
    return 1;
}

/* --- value backup -------------------------------------------------------- */

static int rs_msid_write_backup(const wchar_t* path, const UCHAR* data, DWORD size)
{
    RS_MSID_BACKUP_HEADER header;
    HANDLE file;
    DWORD written = 0;
    wchar_t temporary[MAX_PATH * 2];
    BOOL ok;

    if (!data || size == 0 || size > RS_MSID_VALUE_CAP)
        return 0;
    ZeroMemory(&header, sizeof(header));
    header.Magic = RS_MSID_BACKUP_MAGIC;
    header.Version = RS_MSID_BACKUP_VERSION;
    header.Size = size;
    header.Checksum = rs_msid_checksum(data, size);

    _snwprintf_s(temporary, _countof(temporary), _TRUNCATE,
        L"%s.tmp.%lu", path, GetCurrentProcessId());
    file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return 0;
    ok = WriteFile(file, &header, sizeof(header), &written, NULL)
        && written == sizeof(header)
        && WriteFile(file, data, size, &written, NULL) && written == size
        && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok || !MoveFileExW(temporary, path,
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary);
        return 0;
    }
    return 1;
}

static int rs_msid_load_backup(const wchar_t* path, UCHAR* data, DWORD* size)
{
    RS_MSID_BACKUP_HEADER header;
    HANDLE file;
    DWORD read = 0;
    LARGE_INTEGER file_size;

    *size = 0;
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    if (!GetFileSizeEx(file, &file_size)
        || file_size.QuadPart <= (LONGLONG)sizeof(header)
        || file_size.QuadPart > (LONGLONG)(sizeof(header) + RS_MSID_VALUE_CAP)
        || !ReadFile(file, &header, sizeof(header), &read, NULL)
        || read != sizeof(header)) {
        CloseHandle(file);
        return -1;
    }
    if (header.Magic != RS_MSID_BACKUP_MAGIC || header.Version != RS_MSID_BACKUP_VERSION
        || header.Size == 0 || header.Size > RS_MSID_VALUE_CAP
        || header.Size != (DWORD)(file_size.QuadPart - sizeof(header))
        || !ReadFile(file, data, header.Size, &read, NULL)
        || read != header.Size) {
        CloseHandle(file);
        return -1;
    }
    CloseHandle(file);
    if (rs_msid_checksum(data, header.Size) != header.Checksum)
        return -1;
    *size = header.Size;
    return 1;
}

/* --- SID parsing --------------------------------------------------------- */

/* Finds the last SID in the value with the requested number of sub-authorities
 * and NT authority. The domain SID has four (5, 21, a, b, c); a local account
 * SID stored in a user record has five (plus its RID). */
static int rs_msid_locate(const UCHAR* data, DWORD size, ULONG subauths,
    DWORD* offset)
{
    DWORD index;
    int found = -1;

    if (!data || size < 24)
        return 0;
    for (index = 0; index + 8 + subauths * 4 <= size; ++index) {
        if (data[index] != 1 || data[index + 1] != subauths
            || data[index + 2] != 0 || data[index + 3] != 0
            || data[index + 4] != 0 || data[index + 5] != 0
            || data[index + 6] != 0 || data[index + 7] != 5)
            continue;
        if (*(const ULONG*)(data + index + 8) != 21)
            continue;
        found = (int)index;
    }
    if (found < 0)
        return 0;
    *offset = (DWORD)found;
    return 1;
}

static void rs_msid_format(const ULONG sub[3], wchar_t* text, size_t capacity)
{
    _snwprintf_s(text, capacity, _TRUNCATE, L"S-1-5-21-%lu-%lu-%lu",
        sub[0], sub[1], sub[2]);
}

static int rs_msid_parse(const wchar_t* text, ULONG sub[3])
{
    unsigned long first = 0;
    unsigned long second = 0;
    unsigned long third = 0;
    if (swscanf_s(text, L"S-1-5-21-%lu-%lu-%lu", &first, &second, &third) != 3)
        return 0;
    sub[0] = (ULONG)first;
    sub[1] = (ULONG)second;
    sub[2] = (ULONG)third;
    return 1;
}

static int rs_msid_same(const ULONG a[3], const ULONG b[3])
{
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2];
}

/* The account-domain SID is the trailing structure of the value (it ends
 * exactly at the end of V on 26100). Refuse a match that is buried in the middle
 * where it could be some other domain's SID. */
static int rs_msid_locate_domain(const UCHAR* data, DWORD size, DWORD* offset)
{
    if (!rs_msid_locate(data, size, 4, offset))
        return 0;
    /* The SID must end no more than eight bytes before the value ends. */
    return *offset + 8 + 12 + 8 >= size;
}

/* --- registry access (SYSTEM only) --------------------------------------- */

static int rs_msid_read_value(UCHAR* buffer, DWORD* size)
{
    HKEY key = NULL;
    LONG status;
    DWORD capacity = *size;

    if (!capacity)
        return 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, RS_MSID_KEY, 0,
            KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS)
        return 0;
    status = RegQueryValueExW(key, L"V", NULL, NULL, buffer, &capacity);
    RegCloseKey(key);
    if (status == ERROR_SUCCESS) {
        *size = capacity;
        return 1;
    }
    /* Report the size the caller would need on ERROR_MORE_DATA. */
    if (status == ERROR_MORE_DATA) {
        *size = capacity;
        return 0;
    }
    return 0;
}

static int rs_msid_write_value(const UCHAR* buffer, DWORD size)
{
    HKEY key = NULL;
    LONG status;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, RS_MSID_KEY, 0,
            KEY_QUERY_VALUE | KEY_SET_VALUE | KEY_WOW64_64KEY,
            &key) != ERROR_SUCCESS)
        return 0;
    status = RegSetValueExW(key, L"V", 0, REG_BINARY, buffer, size);
    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}

/* Reads the domain SID into `out`. */
static int rs_msid_current(ULONG out[3])
{
    UCHAR value[RS_MSID_VALUE_CAP];
    DWORD size = sizeof(value);
    DWORD offset;

    if (!rs_msid_read_value(value, &size) || !rs_msid_locate_domain(value, size, &offset))
        return 0;
    memcpy(out, value + offset + 12, sizeof(ULONG) * 3);
    return 1;
}

/* Counts local accounts whose stored SID still carries the current domain SID.
 * A machine where the two disagree was left half-applied by an older build. */
static int rs_msid_account_audit(ULONG domain[3], ULONG* matching, ULONG* differing)
{
    HKEY users = NULL;
    ULONG index = 0;
    wchar_t name[128];
    DWORD length;

    *matching = 0;
    *differing = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, RS_MSID_USERS, 0,
            KEY_ENUMERATE_SUB_KEYS | KEY_WOW64_64KEY, &users) != ERROR_SUCCESS)
        return 0;
    for (;;) {
        HKEY account = NULL;
        UCHAR value[RS_MSID_VALUE_CAP];
        DWORD size = sizeof(value);
        DWORD offset;
        ULONG sub[3];
        wchar_t path[256];

        length = _countof(name);
        if (RegEnumKeyExW(users, index, name, &length, NULL, NULL, NULL, NULL)
            != ERROR_SUCCESS)
            break;
        ++index;
        _snwprintf_s(path, _countof(path), _TRUNCATE, L"%s\\%s", RS_MSID_USERS, name);
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0,
                KEY_QUERY_VALUE | KEY_WOW64_64KEY, &account) != ERROR_SUCCESS)
            continue;
        size = sizeof(value);
        if (RegQueryValueExW(account, L"V", NULL, NULL, value, &size) == ERROR_SUCCESS
            && size >= 32 && rs_msid_locate(value, size, 5, &offset)) {
            memcpy(sub, value + offset + 12, sizeof(sub));
            if (rs_msid_same(sub, domain))
                ++*matching;
            else
                ++*differing;
        }
        RegCloseKey(account);
    }
    RegCloseKey(users);
    return 1;
}

/* --- SYSTEM worker ------------------------------------------------------- */

static int rs_msid_worker(int argc, wchar_t** argv)
{
    wchar_t directory[MAX_PATH * 2];
    wchar_t journal_path[MAX_PATH * 2];
    wchar_t result[MAX_PATH * 2];
    wchar_t backup[MAX_PATH * 2];
    UCHAR value[RS_MSID_VALUE_CAP];
    DWORD size = sizeof(value);
    DWORD offset;
    FILE* out;
    int ok = 0;

    if (!rs_msid_paths(directory, journal_path, result, backup) || argc < 3)
        return 1;
    out = _wfopen(result, L"w");
    if (!out)
        return 1;

    if (!_wcsicmp(argv[2], L"read")) {
        ULONG sub[3];
        wchar_t text[64];
        if (rs_msid_read_value(value, &size) && rs_msid_locate_domain(value, size, &offset)) {
            memcpy(sub, value + offset + 12, sizeof(sub));
            rs_msid_format(sub, text, _countof(text));
            fwprintf(out, L"ok %ls\n", text);
            ok = 1;
        }
    } else if (!_wcsicmp(argv[2], L"apply") && argc >= 9) {
        ULONG old_sid[3];
        ULONG new_sid[3];
        ULONG current[3];
        old_sid[0] = wcstoul(argv[3], NULL, 10);
        old_sid[1] = wcstoul(argv[4], NULL, 10);
        old_sid[2] = wcstoul(argv[5], NULL, 10);
        new_sid[0] = wcstoul(argv[6], NULL, 10);
        new_sid[1] = wcstoul(argv[7], NULL, 10);
        new_sid[2] = wcstoul(argv[8], NULL, 0);
        size = sizeof(value);
        if (rs_msid_read_value(value, &size) && rs_msid_locate_domain(value, size, &offset)) {
            memcpy(current, value + offset + 12, sizeof(current));
            if (!rs_msid_same(current, old_sid)) {
                fwprintf(out, L"fail 0 unexpected-sid\n");
            } else {
                /* The complete original value is durable before anything is
                 * written, so restore never depends on reconstructing it. */
                if (!rs_msid_write_backup(backup, value, size)) {
                    fwprintf(out, L"fail %lu\n", GetLastError());
                } else {
                    UCHAR expected[RS_MSID_VALUE_CAP];
                    DWORD original_size = size;
                    memcpy(expected, value, original_size);
                    memcpy(value + offset + 12, new_sid, sizeof(new_sid));
                    if (!rs_msid_write_value(value, original_size)
                        || !(size = sizeof(value), rs_msid_read_value(value, &size))
                        || size != original_size
                        || memcmp(value, expected, offset) != 0
                        || memcmp(value + offset + 12, new_sid, sizeof(new_sid)) != 0
                        || memcmp(value + offset + 24, expected + offset + 24,
                            size - offset - 24) != 0) {
                        fwprintf(out, L"fail %lu\n", GetLastError());
                    } else {
                        wchar_t text[64];
                        rs_msid_format(new_sid, text, _countof(text));
                        fwprintf(out, L"ok %ls\n", text);
                        ok = 1;
                    }
                }
            }
        }
    } else if (!_wcsicmp(argv[2], L"restore") && argc >= 9) {
        ULONG old_sid[3];
        ULONG new_sid[3];
        ULONG current[3];
        UCHAR backup_value[RS_MSID_VALUE_CAP];
        DWORD backup_size = 0;
        int loaded;
        old_sid[0] = wcstoul(argv[3], NULL, 10);
        old_sid[1] = wcstoul(argv[4], NULL, 10);
        old_sid[2] = wcstoul(argv[5], NULL, 10);
        new_sid[0] = wcstoul(argv[6], NULL, 10);
        new_sid[1] = wcstoul(argv[7], NULL, 10);
        new_sid[2] = wcstoul(argv[8], NULL, 0);
        size = sizeof(value);
        loaded = rs_msid_load_backup(backup, backup_value, &backup_size);

        if (rs_msid_read_value(value, &size) && rs_msid_locate_domain(value, size, &offset)) {
            memcpy(current, value + offset + 12, sizeof(current));
            if (rs_msid_same(current, old_sid)) {
                wchar_t text[64];
                rs_msid_format(old_sid, text, _countof(text));
                fwprintf(out, L"ok %ls\n", text);
                ok = 1;
            } else if (!rs_msid_same(current, new_sid)) {
                fwprintf(out, L"fail 0 unexpected-sid\n");
            } else if (loaded == 1) {
                /* Byte-exact original from the backup. */
                if (backup_size == size
                    && (memcpy(value, backup_value, size), 1)
                    && rs_msid_write_value(value, size)
                    && (size = sizeof(value), rs_msid_read_value(value, &size))
                    && size == backup_size
                    && memcmp(value, backup_value, size) == 0) {
                    wchar_t text[64];
                    rs_msid_format(old_sid, text, _countof(text));
                    fwprintf(out, L"ok %ls\n", text);
                    ok = 1;
                } else {
                    fwprintf(out, L"fail %lu\n", GetLastError());
                }
            } else if (loaded == 0) {
                /* Pre-backup journal: reconstructing the SID is all we have. */
                memcpy(value + offset + 12, old_sid, sizeof(old_sid));
                if (rs_msid_write_value(value, size)
                    && rs_msid_current(current) && rs_msid_same(current, old_sid)) {
                    wchar_t text[64];
                    rs_msid_format(old_sid, text, _countof(text));
                    fwprintf(out, L"ok %ls\n", text);
                    ok = 1;
                } else {
                    fwprintf(out, L"fail %lu\n", GetLastError());
                }
            } else {
                fwprintf(out, L"fail 0 bad-backup\n");
            }
        }
    } else if (!_wcsicmp(argv[2], L"check")) {
        ULONG domain[3];
        ULONG matching = 0;
        ULONG differing = 0;
        if (rs_msid_current(domain)
            && rs_msid_account_audit(domain, &matching, &differing)) {
            fwprintf(out, L"ok accounts %lu %lu\n", matching, differing);
            ok = 1;
        }
    }

    if (!ok && ftell(out) <= 0)
        fwprintf(out, L"fail %lu\n", GetLastError());
    fclose(out);
    return ok ? 0 : 1;
}

/* Runs "msid-worker <args>" as SYSTEM and returns the worker's answer. */
static int rs_msid_system(const wchar_t* args, wchar_t* answer,
    size_t capacity)
{
    wchar_t module[MAX_PATH];
    wchar_t directory[MAX_PATH * 2];
    wchar_t journal_path[MAX_PATH * 2];
    wchar_t result[MAX_PATH * 2];
    wchar_t backup[MAX_PATH * 2];
    wchar_t command[2048];
    STARTUPINFOW startup;
    PROCESS_INFORMATION process;
    DWORD index;

    answer[0] = 0;
    if (!GetModuleFileNameW(NULL, module, MAX_PATH) ||
        !rs_msid_paths(directory, journal_path, result, backup))
        return 0;
    DeleteFileW(result);

    /* Delete any stale task, then create, run and remove a one-shot one. */
    _snwprintf_s(command, _countof(command), _TRUNCATE,
        L"schtasks.exe /delete /tn %s /f", RS_MSID_TASK);
    ZeroMemory(&startup, sizeof(startup));
    startup.cb = sizeof(startup);
    ZeroMemory(&process, sizeof(process));
    if (CreateProcessW(NULL, command, NULL, NULL, FALSE,
            CREATE_NO_WINDOW, NULL, NULL, &startup, &process)) {
        WaitForSingleObject(process.hProcess, 15000);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    _snwprintf_s(command, _countof(command), _TRUNCATE,
        L"schtasks.exe /create /tn %s /ru SYSTEM /sc ONCE /st 00:00 /tr "
        L"\"\\\"%s\\\" msid-worker %s\" /f", RS_MSID_TASK, module, args);
    ZeroMemory(&startup, sizeof(startup));
    startup.cb = sizeof(startup);
    ZeroMemory(&process, sizeof(process));
    if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
            NULL, NULL, &startup, &process))
        return 0;
    WaitForSingleObject(process.hProcess, 15000);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);

    _snwprintf_s(command, _countof(command), _TRUNCATE,
        L"schtasks.exe /run /tn %s", RS_MSID_TASK);
    ZeroMemory(&startup, sizeof(startup));
    startup.cb = sizeof(startup);
    ZeroMemory(&process, sizeof(process));
    if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
            NULL, NULL, &startup, &process))
        return 0;
    WaitForSingleObject(process.hProcess, 15000);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);

    for (index = 0; index < 100; ++index) {
        HANDLE file = CreateFileW(result, GENERIC_READ, FILE_SHARE_READ,
            NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE) {
            char buffer[256];
            DWORD read = 0;
            ReadFile(file, buffer, sizeof(buffer) - 1, &read, NULL);
            CloseHandle(file);
            buffer[read] = 0;
            if (MultiByteToWideChar(CP_ACP, 0, buffer, -1, answer,
                    (int)capacity) > 0) {
                DeleteFileW(result);
                break;
            }
        }
        Sleep(200);
    }
    _snwprintf_s(command, _countof(command), _TRUNCATE,
        L"schtasks.exe /delete /tn %s /f", RS_MSID_TASK);
    ZeroMemory(&startup, sizeof(startup));
    startup.cb = sizeof(startup);
    ZeroMemory(&process, sizeof(process));
    if (CreateProcessW(NULL, command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
            NULL, NULL, &startup, &process)) {
        WaitForSingleObject(process.hProcess, 15000);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    return answer[0] != 0;
}

static int rs_msid_read(wchar_t* text, size_t capacity)
{
    wchar_t answer[128];
    if (!rs_msid_system(L"read", answer, _countof(answer)))
        return 0;
    if (wcsncmp(answer, L"ok ", 3) != 0)
        return 0;
    wcsncpy_s(text, capacity, answer + 3, _TRUNCATE);
    while (text[0] && (text[wcslen(text) - 1] == L'\n'
        || text[wcslen(text) - 1] == L'\r'))
        text[wcslen(text) - 1] = 0;
    return text[0] != 0;
}

static int rs_msid_write(const ULONG old_sid[3], const ULONG new_sid[3],
    int restore)
{
    wchar_t answer[128];
    wchar_t args[192];
    _snwprintf_s(args, _countof(args), _TRUNCATE,
        L"%ls %lu %lu %lu %lu %lu %lu",
        restore ? L"restore" : L"apply",
        old_sid[0], old_sid[1], old_sid[2],
        new_sid[0], new_sid[1], new_sid[2]);
    if (!rs_msid_system(args, answer, _countof(answer)))
        return 0;
    return wcsncmp(answer, L"ok ", 3) == 0;
}

/* --- command line -------------------------------------------------------- */

int rs_msid_state(void)
{
    wchar_t directory[MAX_PATH * 2];
    wchar_t journal_path[MAX_PATH * 2];
    wchar_t result[MAX_PATH * 2];
    wchar_t backup[MAX_PATH * 2];
    RS_MSID_JOURNAL journal;
    wchar_t current[128];
    wchar_t original[64];

    if (!rs_msid_paths(directory, journal_path, result, backup))
        return -1;
    if (rs_msid_load(journal_path, &journal) != 1)
        return -1;
    if (!rs_msid_read(current, _countof(current)))
        return -1;
    rs_msid_format(journal.Original, original, _countof(original));
    if (wcscmp(current, original) == 0)
        return 0;
    return 1;
}

int rs_msid_command(int argc, wchar_t** argv)
{
    wchar_t directory[MAX_PATH * 2];
    wchar_t journal_path[MAX_PATH * 2];
    wchar_t result[MAX_PATH * 2];
    wchar_t backup[MAX_PATH * 2];
    RS_MSID_JOURNAL journal;
    wchar_t current[128];
    ULONG current_sid[3];
    int loaded;

    if (!rs_msid_paths(directory, journal_path, result, backup))
        return 1;
    if (!_wcsicmp(argv[1], L"msid-worker"))
        return rs_msid_worker(argc, argv);

    ZeroMemory(&journal, sizeof(journal));
    loaded = rs_msid_load(journal_path, &journal);
    if (!rs_msid_read(current, _countof(current))
        || !rs_msid_parse(current, current_sid)) {
        fwprintf(stderr, L"MachineSid: could not read the SAM domain SID.\n");
        return 1;
    }
    if (argc < 3 || !_wcsicmp(argv[2], L"status")) {
        wprintf(L"MachineSid: current %ls\n", current);
        if (loaded == 1) {
            wchar_t original[64];
            rs_msid_format(journal.Original, original, _countof(original));
            wprintf(L"MachineSid: original %ls (journaled, %ls)\n", original,
                journal.Applied ? L"applied" : L"not applied");
        }
        return 0;
    }
    if (!_wcsicmp(argv[2], L"check")) {
        wchar_t answer[128];
        if (!rs_msid_system(L"check", answer, _countof(answer))
            || wcsncmp(answer, L"ok accounts ", 12) != 0) {
            fwprintf(stderr, L"MachineSid: account audit failed.\n");
            return 1;
        }
        {
            unsigned long matching = 0;
            unsigned long differing = 0;
            if (swscanf_s(answer + 12, L"%lu %lu", &matching, &differing) == 2) {
                wprintf(L"MachineSid: %lu account SID(s) match the domain, "
                    L"%lu differ.\n", matching, differing);
                if (differing)
                    wprintf(L"MachineSid: differing prefixes are expected after a "
                        L"re-seed; profiles stay on the account SIDs.\n");
            }
        }
        return 0;
    }
    if (!_wcsicmp(argv[2], L"random")) {
        ULONG sub[3];
        wchar_t text[64];
        HCRYPTPROV provider = 0;
        if (loaded == 1 && journal.Applied) {
            if (!rs_msid_same(journal.Original, current_sid)) {
                wprintf(L"MachineSid: already applied (%ls)\n", current);
                return 0;
            }
            journal.Applied = 0;
            if (!rs_msid_save(journal_path, &journal))
                return 1;
        }
        if (loaded != 1
            || (loaded == 1 && !rs_msid_same(journal.Original, current_sid))) {
            /* A journal from another machine or an already-changed value: keep
             * the SID we are about to overwrite as the original. */
            rs_msid_journal_init(&journal, current_sid);
            if (!rs_msid_save(journal_path, &journal))
                return 1;
        }
        if (!CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_FULL,
                CRYPT_VERIFYCONTEXT)
            || !CryptGenRandom(provider, sizeof(sub), (BYTE*)sub)) {
            if (provider)
                CryptReleaseContext(provider, 0);
            fwprintf(stderr, L"MachineSid: random generation failed.\n");
            return 1;
        }
        CryptReleaseContext(provider, 0);
        /* Keep the values plausible: non-zero and below 2^31. */
        sub[0] = (sub[0] & 0x7FFFFFFF) | 1;
        sub[1] = (sub[1] & 0x7FFFFFFF) | 1;
        sub[2] = (sub[2] & 0x7FFFFFFF) | 1;
        if (rs_msid_same(sub, journal.Original))
            sub[2] ^= 0x01000000UL;
        /* Journal first: the original is durable before SAM changes. */
        if (!rs_msid_save(journal_path, &journal)) {
            fwprintf(stderr, L"MachineSid: journal could not be saved.\n");
            return 1;
        }
        if (!rs_msid_write(journal.Original, sub, 0)) {
            fwprintf(stderr, L"MachineSid: write failed.\n");
            return 1;
        }
        rs_msid_format(sub, text, _countof(text));
        journal.Applied = 1;
        memcpy(journal.Replacement, sub, sizeof(journal.Replacement));
        if (!rs_msid_save(journal_path, &journal))
            return 1;
        wprintf(L"MachineSid: applied %ls (original %ls kept in the journal)\n",
            text, current);
        return 0;
    }
    if (!_wcsicmp(argv[2], L"set") && argc >= 6) {
        ULONG sub[3];
        wchar_t text[64];
        sub[0] = wcstoul(argv[3], NULL, 10);
        sub[1] = wcstoul(argv[4], NULL, 10);
        sub[2] = wcstoul(argv[5], NULL, 10);
        if (loaded == 1 && journal.Applied) {
            if (!rs_msid_same(journal.Original, current_sid)) {
                wprintf(L"MachineSid: already applied (%ls)\n", current);
                return 0;
            }
            journal.Applied = 0;
            if (!rs_msid_save(journal_path, &journal))
                return 1;
        }
        if (loaded != 1
            || (loaded == 1 && !rs_msid_same(journal.Original, current_sid))) {
            rs_msid_journal_init(&journal, current_sid);
            if (!rs_msid_save(journal_path, &journal))
                return 1;
        }
        if (rs_msid_same(sub, journal.Original)) {
            fwprintf(stderr, L"MachineSid: the replacement must differ.\n");
            return 1;
        }
        if (!rs_msid_write(journal.Original, sub, 0)) {
            fwprintf(stderr, L"MachineSid: write failed.\n");
            return 1;
        }
        rs_msid_format(sub, text, _countof(text));
        journal.Applied = 1;
        memcpy(journal.Replacement, sub, sizeof(journal.Replacement));
        if (!rs_msid_save(journal_path, &journal))
            return 1;
        wprintf(L"MachineSid: set %ls\n", text);
        return 0;
    }
    if (!_wcsicmp(argv[2], L"restore")) {
        wchar_t text[64];
        ULONG applied[3];
        if (loaded != 1) {
            fwprintf(stderr, L"MachineSid: no journal to restore.\n");
            return 1;
        }
        /* The journal's replacement, or whatever is live for a v1 journal. */
        if (rs_msid_same(journal.Replacement, current_sid))
            memcpy(applied, journal.Replacement, sizeof(applied));
        else
            memcpy(applied, current_sid, sizeof(applied));
        if (!rs_msid_write(journal.Original, applied, 1)) {
            fwprintf(stderr, L"MachineSid: restore failed.\n");
            return 1;
        }
        rs_msid_format(journal.Original, text, _countof(text));
        wprintf(L"MachineSid: restored %ls\n", text);
        journal.Applied = 0;
        return rs_msid_save(journal_path, &journal) ? 0 : 1;
    }
    fwprintf(stderr,
        L"Use machinesid, machinesid random, machinesid check, or machinesid restore.\n");
    return 2;
}
