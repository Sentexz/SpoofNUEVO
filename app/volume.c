#include "volume.h"

#include <stdio.h>
#include <string.h>
#include <winioctl.h>

#define RS_VOLUME_BOOT_PREFIX_SIZE 512u
#define RS_VOLUME_NTFS_OEM_OFFSET 3u
#define RS_VOLUME_BYTES_PER_SECTOR_OFFSET 0x0Bu
#define RS_VOLUME_TOTAL_SECTORS_OFFSET 0x28u
#define RS_VOLUME_SERIAL_OFFSET 0x48u
#define RS_VOLUME_SERIAL_SIZE 4u
#define RS_VOLUME_CANDIDATE_MAX 2

static void rs_clear_error(wchar_t* error, size_t error_capacity)
{
    if (error != NULL && error_capacity != 0) {
        error[0] = L'\0';
    }
}

static void rs_set_error(
    wchar_t* error,
    size_t error_capacity,
    const wchar_t* message)
{
    if (error != NULL && error_capacity != 0) {
        wcsncpy_s(error, error_capacity, message, _TRUNCATE);
    }
}

static void rs_set_win32_error(
    wchar_t* error,
    size_t error_capacity,
    const wchar_t* operation,
    DWORD error_code)
{
    WCHAR detail[256];
    DWORD detail_length;

    if (error == NULL || error_capacity == 0) {
        return;
    }

    detail[0] = L'\0';
    detail_length = FormatMessageW(
        FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS |
            FORMAT_MESSAGE_MAX_WIDTH_MASK,
        NULL,
        error_code,
        MAKELANGID(LANG_ENGLISH, SUBLANG_DEFAULT),
        detail,
        (DWORD)(sizeof(detail) / sizeof(detail[0])),
        NULL);

    while (detail_length != 0 &&
           (detail[detail_length - 1] == L'\r' ||
            detail[detail_length - 1] == L'\n')) {
        detail[--detail_length] = L'\0';
    }

    if (detail_length != 0) {
        _snwprintf_s(
            error,
            error_capacity,
            _TRUNCATE,
            L"%ls: %ls (Win32 error %lu)",
            operation,
            detail,
            error_code);
    } else {
        _snwprintf_s(
            error,
            error_capacity,
            _TRUNCATE,
            L"%ls (Win32 error %lu)",
            operation,
            error_code);
    }
}

static void rs_set_write_error(
    wchar_t* error,
    size_t error_capacity,
    const wchar_t* operation,
    DWORD write_error,
    DWORD rollback_error)
{
    WCHAR write_message[384];

    if (error == NULL || error_capacity == 0) {
        return;
    }

    write_message[0] = L'\0';
    rs_set_win32_error(
        write_message,
        sizeof(write_message) / sizeof(write_message[0]),
        operation,
        write_error);

    if (rollback_error == ERROR_SUCCESS) {
        _snwprintf_s(
            error,
            error_capacity,
            _TRUNCATE,
            L"%ls. Best-effort rollback of the boot sector succeeded",
            write_message);
    } else {
        _snwprintf_s(
            error,
            error_capacity,
            _TRUNCATE,
            L"%ls. Best-effort rollback also failed (Win32 error %lu); "
            L"the boot sector may be inconsistent",
            write_message,
            rollback_error);
    }
}

static WORD rs_read_le16(const UCHAR* bytes)
{
    return (WORD)((WORD)bytes[0] | ((WORD)bytes[1] << 8));
}

static DWORD rs_read_le32(const UCHAR* bytes)
{
    return (DWORD)bytes[0] |
           ((DWORD)bytes[1] << 8) |
           ((DWORD)bytes[2] << 16) |
           ((DWORD)bytes[3] << 24);
}

static ULONGLONG rs_read_le64(const UCHAR* bytes)
{
    ULONGLONG value = 0;
    int index;

    for (index = 7; index >= 0; --index) {
        value = (value << 8) | (ULONGLONG)bytes[index];
    }
    return value;
}

static void rs_write_le32(UCHAR* bytes, DWORD value)
{
    bytes[0] = (UCHAR)(value & 0xffu);
    bytes[1] = (UCHAR)((value >> 8) & 0xffu);
    bytes[2] = (UCHAR)((value >> 16) & 0xffu);
    bytes[3] = (UCHAR)((value >> 24) & 0xffu);
}

static int rs_is_drive_letter(wchar_t value)
{
    return (value >= L'A' && value <= L'Z') ||
           (value >= L'a' && value <= L'z');
}

static wchar_t rs_upper_drive(wchar_t value)
{
    if (value >= L'a' && value <= L'z') {
        return (wchar_t)(value - (L'a' - L'A'));
    }
    return value;
}

static int rs_normalize_root(const wchar_t* root, WCHAR normalized[4])
{
    if (root == NULL || !rs_is_drive_letter(root[0]) || root[1] != L':') {
        return 0;
    }

    if (root[2] == L'\0') {
        normalized[0] = (WCHAR)rs_upper_drive(root[0]);
        normalized[1] = L':';
        normalized[2] = L'\\';
        normalized[3] = L'\0';
        return 1;
    }

    if (root[2] == L'\\' && root[3] == L'\0') {
        normalized[0] = (WCHAR)rs_upper_drive(root[0]);
        normalized[1] = L':';
        normalized[2] = L'\\';
        normalized[3] = L'\0';
        return 1;
    }

    return 0;
}

static int rs_is_supported_sector_size(DWORD sector_size)
{
    return sector_size == 512u || sector_size == 1024u ||
           sector_size == 2048u || sector_size == 4096u;
}

static int rs_parse_ntfs_prefix(const UCHAR* sector, DWORD* sector_size)
{
    DWORD parsed_size;

    if (memcmp(sector + RS_VOLUME_NTFS_OEM_OFFSET, "NTFS    ", 8) != 0) {
        return 0;
    }

    parsed_size = (DWORD)rs_read_le16(
        sector + RS_VOLUME_BYTES_PER_SECTOR_OFFSET);
    if (!rs_is_supported_sector_size(parsed_size)) {
        return 0;
    }

    *sector_size = parsed_size;
    return 1;
}

static int rs_is_expected_ntfs_sector(const UCHAR* sector, DWORD expected_size)
{
    DWORD actual_size;

    return rs_is_supported_sector_size(expected_size) &&
           rs_parse_ntfs_prefix(sector, &actual_size) &&
           actual_size == expected_size;
}

/* Two boot sectors are a mirror when they agree everywhere except the serial,
 * which is the only field this tool rewrites. */
static int rs_is_mirror(const UCHAR* left, const UCHAR* right, DWORD sector_size)
{
    return memcmp(left, right, RS_VOLUME_SERIAL_OFFSET) == 0 &&
           memcmp(
               left + RS_VOLUME_SERIAL_OFFSET + RS_VOLUME_SERIAL_SIZE,
               right + RS_VOLUME_SERIAL_OFFSET + RS_VOLUME_SERIAL_SIZE,
               sector_size - RS_VOLUME_SERIAL_OFFSET - RS_VOLUME_SERIAL_SIZE) == 0;
}

static int rs_is_valid_job(const RS_VOLUME_JOB* job)
{
    WCHAR normalized[4];

    if (job == NULL ||
        !rs_normalize_root(job->Root, normalized) ||
        job->Root[0] != normalized[0] ||
        job->Root[1] != normalized[1] ||
        job->Root[2] != normalized[2] ||
        job->Root[3] != normalized[3] ||
        !rs_is_expected_ntfs_sector(job->OriginalSector, job->SectorSize)) {
        return 0;
    }

    return job->OriginalSerial ==
           rs_read_le32(job->OriginalSector + RS_VOLUME_SERIAL_OFFSET);
}

static DWORD rs_check_system_volume(const wchar_t* root, int* is_system)
{
    WCHAR windows_directory[MAX_PATH + 1];
    DWORD length;

    *is_system = 0;
    length = GetWindowsDirectoryW(
        windows_directory,
        (DWORD)(sizeof(windows_directory) / sizeof(windows_directory[0])));
    if (length == 0) {
        return GetLastError();
    }
    if (length >= (DWORD)(sizeof(windows_directory) / sizeof(windows_directory[0]))) {
        return ERROR_BUFFER_OVERFLOW;
    }

    if (!rs_is_drive_letter(windows_directory[0]) ||
        windows_directory[1] != L':' || windows_directory[2] != L'\\') {
        return ERROR_INVALID_NAME;
    }

    *is_system = rs_upper_drive(root[0]) ==
                 rs_upper_drive(windows_directory[0]);
    return ERROR_SUCCESS;
}

static HANDLE rs_open_volume(const wchar_t* root)
{
    WCHAR device_path[7] = {
        L'\\', L'\\', L'.', L'\\', L'C', L':', L'\0'
    };

    device_path[4] = (WCHAR)rs_upper_drive(root[0]);
    return CreateFileW(
        device_path,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        0,
        NULL);
}

/* NTFS keeps the backup boot sector in the last sector of the partition, which
 * on a volume formatted by Windows sits one sector past the end of the file
 * system. A normal volume handle stops at the file-system end, so the read or
 * write is refused; this IOCTL lifts the boundary check for the handle and is
 * the only way to reach that sector without going through the physical disk. */
static void rs_allow_extended_io(HANDLE volume)
{
    DWORD returned = 0;

    DeviceIoControl(
        volume,
        FSCTL_ALLOW_EXTENDED_DASD_IO,
        NULL,
        0,
        NULL,
        0,
        &returned,
        NULL);
}

static DWORD rs_read_sector_at(
    HANDLE volume,
    ULONGLONG offset,
    UCHAR* sector,
    DWORD sector_size)
{
    LARGE_INTEGER position;
    DWORD bytes_read;

    position.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(volume, position, NULL, FILE_BEGIN)) {
        return GetLastError();
    }

    if (!ReadFile(volume, sector, sector_size, &bytes_read, NULL)) {
        return GetLastError();
    }
    if (bytes_read != sector_size) {
        return ERROR_READ_FAULT;
    }

    return ERROR_SUCCESS;
}

static DWORD rs_write_sector_at(
    HANDLE volume,
    ULONGLONG offset,
    const UCHAR* sector,
    DWORD sector_size)
{
    LARGE_INTEGER position;
    DWORD bytes_written;

    position.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(volume, position, NULL, FILE_BEGIN)) {
        return GetLastError();
    }

    if (!WriteFile(volume, sector, sector_size, &bytes_written, NULL)) {
        return GetLastError();
    }
    if (bytes_written != sector_size) {
        return ERROR_WRITE_FAULT;
    }

    return ERROR_SUCCESS;
}

static DWORD rs_write_and_flush_at(
    HANDLE volume,
    ULONGLONG offset,
    const UCHAR* sector,
    DWORD sector_size)
{
    DWORD result = rs_write_sector_at(volume, offset, sector, sector_size);

    if (result != ERROR_SUCCESS) {
        return result;
    }
    if (!FlushFileBuffers(volume)) {
        return GetLastError();
    }

    return ERROR_SUCCESS;
}

static DWORD rs_read_sector(HANDLE volume, UCHAR* sector, DWORD sector_size)
{
    return rs_read_sector_at(volume, 0, sector, sector_size);
}

static DWORD rs_write_and_flush(
    HANDLE volume,
    const UCHAR* sector,
    DWORD sector_size)
{
    return rs_write_and_flush_at(volume, 0, sector, sector_size);
}

static DWORD rs_volume_length(HANDLE volume, ULONGLONG* length)
{
    GET_LENGTH_INFORMATION information;
    DWORD returned = 0;

    ZeroMemory(&information, sizeof(information));
    if (!DeviceIoControl(
            volume,
            IOCTL_DISK_GET_LENGTH_INFO,
            NULL,
            0,
            &information,
            sizeof(information),
            &returned,
            NULL)) {
        return GetLastError();
    }
    if (information.Length.QuadPart <= 0) {
        return ERROR_INVALID_DATA;
    }

    *length = (ULONGLONG)information.Length.QuadPart;
    return ERROR_SUCCESS;
}

/* Resolves the backup sector. The BPB total-sector field counts the usable
 * sectors, so the backup lives at total * sector_size; a volume that counts the
 * backup in gets the same answer from the second candidate. The offset is
 * confirmed by reading it and checking that the sector is NTFS and mirrors the
 * primary, so a stale field cannot silently point elsewhere. When neither
 * candidate holds a mirror the backup is rebuilt at the first one. */
static DWORD rs_backup_locate(
    HANDLE volume,
    const UCHAR* primary,
    DWORD sector_size,
    ULONGLONG* offset,
    UCHAR* backup,
    int* rebuilt)
{
    ULONGLONG candidates[RS_VOLUME_CANDIDATE_MAX];
    ULONGLONG total;
    ULONGLONG length = 0;
    DWORD candidate_count = 0;
    DWORD result;
    DWORD index;

    *rebuilt = 0;
    total = rs_read_le64(primary + RS_VOLUME_TOTAL_SECTORS_OFFSET);
    if (total < 2) {
        return ERROR_INVALID_DATA;
    }

    candidates[candidate_count++] = total * (ULONGLONG)sector_size;
    candidates[candidate_count++] = (total - 1) * (ULONGLONG)sector_size;

    if (rs_volume_length(volume, &length) == ERROR_SUCCESS &&
        candidates[0] + (ULONGLONG)sector_size >
            length + (ULONGLONG)sector_size * 2) {
        return ERROR_INVALID_DATA;
    }

    for (index = 0; index < candidate_count; ++index) {
        if (index != 0 && candidates[index] == candidates[0]) {
            continue;
        }
        result = rs_read_sector_at(volume, candidates[index], backup,
            sector_size);
        if (result != ERROR_SUCCESS) {
            continue;
        }
        if (rs_is_expected_ntfs_sector(backup, sector_size) &&
            rs_is_mirror(backup, primary, sector_size)) {
            *offset = candidates[index];
            return ERROR_SUCCESS;
        }
    }

    *offset = candidates[0];
    CopyMemory(backup, primary, sector_size);
    *rebuilt = 1;
    return ERROR_SUCCESS;
}

/* A lock is enough to own sector 0; dismounting is only needed to invalidate
 * every open handle on a volume that is about to be rewritten wholesale. On the
 * system volume a dismount makes running applications lose their handles, so the
 * caller asks for lock-only there. */
static DWORD rs_lock_volume(HANDLE volume, int* locked, int dismount)
{
    DWORD bytes_returned;

    *locked = 0;
    if (!DeviceIoControl(
            volume,
            FSCTL_LOCK_VOLUME,
            NULL,
            0,
            NULL,
            0,
            &bytes_returned,
            NULL)) {
        return GetLastError();
    }

    *locked = 1;
    if (dismount && !DeviceIoControl(
            volume,
            FSCTL_DISMOUNT_VOLUME,
            NULL,
            0,
            NULL,
            0,
            &bytes_returned,
            NULL)) {
        return GetLastError();
    }

    return ERROR_SUCCESS;
}

static void rs_unlock_and_close(HANDLE volume, int locked)
{
    DWORD bytes_returned;

    if (volume == INVALID_HANDLE_VALUE) {
        return;
    }

    if (locked) {
        DeviceIoControl(
            volume,
            FSCTL_UNLOCK_VOLUME,
            NULL,
            0,
            NULL,
            0,
            &bytes_returned,
            NULL);
    }
    CloseHandle(volume);
}

static int rs_root_is_system(const wchar_t* root)
{
    int is_system = 0;
    return rs_check_system_volume(root, &is_system) == ERROR_SUCCESS &&
        is_system;
}

int rs_volume_capture(
    const wchar_t* root,
    int allow_system_volume,
    RS_VOLUME_JOB* job,
    wchar_t* error,
    size_t error_capacity)
{
    WCHAR normalized[4];
    HANDLE volume = INVALID_HANDLE_VALUE;
    DWORD sector_size;
    DWORD result;
    int is_system;
    int success = 0;

    rs_clear_error(error, error_capacity);
    if (job == NULL) {
        rs_set_error(error, error_capacity, L"The volume job pointer is null");
        return 0;
    }
    ZeroMemory(job, sizeof(*job));

    if (!rs_normalize_root(root, normalized)) {
        rs_set_error(
            error,
            error_capacity,
            L"The volume root must be a drive root such as C:\\ or C:");
        return 0;
    }

    result = rs_check_system_volume(normalized, &is_system);
    if (result != ERROR_SUCCESS) {
        rs_set_win32_error(
            error,
            error_capacity,
            L"Could not identify the Windows system volume",
            result);
        return 0;
    }
    if (is_system && !allow_system_volume) {
        rs_set_error(
            error,
            error_capacity,
            L"The selected volume contains the Windows system directory; "
            L"pass a nonzero allow_system_volume value to override");
        return 0;
    }

    volume = rs_open_volume(normalized);
    if (volume == INVALID_HANDLE_VALUE) {
        rs_set_win32_error(
            error,
            error_capacity,
            L"Could not open the NTFS volume for read/write access",
            GetLastError());
        return 0;
    }

    rs_allow_extended_io(volume);

    result = rs_read_sector(
        volume,
        job->OriginalSector,
        RS_VOLUME_BOOT_PREFIX_SIZE);
    if (result != ERROR_SUCCESS) {
        rs_set_win32_error(
            error,
            error_capacity,
            L"Could not read the volume boot sector",
            result);
        goto cleanup;
    }

    if (!rs_parse_ntfs_prefix(job->OriginalSector, &sector_size)) {
        rs_set_error(
            error,
            error_capacity,
            L"The volume is not NTFS or has an unsupported bytes-per-sector value");
        goto cleanup;
    }

    if (sector_size > RS_VOLUME_BOOT_PREFIX_SIZE) {
        result = rs_read_sector(volume, job->OriginalSector, sector_size);
        if (result != ERROR_SUCCESS) {
            rs_set_win32_error(
                error,
                error_capacity,
                L"Could not read the complete NTFS boot sector",
                result);
            goto cleanup;
        }
    }

    job->Root[0] = normalized[0];
    job->Root[1] = normalized[1];
    job->Root[2] = normalized[2];
    job->Root[3] = normalized[3];
    job->SectorSize = sector_size;
    job->OriginalSerial = rs_read_le32(
        job->OriginalSector + RS_VOLUME_SERIAL_OFFSET);
    job->ReplacementSerial = 0;
    success = 1;

cleanup:
    if (volume != INVALID_HANDLE_VALUE) {
        CloseHandle(volume);
    }
    if (!success) {
        ZeroMemory(job, sizeof(*job));
    }
    return success;
}

int rs_volume_apply(
    RS_VOLUME_JOB* job,
    DWORD replacement,
    wchar_t* error,
    size_t error_capacity)
{
    UCHAR current_sector[RS_VOLUME_SECTOR_MAX];
    UCHAR write_sector[RS_VOLUME_SECTOR_MAX];
    UCHAR backup_sector[RS_VOLUME_SECTOR_MAX];
    UCHAR backup_write[RS_VOLUME_SECTOR_MAX];
    ULONGLONG backup_offset = 0;
    HANDLE volume = INVALID_HANDLE_VALUE;
    DWORD result;
    DWORD rollback_result;
    int locked = 0;
    int rebuilt = 0;
    int success = 0;
    int system_volume;

    rs_clear_error(error, error_capacity);
    if (job == NULL) {
        rs_set_error(error, error_capacity, L"The volume job pointer is null");
        return 0;
    }
    if (!rs_is_valid_job(job)) {
        rs_set_error(
            error,
            error_capacity,
            L"The volume job is invalid or its captured sector is inconsistent");
        return 0;
    }
    if (job->ReplacementSerial != 0 && job->ReplacementSerial != replacement) {
        rs_set_error(
            error,
            error_capacity,
            L"The volume job contains a different replacement serial; restore it first");
        return 0;
    }
    if (replacement == 0 || replacement == job->OriginalSerial) {
        rs_set_error(
            error,
            error_capacity,
            L"The replacement serial must be nonzero and differ from the original");
        return 0;
    }

    volume = rs_open_volume(job->Root);
    if (volume == INVALID_HANDLE_VALUE) {
        rs_set_win32_error(
            error,
            error_capacity,
            L"Could not open the captured NTFS volume for writing",
            GetLastError());
        return 0;
    }
    rs_allow_extended_io(volume);

    system_volume = rs_root_is_system(job->Root);
    result = rs_lock_volume(volume, &locked, !system_volume);
    if (result != ERROR_SUCCESS) {
        if (!locked && result == ERROR_ACCESS_DENIED && system_volume) {
            fwprintf(stderr,
                L"  %s system volume is in use; writing the validated boot sector without a lock.\n",
                job->Root);
        } else {
            rs_set_win32_error(
                error,
                error_capacity,
                locked ? L"FSCTL_DISMOUNT_VOLUME failed" :
                         L"FSCTL_LOCK_VOLUME failed",
                result);
            goto cleanup;
        }
    }

    result = rs_read_sector(volume, current_sector, job->SectorSize);
    if (result != ERROR_SUCCESS) {
        rs_set_win32_error(
            error,
            error_capacity,
            L"Could not validate the current NTFS boot sector",
            result);
        goto cleanup;
    }
    if (!rs_is_expected_ntfs_sector(current_sector, job->SectorSize)) {
        rs_set_error(
            error,
            error_capacity,
            L"The current sector is not NTFS or its sector size has changed");
        goto cleanup;
    }
    if (rs_read_le32(current_sector + RS_VOLUME_SERIAL_OFFSET) !=
        job->OriginalSerial) {
        rs_set_error(
            error,
            error_capacity,
            L"The current volume serial differs from the captured original");
        goto cleanup;
    }
    if (memcmp(current_sector, job->OriginalSector, job->SectorSize) != 0) {
        rs_set_error(
            error,
            error_capacity,
            L"The current NTFS boot sector differs from the captured original; "
            L"capture the volume again before applying");
        goto cleanup;
    }

    result = rs_backup_locate(
        volume,
        current_sector,
        job->SectorSize,
        &backup_offset,
        backup_sector,
        &rebuilt);
    if (result != ERROR_SUCCESS) {
        rs_set_win32_error(
            error,
            error_capacity,
            L"Could not resolve the NTFS backup boot sector position",
            result);
        goto cleanup;
    }
    if (rebuilt) {
        fwprintf(stderr,
            L"  %s backup boot sector did not mirror the primary; rebuilding it.\n",
            job->Root);
    }

    CopyMemory(write_sector, current_sector, job->SectorSize);
    rs_write_le32(write_sector + RS_VOLUME_SERIAL_OFFSET, replacement);
    CopyMemory(backup_write, backup_sector, job->SectorSize);
    rs_write_le32(backup_write + RS_VOLUME_SERIAL_OFFSET, replacement);

    /* The backup goes first. If the machine dies between the two writes the
     * backup already carries the new serial, so a mount that prefers the backup
     * still lands on the new identity instead of reverting to the old one. */
    result = rs_write_and_flush_at(
        volume,
        backup_offset,
        backup_write,
        job->SectorSize);
    if (result != ERROR_SUCCESS) {
        rollback_result = rs_write_and_flush_at(
            volume,
            backup_offset,
            backup_sector,
            job->SectorSize);
        rs_set_write_error(
            error,
            error_capacity,
            L"Writing or flushing the replacement backup boot sector failed",
            result,
            rollback_result);
        goto cleanup;
    }

    result = rs_write_and_flush(volume, write_sector, job->SectorSize);
    if (result != ERROR_SUCCESS) {
        DWORD backup_rollback = rs_write_and_flush_at(
            volume,
            backup_offset,
            backup_sector,
            job->SectorSize);
        rollback_result = rs_write_and_flush(
            volume,
            current_sector,
            job->SectorSize);
        if (rollback_result == ERROR_SUCCESS) {
            rollback_result = backup_rollback;
        }
        rs_set_write_error(
            error,
            error_capacity,
            L"Writing or flushing the replacement NTFS boot sector failed",
            result,
            rollback_result);
        goto cleanup;
    }

    ZeroMemory(current_sector, sizeof(current_sector));
    result = rs_read_sector(volume, current_sector, job->SectorSize);
    if (result != ERROR_SUCCESS) {
        rs_set_win32_error(
            error,
            error_capacity,
            L"The replacement sector was written but could not be read back for verification",
            result);
        goto cleanup;
    }
    if (memcmp(current_sector, write_sector, job->SectorSize) != 0) {
        rs_set_error(
            error,
            error_capacity,
            L"The replacement NTFS boot sector failed read-back verification");
        goto cleanup;
    }

    ZeroMemory(backup_sector, sizeof(backup_sector));
    result = rs_read_sector_at(
        volume,
        backup_offset,
        backup_sector,
        job->SectorSize);
    if (result != ERROR_SUCCESS ||
        memcmp(backup_sector, backup_write, job->SectorSize) != 0) {
        rs_set_error(
            error,
            error_capacity,
            L"The replacement backup boot sector failed read-back verification");
        goto cleanup;
    }

    job->ReplacementSerial = replacement;
    success = 1;

cleanup:
    rs_unlock_and_close(volume, locked);
    return success;
}

int rs_volume_restore(
    RS_VOLUME_JOB* job,
    wchar_t* error,
    size_t error_capacity)
{
    UCHAR current_sector[RS_VOLUME_SECTOR_MAX];
    UCHAR write_sector[RS_VOLUME_SECTOR_MAX];
    UCHAR backup_sector[RS_VOLUME_SECTOR_MAX];
    UCHAR backup_write[RS_VOLUME_SECTOR_MAX];
    ULONGLONG backup_offset = 0;
    HANDLE volume = INVALID_HANDLE_VALUE;
    DWORD result;
    DWORD rollback_result;
    int locked = 0;
    int rebuilt = 0;
    int primary_original = 0;
    int success = 0;
    int system_volume;

    rs_clear_error(error, error_capacity);
    if (job == NULL) {
        rs_set_error(error, error_capacity, L"The volume job pointer is null");
        return 0;
    }
    if (job->ReplacementSerial == 0) {
        rs_set_error(
            error,
            error_capacity,
            L"There is no successful replacement serial to restore");
        return 0;
    }
    if (!rs_is_valid_job(job)) {
        rs_set_error(
            error,
            error_capacity,
            L"The volume job is invalid or its captured sector is inconsistent");
        return 0;
    }

    volume = rs_open_volume(job->Root);
    if (volume == INVALID_HANDLE_VALUE) {
        rs_set_win32_error(
            error,
            error_capacity,
            L"Could not open the captured NTFS volume for restoration",
            GetLastError());
        return 0;
    }
    rs_allow_extended_io(volume);

    system_volume = rs_root_is_system(job->Root);
    result = rs_lock_volume(volume, &locked, !system_volume);
    if (result != ERROR_SUCCESS) {
        if (!locked && result == ERROR_ACCESS_DENIED && system_volume) {
            fwprintf(stderr,
                L"  %s system volume is in use; restoring the validated boot sector without a lock.\n",
                job->Root);
        } else {
            rs_set_win32_error(
                error,
                error_capacity,
                locked ? L"FSCTL_DISMOUNT_VOLUME failed" :
                         L"FSCTL_LOCK_VOLUME failed",
                result);
            goto cleanup;
        }
    }

    result = rs_read_sector(volume, current_sector, job->SectorSize);
    if (result != ERROR_SUCCESS) {
        rs_set_win32_error(
            error,
            error_capacity,
            L"Could not validate the current NTFS boot sector before restoration",
            result);
        goto cleanup;
    }
    if (!rs_is_expected_ntfs_sector(current_sector, job->SectorSize)) {
        rs_set_error(
            error,
            error_capacity,
            L"The current sector is not NTFS or its sector size has changed");
        goto cleanup;
    }

    /* The primary may already be original while the backup still carries the
     * replacement, or the backup may be gone entirely: both cases are repaired
     * rather than refused. */
    primary_original =
        rs_read_le32(current_sector + RS_VOLUME_SERIAL_OFFSET) ==
            job->OriginalSerial &&
        memcmp(current_sector, job->OriginalSector, job->SectorSize) == 0;

    if (!primary_original) {
        if (rs_read_le32(current_sector + RS_VOLUME_SERIAL_OFFSET) !=
            job->ReplacementSerial) {
            rs_set_error(
                error,
                error_capacity,
                L"The current volume serial is not the successful replacement; "
                L"refusing to overwrite an unexpected third-party change");
            goto cleanup;
        }
        if (!rs_is_mirror(current_sector, job->OriginalSector,
                job->SectorSize)) {
            rs_set_error(
                error,
                error_capacity,
                L"The current boot sector differs from the captured original outside "
                L"the serial field; capture the volume again before restoring");
            goto cleanup;
        }
    }

    result = rs_backup_locate(
        volume,
        current_sector,
        job->SectorSize,
        &backup_offset,
        backup_sector,
        &rebuilt);
    if (result != ERROR_SUCCESS) {
        rs_set_win32_error(
            error,
            error_capacity,
            L"Could not resolve the NTFS backup boot sector position",
            result);
        goto cleanup;
    }
    if (rebuilt) {
        fwprintf(stderr,
            L"  %s backup boot sector was missing or out of sync; rebuilding it from the primary.\n",
            job->Root);
    }

    CopyMemory(write_sector, current_sector, job->SectorSize);
    rs_write_le32(write_sector + RS_VOLUME_SERIAL_OFFSET, job->OriginalSerial);
    CopyMemory(backup_write, backup_sector, job->SectorSize);
    rs_write_le32(
        backup_write + RS_VOLUME_SERIAL_OFFSET,
        job->OriginalSerial);

    result = rs_write_and_flush_at(
        volume,
        backup_offset,
        backup_write,
        job->SectorSize);
    if (result != ERROR_SUCCESS) {
        rollback_result = rs_write_and_flush_at(
            volume,
            backup_offset,
            backup_sector,
            job->SectorSize);
        rs_set_write_error(
            error,
            error_capacity,
            L"Writing or flushing the original backup boot sector failed",
            result,
            rollback_result);
        goto cleanup;
    }

    result = rs_write_and_flush(volume, write_sector, job->SectorSize);
    if (result != ERROR_SUCCESS) {
        DWORD backup_rollback = rs_write_and_flush_at(
            volume,
            backup_offset,
            backup_sector,
            job->SectorSize);
        rollback_result = rs_write_and_flush(
            volume,
            current_sector,
            job->SectorSize);
        if (rollback_result == ERROR_SUCCESS) {
            rollback_result = backup_rollback;
        }
        rs_set_write_error(
            error,
            error_capacity,
            L"Writing or flushing the original NTFS boot sector failed",
            result,
            rollback_result);
        goto cleanup;
    }

    ZeroMemory(current_sector, sizeof(current_sector));
    result = rs_read_sector(volume, current_sector, job->SectorSize);
    if (result != ERROR_SUCCESS) {
        rs_set_win32_error(
            error,
            error_capacity,
            L"The original sector was written but could not be read back for verification",
            result);
        goto cleanup;
    }
    if (memcmp(current_sector, job->OriginalSector, job->SectorSize) != 0) {
        rs_set_error(
            error,
            error_capacity,
            L"The restored NTFS boot sector failed read-back verification");
        goto cleanup;
    }

    ZeroMemory(backup_sector, sizeof(backup_sector));
    result = rs_read_sector_at(
        volume,
        backup_offset,
        backup_sector,
        job->SectorSize);
    if (result != ERROR_SUCCESS ||
        memcmp(backup_sector, job->OriginalSector, job->SectorSize) != 0) {
        rs_set_error(
            error,
            error_capacity,
            L"The restored backup boot sector failed read-back verification");
        goto cleanup;
    }

    job->ReplacementSerial = 0;
    success = 1;

cleanup:
    rs_unlock_and_close(volume, locked);
    return success;
}

DWORD rs_volume_current_serial(const wchar_t* root)
{
    WCHAR normalized[4];
    DWORD serial = 0;

    if (!rs_normalize_root(root, normalized)) {
        return 0;
    }

    if (!GetVolumeInformationW(
            normalized,
            NULL,
            0,
            &serial,
            NULL,
            NULL,
            NULL,
            0)) {
        return 0;
    }

    return serial;
}

DWORD rs_volume_raw_serial(const wchar_t* root)
{
    WCHAR normalized[4];
    UCHAR sector[RS_VOLUME_BOOT_PREFIX_SIZE];
    HANDLE volume;
    DWORD sector_size;
    DWORD serial = 0;

    if (!rs_normalize_root(root, normalized))
        return 0;
    volume = rs_open_volume(normalized);
    if (volume == INVALID_HANDLE_VALUE)
        return 0;
    rs_allow_extended_io(volume);
    if (rs_read_sector(volume, sector, sizeof(sector)) == ERROR_SUCCESS &&
        rs_parse_ntfs_prefix(sector, &sector_size))
        serial = rs_read_le32(sector + RS_VOLUME_SERIAL_OFFSET);
    CloseHandle(volume);
    return serial;
}