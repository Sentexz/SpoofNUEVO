/* main.c - the engine behind both front ends.
 *
 * Lesson: capture, apply, verify and restore are the same four steps for every
 * vector. The journal is written and flushed before a change is sent, a vector
 * that cannot be read is skipped rather than guessed, and a write that does not
 * read back is rolled back. The GUI does not reimplement any of this: it runs
 * this engine in a child process.
 */
#include <winsock2.h>
#include <windows.h>
#include <winioctl.h>
#include <ntddstor.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <fcntl.h>
#include <io.h>

#include "state.h"
#include "transport.h"
#include "bios.h"
#include "gpu.h"
#include "monitor.h"
#include "machinesid.h"
#include "nic.h"
#include "nicfilt.h"
#include "winid.h"
#include "resources.h"
#include "gui.h"
#include "../shared/smbios_format.h"

#define RS_FIRMWARE_PROVIDER ((DWORD)'RSMB')

typedef struct _RS_OPTIONS {
    int Disk;
    int Firmware;
    int BiosRegistry;
    int MachineGuid;
    int MachineSid;
    int ProductId;
    int Nic;
    int Gpu;
    int Monitor;
    int WinId;
    int Volume;
    int AllowSystemVolume;
    int Yes;
    wchar_t VolumeRoot[4];
} RS_OPTIONS;

static wchar_t g_BackupPath[MAX_PATH * 2];
static wchar_t g_NicPath[MAX_PATH * 2];
static RS_NIC_STATE g_NicItems[RS_NIC_MAX];
static ULONG g_NicCount = 0;
static wchar_t g_BiosPath[MAX_PATH * 2];
static RS_BIOS_STATE g_Bios;
static wchar_t g_GpuPath[MAX_PATH * 2];
static RS_GPU_STATE g_GpuItems[RS_GPU_MAX];
static ULONG g_GpuCount;
static wchar_t g_MonitorPath[MAX_PATH * 2];
static RS_MONITOR_STATE g_MonitorItems[RS_MONITOR_MAX];
static ULONG g_MonitorCount;
static wchar_t g_WinIdPath[MAX_PATH * 2];
static RS_WINID_STATE g_WinId;

static int rs_disk_ids_match(ULONG disk, const char* serial, const char* model,
    const char* revision);

static void rs_usage(void)
{
    wprintf(L"\nMidnight - hardware identity suite\n\n"
        L"  Midnight.exe                     Open the graphical interface.\n"
        L"  Midnight.exe --gui               Open the graphical interface.\n"
        L"  Midnight.exe scan [--volume D:]\n"
        L"  Midnight.exe apply [options] [--yes]\n"
        L"  Midnight.exe verify\n"
        L"  Midnight.exe restore [--yes] [--allow-system-volume]\n"
        L"  Midnight.exe disable\n"
        L"  Midnight.exe nicfilter status|clear\n"
        L"  Midnight.exe gpuid               Show the display adapter identity DXGI sees.\n"
        L"  Midnight.exe selftest\n\n"
        L"Apply defaults: disk, full BIOS identity, network MACs, GPU and monitor identity.\n"
        L"Optional persistent vectors:\n"
        L"  --machine-guid          Also randomize the Windows MachineGuid.\n"
        L"  --machine-sid           Also randomize the local machine SID.\n"
        L"  --product-id            Also randomize the Windows ProductId.\n"
        L"  --volume D:             Change an NTFS volume serial (explicit drive required).\n"
        L"  --allow-system-volume   Permit the selected volume to be the Windows volume.\n"
        L"  --no-disk / --no-firmware / --no-bios-registry / --no-nic\n"
        L"  --no-gpu / --no-monitor / --no-winid\n"
        L"                          Disable a default apply vector.\n\n"
        L"Volume changes require a normal lock and dismount. The tool never forces\n"
        L"a dismount and never changes boot configuration. Backups are stored in:\n"
        L"  %%ProgramData%%\\Midnight\\backup.dat\n");
}

static int rs_backup_location(void)
{
    wchar_t Directory[MAX_PATH * 2];
    if (!rs_state_directory(Directory, _countof(Directory)))
        return 0;
    _snwprintf_s(g_BackupPath, _countof(g_BackupPath), _TRUNCATE,
        L"%s\\backup.dat", Directory);
    _snwprintf_s(g_NicPath, _countof(g_NicPath), _TRUNCATE,
        L"%s\\nic.dat", Directory);
    _snwprintf_s(g_BiosPath, _countof(g_BiosPath), _TRUNCATE,
        L"%s\\bios.dat", Directory);
    _snwprintf_s(g_GpuPath, _countof(g_GpuPath), _TRUNCATE,
        L"%s\\gpu.dat", Directory);
    _snwprintf_s(g_MonitorPath, _countof(g_MonitorPath), _TRUNCATE,
        L"%s\\monitor.dat", Directory);
    _snwprintf_s(g_WinIdPath, _countof(g_WinIdPath), _TRUNCATE,
        L"%s\\winid.dat", Directory);
    return 1;
}

static int rs_load_winid(int allow_missing)
{
    int Result = rs_winid_load(g_WinIdPath, &g_WinId);
    return Result == 1 || (Result == 0 && allow_missing);
}

static int rs_save_winid(void)
{
    return rs_winid_save(g_WinIdPath, &g_WinId);
}

static int rs_load_gpu(int allow_missing)
{
    int Result = rs_gpu_load(g_GpuPath, g_GpuItems, &g_GpuCount);
    if (Result == -1)
        fwprintf(stderr, L"GPU journal could not be validated.\n");
    return Result == 1 || (Result == 0 && allow_missing);
}

static int rs_save_gpu(void)
{
    return rs_gpu_save(g_GpuPath, g_GpuItems, g_GpuCount);
}

static int rs_load_monitor(int allow_missing)
{
    int Result = rs_monitor_load(g_MonitorPath, g_MonitorItems,
        &g_MonitorCount);
    return Result == 1 || (Result == 0 && allow_missing);
}

static int rs_save_monitor(void)
{
    return rs_monitor_save(g_MonitorPath, g_MonitorItems, g_MonitorCount);
}

static int rs_load_bios(int allow_missing)
{
    int Result = rs_bios_load(g_BiosPath, &g_Bios);
    if (Result < 0)
        fwprintf(stderr, L"BIOS identity backup is corrupt: %s\n", g_BiosPath);
    else if (Result == 0 && !allow_missing)
        fwprintf(stderr, L"No BIOS identity backup exists. Run apply before restore.\n");
    return Result == 1 || (Result == 0 && allow_missing);
}

static int rs_save_bios(void)
{
    if (rs_bios_save(g_BiosPath, &g_Bios))
        return 1;
    fwprintf(stderr, L"ERROR: could not atomically save %s (%lu).\n",
        g_BiosPath, GetLastError());
    return 0;
}

static int rs_load_nic(int allow_missing)
{
    int Result;
    g_NicCount = 0;
    Result = rs_nic_load(g_NicPath, g_NicItems, &g_NicCount);
    if (Result < 0)
        fwprintf(stderr, L"NIC backup is truncated or corrupt: %s\n", g_NicPath);
    else if (Result == 0 && !allow_missing)
        fwprintf(stderr, L"No NIC backup exists. Run apply before verify/restore.\n");
    return Result == 1 || (Result == 0 && allow_missing);
}

static int rs_save_nic(void)
{
    if (rs_nic_save(g_NicPath, g_NicItems, g_NicCount))
        return 1;
    fwprintf(stderr, L"ERROR: could not atomically save %s (%lu).\n",
        g_NicPath, GetLastError());
    return 0;
}

static int rs_load_backup(RS_BACKUP* backup, int allow_missing)
{
    int Result;
    if (!rs_backup_location())
        return 0;
    Result = rs_backup_load(g_BackupPath, backup);
    if (Result < 0)
        fwprintf(stderr, L"Backup is missing, truncated, or corrupt: %s\n", g_BackupPath);
    else if (Result == 0 && !allow_missing)
        fwprintf(stderr, L"No backup exists. Run apply before verify/restore.\n");
    return Result == 1 || (Result == 0 && allow_missing);
}

static int rs_save_backup(const RS_BACKUP* backup)
{
    if (rs_backup_save(g_BackupPath, backup))
        return 1;
    fwprintf(stderr, L"ERROR: could not atomically save %s (%lu).\n",
        g_BackupPath, GetLastError());
    return 0;
}

static int rs_confirm(const RS_OPTIONS* options, const wchar_t* action)
{
    wchar_t Answer[16];
    if (options->Yes)
        return 1;
    wprintf(L"\n%s will use the backup in %s.\n", action, g_BackupPath);
    if (options->Volume)
        wprintf(L"The selected NTFS volume must lock and dismount normally; open files may prevent this.\n");
    wprintf(L"Type YES to continue: ");
    fflush(stdout);
    if (!fgetws(Answer, _countof(Answer), stdin))
        return 0;
    return _wcsicmp(Answer, L"YES\n") == 0 || _wcsicmp(Answer, L"YES\r\n") == 0 ||
        _wcsicmp(Answer, L"YES") == 0;
}

static int rs_query_disk_descriptor(ULONG disk, UCHAR* buffer, DWORD* returned)
{
    wchar_t Path[64];
    HANDLE Handle;
    STORAGE_PROPERTY_QUERY Query;

    ZeroMemory(buffer, 1024);
    *returned = 0;
    _snwprintf_s(Path, _countof(Path), _TRUNCATE,
        L"\\\\.\\PhysicalDrive%lu", disk);
    Handle = CreateFileW(Path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL, OPEN_EXISTING, 0, NULL);
    if (Handle == INVALID_HANDLE_VALUE)
        return 0;
    ZeroMemory(&Query, sizeof(Query));
    Query.PropertyId = StorageDeviceProperty;
    Query.QueryType = PropertyStandardQuery;
    if (!DeviceIoControl(Handle, IOCTL_STORAGE_QUERY_PROPERTY, &Query,
            sizeof(Query), buffer, 1024, returned, NULL)) {
        CloseHandle(Handle);
        return 0;
    }
    CloseHandle(Handle);
    return *returned >= sizeof(STORAGE_DEVICE_DESCRIPTOR);
}

/* Copies the descriptor field at Offset into Text (may be empty). */
static void rs_disk_field(const UCHAR* buffer, DWORD returned, ULONG offset,
    char* text, size_t capacity)
{
    const STORAGE_DEVICE_DESCRIPTOR* descriptor =
        (const STORAGE_DEVICE_DESCRIPTOR*)buffer;
    ULONG limit = returned < 1024 ? returned : 1024;
    size_t index = 0;

    if (text && capacity)
        text[0] = 0;
    if (!text || capacity < 2 ||
        offset < sizeof(STORAGE_DEVICE_DESCRIPTOR) || offset >= limit)
        return;
    if (descriptor->Size < sizeof(STORAGE_DEVICE_DESCRIPTOR) ||
        descriptor->Size < limit)
        limit = descriptor->Size < limit ? descriptor->Size : limit;
    if (offset >= limit)
        return;
    {
        const char* source = (const char*)buffer + offset;
        ULONG available = limit - offset;
        while (index + 1 < capacity && index < available && source[index]) {
            text[index] = source[index];
            ++index;
        }
    }
    text[index] = 0;
}

static int rs_query_disk_ids(ULONG disk, char* serial, size_t serial_cap,
    char* model, size_t model_cap, char* revision, size_t revision_cap)
{
    UCHAR buffer[1024];
    DWORD returned = 0;
    STORAGE_DEVICE_DESCRIPTOR* descriptor;

    if (!rs_query_disk_descriptor(disk, buffer, &returned))
        return 0;
    descriptor = (STORAGE_DEVICE_DESCRIPTOR*)buffer;
    rs_disk_field(buffer, returned, descriptor->SerialNumberOffset, serial,
        serial_cap);
    rs_disk_field(buffer, returned, descriptor->ProductIdOffset, model,
        model_cap);
    rs_disk_field(buffer, returned, descriptor->ProductRevisionOffset,
        revision, revision_cap);
    return 1;
}

/* Same length and separators as the original, random alphanumerics otherwise, so
 * the value still looks like the same family and the driver never truncates. */
static void rs_replacement_model(const char* original, char* output,
    size_t capacity)
{
    size_t length = original ? strlen(original) : 0;
    size_t index;
    char tail[RS_SERIAL_CAP];

    if (output && capacity)
        output[0] = 0;
    if (!output || capacity < 2 || length < 2 || length + 1 > capacity)
        return;
    rs_random_text(tail, length);
    for (index = 0; index < length; ++index) {
        char value = original[index];
        if (value == '-' || value == '_' || value == ' ' || value == '.')
            output[index] = value;
        else if (index < 2)
            output[index] = value;
        else
            output[index] = tail[index];
    }
    output[length] = 0;
}

static int rs_query_disk(ULONG disk, char* output, size_t capacity)
{
    wchar_t Path[64];
    HANDLE Handle;
    UCHAR Buffer[1024];
    STORAGE_PROPERTY_QUERY Query;
    STORAGE_DEVICE_DESCRIPTOR* Descriptor;
    DWORD Returned = 0;
    ULONG Limit;
    ULONG Length = 0;

    if (!output || capacity < 2)
        return 0;
    output[0] = 0;
    _snwprintf_s(Path, _countof(Path), _TRUNCATE,
        L"\\\\.\\PhysicalDrive%lu", disk);
    Handle = CreateFileW(Path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL, OPEN_EXISTING, 0, NULL);
    if (Handle == INVALID_HANDLE_VALUE)
        return 0;
    ZeroMemory(Buffer, sizeof(Buffer));
    ZeroMemory(&Query, sizeof(Query));
    Query.PropertyId = StorageDeviceProperty;
    Query.QueryType = PropertyStandardQuery;
    if (!DeviceIoControl(Handle, IOCTL_STORAGE_QUERY_PROPERTY,
            &Query, sizeof(Query), Buffer, sizeof(Buffer), &Returned, NULL)) {
        CloseHandle(Handle);
        return 0;
    }
    CloseHandle(Handle);
    if (Returned < sizeof(STORAGE_DEVICE_DESCRIPTOR))
        return 0;
    Descriptor = (STORAGE_DEVICE_DESCRIPTOR*)Buffer;
    Limit = Returned < sizeof(Buffer) ? Returned : sizeof(Buffer);
    if (Descriptor->Size < sizeof(STORAGE_DEVICE_DESCRIPTOR))
        return 0;
    if (Descriptor->Size < Limit)
        Limit = Descriptor->Size;
    if (Descriptor->SerialNumberOffset < sizeof(STORAGE_DEVICE_DESCRIPTOR) ||
        Descriptor->SerialNumberOffset >= Limit)
        return 0;
    {
        const char* Text = (const char*)Buffer + Descriptor->SerialNumberOffset;
        ULONG Available = Limit - Descriptor->SerialNumberOffset;
        while (Length < Available && Text[Length])
            ++Length;
        /* Preserve padding so a later restore reproduces the original string. */
        if (!Length || Length >= capacity || Length >= RS_SERIAL_CAP)
            return 0;
        memcpy(output, Text, Length);
        output[Length] = 0;
    }
    return output[0] != 0;
}

static void* rs_read_firmware(DWORD* size)
{
    UCHAR* Buffer;
    DWORD Actual;
    *size = GetSystemFirmwareTable(RS_FIRMWARE_PROVIDER, 0, NULL, 0);
    if (!*size || *size > 0x100000)
        return NULL;
    Buffer = (UCHAR*)malloc(*size);
    if (!Buffer)
        return NULL;
    Actual = GetSystemFirmwareTable(RS_FIRMWARE_PROVIDER, 0, Buffer, *size);
    if (Actual != *size) {
        free(Buffer);
        return NULL;
    }
    return Buffer;
}

static int rs_firmware_valid(const UCHAR* buffer, DWORD size, DWORD* table_size)
{
    DWORD Length;
    size_t Used = 0;
    if (!buffer || size < 8)
        return 0;
    Length = (DWORD)buffer[4] | ((DWORD)buffer[5] << 8) |
        ((DWORD)buffer[6] << 16) | ((DWORD)buffer[7] << 24);
    if (!Length || Length > size - 8 || Length > RS_SMBIOS_MAX)
        return 0;
    if (rs_smbios_table_validate(buffer + 8, Length, &Used) != RS_SMBIOS_VALID)
        return 0;
    *table_size = Length;
    return 1;
}

static int rs_capture_firmware(RS_FIRMWARE_STATE* state)
{
    UCHAR* Buffer;
    DWORD Size;
    DWORD TableSize;
    int Any = 0;

    if (state->Captured)
        return 1;
    Buffer = (UCHAR*)rs_read_firmware(&Size);
    if (!Buffer || !rs_firmware_valid(Buffer, Size, &TableSize)) {
        free(Buffer);
        return 0;
    }
    ZeroMemory(state, sizeof(*state));
    Any |= rs_smbios_get_serial(Buffer + 8, TableSize, 1,
        state->System.Current, sizeof(state->System.Current)) == 1;
    Any |= rs_smbios_get_serial(Buffer + 8, TableSize, 2,
        state->Board.Current, sizeof(state->Board.Current)) == 1;
    Any |= rs_smbios_get_serial(Buffer + 8, TableSize, 3,
        state->Chassis.Current, sizeof(state->Chassis.Current)) == 1;
    free(Buffer);
    state->Captured = Any ? 1 : 0;
    return state->Captured;
}

static void rs_print_pair(const wchar_t* label, const char* value)
{
    if (value && value[0])
        wprintf(L"  %s: %S\n", label, value);
    else
        wprintf(L"  %s: <missing>\n", label);
}

static void rs_scan_firmware(void)
{
    RS_FIRMWARE_STATE Current;
    ZeroMemory(&Current, sizeof(Current));
    wprintf(L"SMBIOS firmware table:\n");
    if (!rs_capture_firmware(&Current)) {
        wprintf(L"  <unavailable or unsupported>\n");
        return;
    }
    rs_print_pair(L"system serial", Current.System.Current);
    rs_print_pair(L"baseboard serial", Current.Board.Current);
    rs_print_pair(L"chassis serial", Current.Chassis.Current);
}

static void rs_scan_bios_identity(void)
{
    UCHAR* Firmware;
    DWORD Size;
    DWORD TableSize;
    UCHAR Uuid[16];
    char Text[RS_SERIAL_CAP];
    static const struct {
        int Type;
        int Offset;
        const wchar_t* Label;
    } Fields[] = {
        { 0, 4, L"BIOS vendor" }, { 0, 5, L"BIOS version" },
        { 1, 4, L"system manufacturer" }, { 1, 5, L"system product" },
        { 1, 6, L"system version" }, { 1, 0x19, L"system SKU" },
        { 1, 0x1A, L"system family" }, { 2, 4, L"board manufacturer" },
        { 2, 5, L"board product" }, { 2, 6, L"board version" },
        { 4, 0x07, L"CPU manufacturer" }, { 4, 0x10, L"CPU version" },
        { 4, 0x20, L"CPU serial" },
        { 17, 0x17, L"RAM0 manufacturer" }, { 17, 0x18, L"RAM0 serial" },
        { 17, 0x1A, L"RAM0 part" }
    };
    ULONG index;

    Firmware = (UCHAR*)rs_read_firmware(&Size);
    if (!Firmware || !rs_firmware_valid(Firmware, Size, &TableSize)) {
        free(Firmware);
        return;
    }
    wprintf(L"SMBIOS identity:\n");
    for (index = 0; index < _countof(Fields); ++index) {
        Text[0] = 0;
        rs_smbios_get_field(Firmware + 8, TableSize, Fields[index].Type,
            Fields[index].Offset, Text, sizeof(Text));
        wprintf(L"  %ls: %S\n", Fields[index].Label,
            Text[0] ? Text : "<missing>");
    }
    if (rs_smbios_get_uuid(Firmware + 8, TableSize, Uuid) == 1) {
        wprintf(L"  system UUID: ");
        for (index = 0; index < 16; ++index)
            wprintf(L"%02X%ls", Uuid[index],
                (index == 3 || index == 5 || index == 7 || index == 9) ?
                L"-" : L"");
        wprintf(L"\n");
    } else {
        wprintf(L"  system UUID: <missing>\n");
    }
    free(Firmware);
}

static void rs_scan(const RS_OPTIONS* options)
{
    ULONG Disk;
    wchar_t SystemRoot[MAX_PATH];
    wprintf(L"\nCurrent hardware identifiers\n");
    for (Disk = 0; Disk < RS_MAX_DISKS; ++Disk) {
        char Serial[RS_SERIAL_CAP];
        if (rs_query_disk(Disk, Serial, sizeof(Serial)))
            wprintf(L"  PhysicalDrive%lu serial: %S\n", Disk, Serial);
    }
    rs_scan_firmware();
    rs_scan_bios_identity();
    rs_nic_print_scan();
    rs_gpu_print_scan();
    rs_monitor_print_scan();
    rs_winid_print_scan();
    wprintf(L"Persistent registry values:\n");
    {
        int Index;
        for (Index = 0; Index < RS_REGISTRY_COUNT; ++Index)
            rs_registry_print(Index, NULL, L"  ");
    }
    if (GetSystemDirectoryW(SystemRoot, _countof(SystemRoot))) {
        wchar_t Root[4] = { SystemRoot[0], L':', L'\\', 0 };
        wprintf(L"  %s NTFS volume serial (raw value via Windows): %08lX\n",
            Root, rs_volume_current_serial(Root));
    }
    if (options->Volume)
        wprintf(L"  %s requested volume serial: %08lX\n", options->VolumeRoot,
            rs_volume_current_serial(options->VolumeRoot));
}

static int rs_refresh_wmi(void)
{
    WCHAR Command[1024];
    STARTUPINFOW Startup;
    PROCESS_INFORMATION Process;
    DWORD Wait;
    DWORD ExitCode = 1;

    _snwprintf_s(Command, _countof(Command), _TRUNCATE,
        L"powershell.exe -NoProfile -NonInteractive -Command "
        L"\"$d=(Get-Service Winmgmt).DependentServices | "
        L"Where-Object Status -eq 'Running'; "
        L"Restart-Service Winmgmt -Force; "
        L"foreach($s in $d){Start-Service $s.Name -ErrorAction SilentlyContinue}\"");
    ZeroMemory(&Startup, sizeof(Startup));
    ZeroMemory(&Process, sizeof(Process));
    Startup.cb = sizeof(Startup);
    if (!CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
            NULL, NULL, &Startup, &Process))
        return 0;
    Wait = WaitForSingleObject(Process.hProcess, 60000);
    if (Wait == WAIT_OBJECT_0)
        GetExitCodeProcess(Process.hProcess, &ExitCode);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    return Wait == WAIT_OBJECT_0 && ExitCode == 0;
}

static int rs_run_silent(const wchar_t* command_line,
    const wchar_t* argument_tail)
{
    WCHAR Command[1024];
    STARTUPINFOW Startup;
    PROCESS_INFORMATION Process;
    DWORD Wait;
    DWORD ExitCode = 1;

    _snwprintf_s(Command, _countof(Command), _TRUNCATE, L"%s %s",
        command_line, argument_tail ? argument_tail : L"");
    ZeroMemory(&Startup, sizeof(Startup));
    ZeroMemory(&Process, sizeof(Process));
    Startup.cb = sizeof(Startup);
    if (!CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
            NULL, NULL, &Startup, &Process))
        return 0;
    Wait = WaitForSingleObject(Process.hProcess, 60000);
    if (Wait == WAIT_OBJECT_0)
        GetExitCodeProcess(Process.hProcess, &ExitCode);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    return Wait == WAIT_OBJECT_0 && ExitCode == 0;
}

static int rs_nicfilter_command(const wchar_t* action)
{
    wchar_t error[512];
    ZeroMemory(error, sizeof(error));
    if (!_wcsicmp(action, L"status")) {
        if (!rs_driver_open()) {
            wprintf(L"Standalone spoofer driver is not loaded.\n");
            return 0;
        }
        rs_nicf_print_state();
        return 0;
    }
    if (!_wcsicmp(action, L"clear") || !_wcsicmp(action, L"remove")) {
        if (!rs_driver_open()) {
            wprintf(L"Standalone spoofer driver is not loaded.\n");
            return 0;
        }
        if (!rs_nicf_clear(error, _countof(error))) {
            fwprintf(stderr, L"%ls\n", error);
            return 1;
        }
        wprintf(L"Permanent MAC filters released.\n");
        return 0;
    }
    fwprintf(stderr, L"Unknown filter action. Use status or clear.\n");
    return 2;
}

static int rs_enable_testsigning(void)
{
    if (!rs_run_silent(L"bcdedit.exe", L"/set testsigning on")) {
        fwprintf(stderr, L"Could not enable test signing.\n");
        return 1;
    }
    wprintf(L"Test signing is enabled. Reboot so the filter can load.\n");
    return 0;
}

static void rs_random_distinct(char* output, size_t length, const char* current)
{
    int Attempt;
    for (Attempt = 0; Attempt < 8; ++Attempt) {
        rs_random_text(output, length);
        if (strcmp(output, current) != 0)
            return;
    }
    if (length)
        output[0] = current[0] == 'A' ? 'B' : 'A';
}

static LONG rs_send_firmware(const RS_SMBIOS_PAIR* system,
    const RS_SMBIOS_PAIR* board, const RS_SMBIOS_PAIR* chassis,
    const RS_BIOS_STATE* bios, int restore, RS_SMBIOS_REPLY* reply)
{
    RS_SMBIOS_REQUEST Request;
    UCHAR* Firmware;
    DWORD Size;
    DWORD TableSize;
    ZeroMemory(reply, sizeof(*reply));
    ZeroMemory(&Request, sizeof(Request));
    Request.System = *system;
    Request.Board = *board;
    Request.Chassis = *chassis;
    if (bios)
        rs_bios_fill_request(bios, &Request, restore);

    Firmware = (UCHAR*)rs_read_firmware(&Size);
    if (!Firmware || !rs_firmware_valid(Firmware, Size, &TableSize)) {
        free(Firmware);
        fwprintf(stderr, L"  Could not capture the SMBIOS table prefix.\n");
        return STATUS_INVALID_PARAMETER;
    }
    Request.TablePrefixLength = TableSize >= 16 ? 16 : TableSize;
    memcpy(Request.TablePrefix, Firmware + 8, Request.TablePrefixLength);
    free(Firmware);
    return rs_driver_smbios(&Request, reply);
}

static int rs_apply(const RS_OPTIONS* options, RS_BACKUP* backup)
{
    int Failures = 0;
    int DriverReady = 0;
    int DriverFailed = 0;
    int DiskFound = 0;
    int VolumeSwitchFailed = 0;
    int Index;
    wchar_t Error[512];

    wprintf(L"\nCapturing original values before any write...\n");
    for (Index = 0; Index < RS_REGISTRY_COUNT; ++Index) {
        if ((Index < 3 && options->BiosRegistry) ||
            (Index == RS_REG_MACHINE_GUID && options->MachineGuid) ||
            (Index == RS_REG_PRODUCT_ID && options->ProductId)) {
            if (!rs_registry_capture(Index, &backup->Registry[Index])) {
                fwprintf(stderr, L"Could not capture registry item %d.\n", Index);
                ++Failures;
            }
        }
    }
    if (options->Disk) {
        ULONG Disk;
        for (Disk = 0; Disk < RS_MAX_DISKS; ++Disk) {
            if (!backup->Disks[Disk].Captured &&
                rs_query_disk_ids(Disk, backup->Disks[Disk].Original,
                    sizeof(backup->Disks[Disk].Original),
                    backup->Disks[Disk].OriginalModel,
                    sizeof(backup->Disks[Disk].OriginalModel),
                    backup->Disks[Disk].OriginalRevision,
                    sizeof(backup->Disks[Disk].OriginalRevision)))
                backup->Disks[Disk].Captured = 1;
            if (backup->Disks[Disk].Captured)
                DiskFound = 1;
        }
        if (!DiskFound) {
            fwprintf(stderr, L"No usable physical-disk serials were found.\n");
            ++Failures;
        }
    }
    if (options->Gpu && g_GpuCount == 0) {
        ZeroMemory(Error, sizeof(Error));
        if (!rs_gpu_capture(g_GpuItems, &g_GpuCount, Error,
                _countof(Error))) {
            fwprintf(stderr, L"GPU capture failed: %s\n", Error);
            ++Failures;
        } else {
            wprintf(L"  Captured %lu display adapter(s).\n", g_GpuCount);
        }
    }
    if (options->Monitor && g_MonitorCount == 0) {
        ZeroMemory(Error, sizeof(Error));
        if (!rs_monitor_capture(g_MonitorItems, &g_MonitorCount, Error,
                _countof(Error))) {
            fwprintf(stderr, L"Monitor capture failed: %s\n", Error);
            ++Failures;
        } else {
            wprintf(L"  Captured %lu monitor EDID record(s).\n",
                g_MonitorCount);
        }
    }
    if (options->WinId && !g_WinId.Captured) {
        ZeroMemory(Error, sizeof(Error));
        if (!rs_winid_capture(&g_WinId, Error, _countof(Error))) {
            fwprintf(stderr, L"Windows identity capture failed: %s\n", Error);
            ++Failures;
        }
    }
    if (options->Nic && g_NicCount == 0) {
        ZeroMemory(Error, sizeof(Error));
        if (!rs_nic_capture(g_NicItems, &g_NicCount, Error,
                _countof(Error))) {
            fwprintf(stderr, L"NIC capture failed: %s\n", Error);
            ++Failures;
        } else {
            wprintf(L"  Captured %lu active network adapter(s).\n", g_NicCount);
        }
    }
    if ((options->Firmware || options->BiosRegistry) && !g_Bios.Captured) {
        UCHAR* Firmware = NULL;        DWORD FirmwareSize = 0;
        DWORD FirmwareTable = 0;
        ZeroMemory(Error, sizeof(Error));
        Firmware = (UCHAR*)rs_read_firmware(&FirmwareSize);
        if (!Firmware || !rs_firmware_valid(Firmware, FirmwareSize,
                &FirmwareTable)) {
            fwprintf(stderr, L"BIOS identity capture failed: firmware unavailable.\n");
            ++Failures;
            free(Firmware);
            Firmware = NULL;
        } else if (!rs_bios_capture(&g_Bios, Firmware + 8, FirmwareTable,
                Error, _countof(Error))) {
            fwprintf(stderr, L"BIOS identity capture failed: %s\n", Error);
            ++Failures;
            free(Firmware);
            Firmware = NULL;
        } else {
            wprintf(L"  Captured full BIOS/SMBIOS identity.\n");
            free(Firmware);
            Firmware = NULL;
        }
    }
    if ((options->Firmware || options->BiosRegistry) && g_Bios.Captured) {
        DWORD FirmwareSize = 0;
        UCHAR* Firmware = (UCHAR*)rs_read_firmware(&FirmwareSize);
        DWORD TableSize = 0;
        if (Firmware && rs_firmware_valid(Firmware, FirmwareSize, &TableSize) &&
            rs_bios_check_drift(&g_Bios, Firmware + 8, TableSize) > 0) {
            fwprintf(stderr,
                L"  The BIOS journal no longer matches this firmware table. Run restore\n"
                L"  first, or delete %%ProgramData%%\\Midnight\\bios.dat, then apply again.\n");
        }
        free(Firmware);
    }
    if (options->Firmware)
        rs_capture_firmware(&backup->Firmware);
    if (options->Firmware && !backup->Firmware.Captured) {
        fwprintf(stderr, L"SMBIOS table is unavailable or unsupported; firmware vector skipped.\n");
        ++Failures;
    }
    if (options->Volume && backup->Volume.Captured &&
        _wcsicmp(options->VolumeRoot, backup->Volume.Job.Root) != 0) {
        DWORD Recorded = rs_volume_raw_serial(backup->Volume.Job.Root);
        int Clear = 0;
        if (Recorded == backup->Volume.Job.OriginalSerial) {
            Clear = 1;
        } else if (Recorded == backup->Volume.Job.ReplacementSerial &&
            backup->Volume.Job.ReplacementSerial) {
            ZeroMemory(Error, sizeof(Error));
            if (rs_volume_restore(&backup->Volume.Job, Error,
                    _countof(Error))) {
                Clear = 1;
                wprintf(L"  %s volume serial restored before switching to %s.\n",
                    backup->Volume.Job.Root, options->VolumeRoot);
            } else {
                fwprintf(stderr, L"  recorded %s volume could not be restored before switching: %s\n",
                    backup->Volume.Job.Root, Error);
                VolumeSwitchFailed = 1;
                ++Failures;
            }
        } else {
            fwprintf(stderr, L"  recorded %s volume has an unexpected serial; selected %s was not captured.\n",
                backup->Volume.Job.Root, options->VolumeRoot);
            VolumeSwitchFailed = 1;
            ++Failures;
        }
        if (Clear) {
            ZeroMemory(&backup->Volume, sizeof(backup->Volume));
            if (!rs_save_backup(backup))
                ++Failures;
        }
    }
    if (options->Volume && !backup->Volume.Captured && !VolumeSwitchFailed) {
        ZeroMemory(Error, sizeof(Error));
        if (!rs_volume_capture(options->VolumeRoot, options->AllowSystemVolume,
                &backup->Volume.Job, Error, _countof(Error))) {
            fwprintf(stderr, L"Volume capture failed: %s\n", Error);
            ++Failures;
        } else {
            backup->Volume.Captured = 1;
        }
    }
    if (!rs_save_backup(backup))
        return 1;
    if (options->Nic && g_NicCount && !rs_save_nic())
        return 1;
    if (options->Gpu && g_GpuCount && !rs_save_gpu())
        return 1;
    if (options->Monitor && g_MonitorCount && !rs_save_monitor())
        return 1;
    if (g_Bios.Captured && (options->Firmware || options->BiosRegistry) &&
        !rs_save_bios())
        return 1;
    if (options->WinId && g_WinId.Captured && !rs_save_winid())
        return 1;

    for (Index = 0; Index < RS_REGISTRY_COUNT; ++Index) {
        if ((Index < 3 && options->BiosRegistry) ||
            (Index == RS_REG_MACHINE_GUID && options->MachineGuid) ||
            (Index == RS_REG_PRODUCT_ID && options->ProductId)) {
            int Result;
            ZeroMemory(Error, sizeof(Error));
            Result = rs_registry_prepare(Index, &backup->Registry[Index],
                Error, _countof(Error));
            if (Result == 1) {
                /* Persist the exact replacement before changing the registry. */
                if (!rs_save_backup(backup)) {
                    rs_set_error(Error, _countof(Error),
                        L"Backup save failed; registry write was not attempted.");
                    ++Failures;
                    Result = 0;
                } else {
                    Result = rs_registry_spoof(Index, &backup->Registry[Index],
                        Error, _countof(Error));
                }
            }
            if (Result == 1)
                wprintf(L"  registry item %d: applied and verified\n", Index);
            else if (Result == 2)
                wprintf(L"  registry item %d: skipped (missing or unsupported)\n", Index);
            else {
                fwprintf(stderr, L"  registry item %d failed: %s\n", Index, Error);
                ++Failures;
            }
            if (!rs_save_backup(backup))
                ++Failures;
        }
    }

    if (options->BiosRegistry && g_Bios.Captured) {
        ZeroMemory(Error, sizeof(Error));
        Failures += rs_bios_apply_registry(&g_Bios, Error,
            _countof(Error));
        if (!rs_save_bios())
            ++Failures;
    }

    if (options->Volume && backup->Volume.Captured && !backup->Volume.Applied) {
        DWORD CurrentSerial = rs_volume_raw_serial(backup->Volume.Job.Root);
        if (CurrentSerial && CurrentSerial == backup->Volume.Job.ReplacementSerial) {
            backup->Volume.Applied = 1;
            wprintf(L"  %s volume serial: already applied\n", backup->Volume.Job.Root);
        } else if (!CurrentSerial || CurrentSerial != backup->Volume.Job.OriginalSerial) {
            fwprintf(stderr, L"  %s volume does not match the captured original or recorded replacement; left unchanged.\n",
                backup->Volume.Job.Root);
            ++Failures;
        } else {
            DWORD Replacement = backup->Volume.Job.ReplacementSerial;
            if (!Replacement) {
                Replacement = rs_random_u32();
                if (!Replacement || Replacement == backup->Volume.Job.OriginalSerial)
                    Replacement ^= 0xA5C31E27UL;
                backup->Volume.Job.ReplacementSerial = Replacement;
            }
            /* Never touch the volume unless the planned replacement is durable. */
            if (!rs_save_backup(backup)) {
                fwprintf(stderr, L"  volume apply skipped because its backup could not be saved.\n");
                ++Failures;
            } else {
                ZeroMemory(Error, sizeof(Error));
                if (rs_volume_apply(&backup->Volume.Job, Replacement,
                        Error, _countof(Error))) {
                    backup->Volume.Applied = 1;
                    wprintf(L"  %s volume serial: %08lX -> %08lX\n",
                        backup->Volume.Job.Root, backup->Volume.Job.OriginalSerial,
                        Replacement);
                } else {
                    fwprintf(stderr, L"  volume apply failed: %s\n", Error);
                    ++Failures;
                }
            }
        }
        if (!rs_save_backup(backup))
            ++Failures;
    }

    if (options->Nic && g_NicCount) {
        ZeroMemory(Error, sizeof(Error));
        Failures += rs_nic_apply(g_NicItems, g_NicCount, g_NicPath,
            Error, _countof(Error));
        if (!rs_save_nic())
            ++Failures;
    }
    if (options->Gpu && g_GpuCount) {
        ZeroMemory(Error, sizeof(Error));
        Failures += rs_gpu_apply(g_GpuItems, g_GpuCount, g_GpuPath,
            Error, _countof(Error));
        if (!rs_save_gpu())
            ++Failures;
    }
    if (options->Monitor && g_MonitorCount) {
        ZeroMemory(Error, sizeof(Error));
        Failures += rs_monitor_apply(g_MonitorItems, g_MonitorCount,
            g_MonitorPath, Error, _countof(Error));
        if (!rs_save_monitor())
            ++Failures;
    }
    if (options->WinId && g_WinId.Captured) {
        ZeroMemory(Error, sizeof(Error));
        Failures += rs_winid_apply(&g_WinId, g_WinIdPath,
            Error, _countof(Error));
        if (!rs_save_winid())
            ++Failures;
    }
    if (options->MachineSid) {
        wchar_t* args[] = { L"machinesid", L"machinesid", L"random" };
        Failures += rs_msid_command(3, args);
    }

    if (options->Disk) {
        ULONG Disk;
        for (Disk = 0; Disk < RS_MAX_DISKS; ++Disk) {
            size_t Length;
            LONG Status;
            char Current[RS_SERIAL_CAP];
            if (!backup->Disks[Disk].Captured)
                continue;
            if (!rs_query_disk(Disk, Current, sizeof(Current))) {
                fwprintf(stderr, L"  PhysicalDrive%lu is unavailable; left unchanged.\n", Disk);
                ++Failures;
                continue;
            }
            if (backup->Disks[Disk].Replacement[0] &&
                strcmp(Current, backup->Disks[Disk].Replacement) == 0) {
                backup->Disks[Disk].Attempted = 1;
                backup->Disks[Disk].Applied = 1;
                wprintf(L"  PhysicalDrive%lu serial: already applied\n", Disk);
            } else if (strcmp(Current, backup->Disks[Disk].Original) != 0) {
                if (backup->Disks[Disk].Replacement[0] ||
                    backup->Disks[Disk].Applied) {
                    fwprintf(stderr, L"  PhysicalDrive%lu identity differs from the captured disk; left untouched.\n", Disk);
                    ++Failures;
                    continue;
                }
                ZeroMemory(&backup->Disks[Disk],
                    sizeof(backup->Disks[Disk]));
                backup->Disks[Disk].Captured = 1;
                strcpy_s(backup->Disks[Disk].Original,
                    sizeof(backup->Disks[Disk].Original), Current);
                wprintf(L"  PhysicalDrive%lu: stale unspoofed backup replaced with current identity\n",
                    Disk);
            }
            {
                Length = strlen(backup->Disks[Disk].Original);
                if (!Length || Length >= RS_SERIAL_CAP)
                    continue;
                if (!backup->Disks[Disk].Replacement[0])
                    rs_random_distinct(backup->Disks[Disk].Replacement, Length,
                        backup->Disks[Disk].Original);
                if (backup->Disks[Disk].OriginalModel[0] &&
                    !backup->Disks[Disk].ReplacementModel[0])
                    rs_replacement_model(backup->Disks[Disk].OriginalModel,
                        backup->Disks[Disk].ReplacementModel,
                        sizeof(backup->Disks[Disk].ReplacementModel));
                if (backup->Disks[Disk].OriginalRevision[0] &&
                    !backup->Disks[Disk].ReplacementRevision[0])
                    rs_replacement_model(backup->Disks[Disk].OriginalRevision,
                        backup->Disks[Disk].ReplacementRevision,
                        sizeof(backup->Disks[Disk].ReplacementRevision));
                backup->Disks[Disk].Attempted = 1;
                /* Never send the request unless its replacement is durable. */
                if (!rs_save_backup(backup)) {
                    fwprintf(stderr, L"  PhysicalDrive%lu apply skipped because its backup could not be saved.\n", Disk);
                    ++Failures;
                    continue;
                }
                if (!DriverReady) {
                    ZeroMemory(Error, sizeof(Error));
                    if (DriverFailed)
                        rs_set_error(Error, _countof(Error),
                            L"standalone driver startup previously failed");
                    if (DriverFailed || !rs_driver_ensure(Error, _countof(Error))) {
                        fwprintf(stderr, L"Driver startup failed: %s\n", Error);
                        ++Failures;
                        DriverFailed = 1;
                        break;
                    }
                    DriverReady = 1;
                }
                Status = rs_driver_set_serial(Disk, backup->Disks[Disk].Replacement,
                    backup->Disks[Disk].ReplacementModel,
                    backup->Disks[Disk].ReplacementRevision);
                if (Status < 0) {
                    fwprintf(stderr, L"  PhysicalDrive%lu request failed: 0x%08lX\n",
                        Disk, (ULONG)Status);
                    ++Failures;
                } else if (rs_disk_ids_match(Disk,
                        backup->Disks[Disk].Replacement,
                        backup->Disks[Disk].ReplacementModel,
                        backup->Disks[Disk].ReplacementRevision)) {
                    backup->Disks[Disk].Applied = 1;
                    wprintf(L"  PhysicalDrive%lu serial: applied and verified\n", Disk);
                } else {
                    fwprintf(stderr, L"  PhysicalDrive%lu verification failed.\n", Disk);
                    ++Failures;
                }
            }
            if (!rs_save_backup(backup))
                ++Failures;
        }
    }

    if (options->Firmware && backup->Firmware.Captured) {
        RS_SMBIOS_REPLY Reply;
        RS_SMBIOS_REQUEST Request;
        RS_FIRMWARE_STATE Current;
        RS_SMBIOS_PAIR* RequestPairs[3];
        RS_SMBIOS_PAIR* BackupPairs[3];
        const RS_SMBIOS_PAIR* CurrentPairs[3];
        LONG Status = STATUS_INVALID_PARAMETER;
        int HasRequest = 0;
        int Sent = 0;
        backup->Firmware.Attempted = 1;
        ZeroMemory(&Request, sizeof(Request));
        ZeroMemory(&Current, sizeof(Current));
        rs_capture_firmware(&Current);
        RequestPairs[0] = &Request.System;
        RequestPairs[1] = &Request.Board;
        RequestPairs[2] = &Request.Chassis;
        BackupPairs[0] = &backup->Firmware.System;
        BackupPairs[1] = &backup->Firmware.Board;
        BackupPairs[2] = &backup->Firmware.Chassis;
        CurrentPairs[0] = &Current.System;
        CurrentPairs[1] = &Current.Board;
        CurrentPairs[2] = &Current.Chassis;
        int AlreadyApplied = 0;
        for (Index = 0; Index < 3; ++Index) {
            size_t Length = strlen(BackupPairs[Index]->Current);
            if (!Length)
                continue;
            if (BackupPairs[Index]->Replacement[0] &&
                strcmp(CurrentPairs[Index]->Current,
                    BackupPairs[Index]->Replacement) == 0) {
                backup->Firmware.AppliedMask |= (1UL << Index);
                AlreadyApplied = 1;
                wprintf(L"  SMBIOS item %d: already applied\n", Index);
                continue;
            }
            if (strcmp(CurrentPairs[Index]->Current,
                    BackupPairs[Index]->Current) != 0) {
                fwprintf(stderr, L"  SMBIOS item %d does not match the backup; left unchanged.\n", Index);
                ++Failures;
                continue;
            }
            strcpy_s(RequestPairs[Index]->Current,
                sizeof(RequestPairs[Index]->Current),
                BackupPairs[Index]->Current);
            if (!BackupPairs[Index]->Replacement[0])
                rs_random_distinct(BackupPairs[Index]->Replacement, Length,
                    BackupPairs[Index]->Current);
            strcpy_s(RequestPairs[Index]->Replacement,
                sizeof(RequestPairs[Index]->Replacement),
                BackupPairs[Index]->Replacement);
            HasRequest = 1;
        }
        if (g_Bios.Captured && rs_bios_has_smbios(&g_Bios))
            HasRequest = 1;
        if (HasRequest) {
            if (!rs_save_backup(backup)) {
                fwprintf(stderr, L"  SMBIOS apply skipped because its backup could not be saved.\n");
                ++Failures;
            } else if (!DriverReady) {
                ZeroMemory(Error, sizeof(Error));
                if (DriverFailed)
                    rs_set_error(Error, _countof(Error),
                        L"standalone driver startup previously failed");
                if (DriverFailed || !rs_driver_ensure(Error, _countof(Error))) {
                    fwprintf(stderr, L"  SMBIOS driver startup failed: %s\n", Error);
                    ++Failures;
                    DriverFailed = 1;
                } else {
                    DriverReady = 1;
                    Status = rs_send_firmware(&Request.System, &Request.Board,
                        &Request.Chassis, &g_Bios, 0, &Reply);
                    Sent = 1;
                }
            } else {
                DriverReady = 1;
                Status = rs_send_firmware(&Request.System, &Request.Board,
                    &Request.Chassis, &g_Bios, 0, &Reply);
                Sent = 1;
            }
        } else if (!AlreadyApplied) {
            fwprintf(stderr, L"  SMBIOS has no matching values to apply.\n");
            ++Failures;
        }
        if (Sent) {
            RS_FIRMWARE_STATE Check;
            const char* Values[3];
            const RS_SMBIOS_PAIR* Pairs[3];
            if (Status < 0)
                fwprintf(stderr, L"  SMBIOS driver request reported 0x%08lX; checking the raw table.\n",
                    (ULONG)Status);
            wprintf(L"  SMBIOS driver masks: found=0x%lX, verified writes=0x%lX\n",
                Reply.FoundMask, Reply.AppliedMask);
            ZeroMemory(&Check, sizeof(Check));
            rs_capture_firmware(&Check);
            Values[0] = Check.System.Current;
            Values[1] = Check.Board.Current;
            Values[2] = Check.Chassis.Current;
            Pairs[0] = &backup->Firmware.System;
            Pairs[1] = &backup->Firmware.Board;
            Pairs[2] = &backup->Firmware.Chassis;
            for (Index = 0; Index < 3; ++Index) {
                if (!RequestPairs[Index]->Current[0])
                    continue;
                if (Values[Index][0] &&
                    strcmp(Values[Index], Pairs[Index]->Replacement) == 0) {
                    backup->Firmware.AppliedMask |= (1UL << Index);
                    wprintf(L"  SMBIOS item %d: applied and verified in the raw table\n",
                        Index);
                } else {
                    backup->Firmware.AppliedMask &= ~(1UL << Index);
                    fwprintf(stderr, L"  SMBIOS item %d did not verify in the raw firmware table.\n",
                        Index);
                    ++Failures;
                }
            }
            if (g_Bios.Captured && rs_bios_has_smbios(&g_Bios)) {
                UCHAR* Firmware;
                DWORD FirmwareSize;
                DWORD FirmwareTable;
                int BiosFailures = 1;
                Firmware = (UCHAR*)rs_read_firmware(&FirmwareSize);
                if (Firmware && rs_firmware_valid(Firmware, FirmwareSize,
                        &FirmwareTable)) {
                    ZeroMemory(Error, sizeof(Error));
                    BiosFailures = rs_bios_verify_raw(&g_Bios,
                        Firmware + 8, FirmwareTable, 0, Error,
                        _countof(Error));
                }
                free(Firmware);
                if (BiosFailures) {
                    fwprintf(stderr,
                        L"  Full SMBIOS identity did not verify: %ls\n",
                        Error[0] ? Error : L"(no detail)");
                    ++Failures;
                } else {
                    wprintf(L"  Full SMBIOS identity: applied and verified\n");
                }
            }
        }
        if (!rs_save_backup(backup))
            ++Failures;
    }

    if ((g_Bios.Captured &&
         (options->Firmware || options->BiosRegistry)) ||
        (options->WinId && g_WinId.Captured)) {
        wprintf(L"  Refreshing WMI hardware caches...\n");
        if (!rs_refresh_wmi())
            fwprintf(stderr, L"  WMI refresh failed; raw SMBIOS is still spoofed.\n");
    }

    rs_driver_close();
    return Failures;
}

#define RS_SIDE_SPOOF    0
#define RS_SIDE_ORIGINAL 1
#define RS_SIDE_ANY      2

static const wchar_t* rs_side_label(int side, int matched)
{
    if (side == RS_SIDE_ORIGINAL)
        return L"ORIGINAL";
    if (side == RS_SIDE_SPOOF)
        return L"SPOOFED";
    return matched == RS_SIDE_ORIGINAL ? L"ORIGINAL" : L"SPOOFED";
}

/* Which side the machine is on right now, taken from the cheapest two-sided
 * vector, so the neutral pass normally finishes on its first try without noise. */
static int rs_verify_hint(const RS_BACKUP* backup)
{
    return rs_registry_compare(0, &backup->Registry[0]) == 0 ?
        RS_SIDE_ORIGINAL : RS_SIDE_SPOOF;
}

static int rs_verify_pair(const char* current, const RS_SMBIOS_PAIR* pair,
    const wchar_t* label, int require_original)
{
    if (!pair->Current[0])
        return 0; /* This vector was never present in the captured table. */
    if (pair->Replacement[0] && current &&
        strcmp(current, pair->Replacement) == 0) {
        wprintf(L"  %s: SPOOFED\n", label);
        return require_original ? 1 : 0;
    }
    if (current && strcmp(current, pair->Current) == 0) {
        wprintf(L"  %s: ORIGINAL\n", label);
        return 0;
    }
    wprintf(L"  %s: CHANGED OR UNAVAILABLE\n", label);
    return 1;
}

static int rs_disk_ids_match(ULONG disk, const char* serial, const char* model,
    const char* revision)
{
    char current_serial[RS_SERIAL_CAP];
    char current_model[RS_MODEL_CAP];
    char current_revision[RS_REVISION_CAP];

    if (!rs_query_disk_ids(disk, current_serial, sizeof(current_serial),
            current_model, sizeof(current_model), current_revision,
            sizeof(current_revision)))
        return 0;
    if (serial && serial[0] && strcmp(current_serial, serial) != 0)
        return 0;
    if (model && model[0] && strcmp(current_model, model) != 0)
        return 0;
    if (revision && revision[0] && strcmp(current_revision, revision) != 0)
        return 0;
    return 1;
}

static int rs_verify(const RS_BACKUP* backup, int side,
    const RS_OPTIONS* options, int check_all)
{
    int Failures = 0;
    ULONG Disk;
    int Index;
    RS_FIRMWARE_STATE Current;
    wchar_t Error[512];
    int require_original = (side == RS_SIDE_ORIGINAL);
    int Hint = rs_verify_hint(backup);

    wprintf(L"\nVerification against the recorded originals/replacements\n");
    for (Disk = 0; Disk < RS_MAX_DISKS; ++Disk) {
        if ((!check_all && !options->Disk) ||
            !backup->Disks[Disk].Captured)
            continue;
        if (rs_disk_ids_match(Disk, backup->Disks[Disk].Replacement,
                backup->Disks[Disk].ReplacementModel,
                backup->Disks[Disk].ReplacementRevision))
        {
            wprintf(L"  PhysicalDrive%lu: SPOOFED\n", Disk);
            if (require_original)
                ++Failures;
        }
        else if (rs_disk_ids_match(Disk, backup->Disks[Disk].Original,
                backup->Disks[Disk].OriginalModel,
                backup->Disks[Disk].OriginalRevision))
            wprintf(L"  PhysicalDrive%lu: ORIGINAL\n", Disk);
        else {
            wprintf(L"  PhysicalDrive%lu: CHANGED OR UNAVAILABLE\n", Disk);
            ++Failures;
        }
    }

    if (check_all || options->Nic) {
        ULONG Nic;
        for (Nic = 0; Nic < g_NicCount; ++Nic) {
            const RS_NIC_STATE* Item = &g_NicItems[Nic];
            int Result = rs_nic_compare(Item);
            if (Result == -2) {
                wprintf(L"  NIC %ls: UNAVAILABLE\n", Item->Friendly);
                continue;
            }
            if (Result == 1) {
                wprintf(L"  NIC %ls: SPOOFED\n", Item->Friendly);
                if (require_original)
                    ++Failures;
            } else if (Result == 0)
                wprintf(L"  NIC %ls: ORIGINAL\n", Item->Friendly);
            else {
                wprintf(L"  NIC %ls: CHANGED\n", Item->Friendly);
                ++Failures;
            }
        }
    }

    if ((check_all || options->Gpu) && g_GpuCount) {
        int Matched = side == RS_SIDE_ANY ? Hint : side;
        int GpuFailures = rs_gpu_verify(g_GpuItems, g_GpuCount, Matched);
        if (GpuFailures && side == RS_SIDE_ANY) {
            Matched = Hint == RS_SIDE_ORIGINAL ? RS_SIDE_SPOOF :
                RS_SIDE_ORIGINAL;
            GpuFailures = rs_gpu_verify(g_GpuItems, g_GpuCount, Matched);
        }
        if (GpuFailures) {
            wprintf(L"  GPU registry identity: CHANGED\n");
            Failures += GpuFailures;
        } else {
            wprintf(L"  GPU registry identity: %s\n",
                rs_side_label(side, Matched));
        }
    }
    if (options->MachineSid) {
        int State = rs_msid_state();
        if (State < 0)
            wprintf(L"  MachineSid: unknown\n");
        else if (side == RS_SIDE_ANY ? (State == 0 || State == 1) :
                State == (require_original ? 0 : 1))
            wprintf(L"  MachineSid: %s\n",
                State ? L"SPOOFED" : L"ORIGINAL");
        else {
            wprintf(L"  MachineSid: CHANGED\n");
            ++Failures;
        }
    }
    if ((check_all || options->WinId) && g_WinId.Captured) {
        int Matched = side == RS_SIDE_ANY ? Hint : side;
        int WinIdFailures = rs_winid_verify(&g_WinId, Matched);
        if (WinIdFailures && side == RS_SIDE_ANY) {
            Matched = Hint == RS_SIDE_ORIGINAL ? RS_SIDE_SPOOF :
                RS_SIDE_ORIGINAL;
            WinIdFailures = rs_winid_verify(&g_WinId, Matched);
        }
        if (WinIdFailures) {
            wprintf(L"  Windows install identity: CHANGED\n");
            Failures += WinIdFailures;
        } else {
            wprintf(L"  Windows install identity: %s\n",
                rs_side_label(side, Matched));
        }
    }
    if ((check_all || options->Monitor) && g_MonitorCount) {
        int Matched = side == RS_SIDE_ANY ? Hint : side;
        int MonitorFailures = rs_monitor_verify(g_MonitorItems,
            g_MonitorCount, Matched);
        if (MonitorFailures && side == RS_SIDE_ANY) {
            Matched = Hint == RS_SIDE_ORIGINAL ? RS_SIDE_SPOOF :
                RS_SIDE_ORIGINAL;
            MonitorFailures = rs_monitor_verify(g_MonitorItems,
                g_MonitorCount, Matched);
        }
        if (MonitorFailures) {
            wprintf(L"  Monitor EDID: CHANGED\n");
            Failures += MonitorFailures;
        } else {
            wprintf(L"  Monitor EDID: %s\n", rs_side_label(side, Matched));
        }
    }

    if ((check_all || options->BiosRegistry) && g_Bios.Captured) {
        int Matched = side == RS_SIDE_ANY ? Hint : side;
        int BiosRegistryFailures;
        ZeroMemory(Error, sizeof(Error));
        BiosRegistryFailures = rs_bios_verify_registry(&g_Bios, Matched,
            Error, _countof(Error));
        if (BiosRegistryFailures && side == RS_SIDE_ANY) {
            Matched = Hint == RS_SIDE_ORIGINAL ? RS_SIDE_SPOOF :
                RS_SIDE_ORIGINAL;
            ZeroMemory(Error, sizeof(Error));
            BiosRegistryFailures = rs_bios_verify_registry(&g_Bios, Matched,
                Error, _countof(Error));
        }
        if (BiosRegistryFailures) {
            wprintf(L"  BIOS registry identity: CHANGED\n");
            ++Failures;
        } else {
            wprintf(L"  BIOS registry identity: %s\n",
                rs_side_label(side, Matched));
        }
    }
    if ((check_all || options->Firmware) && g_Bios.Captured) {
        UCHAR* Firmware = NULL;
        DWORD FirmwareSize = 0;
        DWORD FirmwareTable = 0;
        int Matched = side == RS_SIDE_ANY ? Hint : side;
        int BiosFailures = 1;
        Firmware = (UCHAR*)rs_read_firmware(&FirmwareSize);
        if (Firmware && rs_firmware_valid(Firmware, FirmwareSize,
                &FirmwareTable)) {
            ZeroMemory(Error, sizeof(Error));
            BiosFailures = rs_bios_verify_raw(&g_Bios, Firmware + 8,
                FirmwareTable, Matched, Error, _countof(Error));
            if (BiosFailures && side == RS_SIDE_ANY) {
                Matched = Hint == RS_SIDE_ORIGINAL ? RS_SIDE_SPOOF :
                    RS_SIDE_ORIGINAL;
                ZeroMemory(Error, sizeof(Error));
                BiosFailures = rs_bios_verify_raw(&g_Bios, Firmware + 8,
                    FirmwareTable, Matched, Error, _countof(Error));
            }
        }
        free(Firmware);
        if (BiosFailures) {
            wprintf(L"  SMBIOS identity: CHANGED\n");
            ++Failures;
        } else {
            wprintf(L"  SMBIOS identity: %s\n", rs_side_label(side, Matched));
        }
    }

    if (check_all || options->Firmware) {
        ZeroMemory(&Current, sizeof(Current));
        rs_capture_firmware(&Current);
        Failures += rs_verify_pair(Current.System.Current, &backup->Firmware.System,
            L"SMBIOS system", require_original);
        Failures += rs_verify_pair(Current.Board.Current, &backup->Firmware.Board,
            L"SMBIOS baseboard", require_original);
        Failures += rs_verify_pair(Current.Chassis.Current, &backup->Firmware.Chassis,
            L"SMBIOS chassis", require_original);
    }

    for (Index = 0; Index < RS_REGISTRY_COUNT; ++Index) {
        static const wchar_t* Labels[RS_REGISTRY_COUNT] = {
            L"BIOS system registry", L"BIOS board registry", L"BIOS chassis registry",
            L"MachineGuid", L"ProductId"
        };
        int Result;
        if (!check_all &&
            !((Index < 3 && options->BiosRegistry) ||
              (Index == RS_REG_MACHINE_GUID && options->MachineGuid) ||
              (Index == RS_REG_PRODUCT_ID && options->ProductId)))
            continue;
        Result = rs_registry_compare(Index, &backup->Registry[Index]);
        if (Result == -2)
            continue;
        if (Result == 1) {
            wprintf(L"  %s: SPOOFED\n", Labels[Index]);
            if (require_original)
                ++Failures;
        }
        else if (Result == 0)
            wprintf(L"  %s: ORIGINAL\n", Labels[Index]);
        else {
            wprintf(L"  %s: CHANGED\n", Labels[Index]);
            ++Failures;
        }
    }

    if ((check_all || options->Volume) && backup->Volume.Captured) {
        DWORD CurrentSerial = rs_volume_raw_serial(backup->Volume.Job.Root);
        if (CurrentSerial == backup->Volume.Job.ReplacementSerial && CurrentSerial)
        {
            wprintf(L"  %s volume: SPOOFED\n", backup->Volume.Job.Root);
            if (require_original)
                ++Failures;
        }
        else if (CurrentSerial && CurrentSerial == backup->Volume.Job.OriginalSerial)
            wprintf(L"  %s volume: ORIGINAL\n", backup->Volume.Job.Root);
        else {
            wprintf(L"  %s volume: CHANGED OR UNAVAILABLE\n", backup->Volume.Job.Root);
            ++Failures;
        }
    }
    return Failures;
}

static int rs_restore(const RS_OPTIONS* options, RS_BACKUP* backup)
{
    int Failures = 0;
    int Index;
    int NeedDriver = 0;
    ULONG Disk;
    wchar_t Error[512];
    RS_SMBIOS_REQUEST FirmwareRequest;
    RS_FIRMWARE_STATE Current;

    wprintf(L"\nRestoring recorded original values...\n");
    for (Index = 0; Index < RS_REGISTRY_COUNT; ++Index) {
        int Result;
        ZeroMemory(Error, sizeof(Error));
        Result = rs_registry_restore(Index, &backup->Registry[Index],
            Error, _countof(Error));
        if (Result == 1)
            wprintf(L"  registry item %d: restored and verified\n", Index);
        else if (Result == 0) {
            fwprintf(stderr, L"  registry item %d: %s\n", Index, Error);
            ++Failures;
        }
        if (!rs_save_backup(backup))
            ++Failures;
    }

    if (options->Nic && g_NicCount) {
        ZeroMemory(Error, sizeof(Error));
        Failures += rs_nic_restore(g_NicItems, g_NicCount, g_NicPath,
            Error, _countof(Error));
        if (!rs_save_nic())
            ++Failures;
    }
    if (options->Gpu && g_GpuCount) {
        ZeroMemory(Error, sizeof(Error));
        Failures += rs_gpu_restore(g_GpuItems, g_GpuCount, g_GpuPath,
            Error, _countof(Error));
        if (!rs_save_gpu())
            ++Failures;
    }
    if (options->Monitor && g_MonitorCount) {
        ZeroMemory(Error, sizeof(Error));
        Failures += rs_monitor_restore(g_MonitorItems, g_MonitorCount,
            g_MonitorPath, Error, _countof(Error));
        if (!rs_save_monitor())
            ++Failures;
    }
    if (options->WinId && g_WinId.Captured) {
        ZeroMemory(Error, sizeof(Error));
        Failures += rs_winid_restore(&g_WinId, g_WinIdPath,
            Error, _countof(Error));
        if (!rs_save_winid())
            ++Failures;
    }
    if (options->MachineSid) {
        wchar_t* args[] = { L"machinesid", L"machinesid", L"restore" };
        Failures += rs_msid_command(3, args);
    }

    if (options->BiosRegistry && g_Bios.Captured) {
        ZeroMemory(Error, sizeof(Error));
        Failures += rs_bios_restore_registry(&g_Bios, Error,
            _countof(Error));
        if (!rs_save_bios())
            ++Failures;
    }

    if (backup->Volume.Captured && backup->Volume.Job.ReplacementSerial) {
        ZeroMemory(Error, sizeof(Error));
        if (rs_volume_restore(&backup->Volume.Job, Error, _countof(Error))) {
            backup->Volume.Applied = 0;
            wprintf(L"  %s volume: original boot sector verified/restored\n",
                backup->Volume.Job.Root);
        } else {
            fwprintf(stderr, L"  volume restore failed: %s\n", Error);
            ++Failures;
        }
        if (!rs_save_backup(backup))
            ++Failures;
    }

    for (Disk = 0; Disk < RS_MAX_DISKS; ++Disk) {
        char Serial[RS_SERIAL_CAP];
        if (!backup->Disks[Disk].Attempted && !backup->Disks[Disk].Applied)
            continue;
        if (!rs_query_disk(Disk, Serial, sizeof(Serial)))
            continue;
        if (strcmp(Serial, backup->Disks[Disk].Original) == 0) {
            backup->Disks[Disk].Applied = 0;
            backup->Disks[Disk].Attempted = 0;
            ZeroMemory(backup->Disks[Disk].Replacement,
                sizeof(backup->Disks[Disk].Replacement));
        } else if (strcmp(Serial, backup->Disks[Disk].Replacement) == 0) {
            NeedDriver = 1;
        } else {
            fwprintf(stderr, L"  PhysicalDrive%lu has an unexpected serial; left unchanged.\n", Disk);
            ++Failures;
        }
    }

    ZeroMemory(&FirmwareRequest, sizeof(FirmwareRequest));
    FirmwareRequest.System = backup->Firmware.System;
    FirmwareRequest.Board = backup->Firmware.Board;
    FirmwareRequest.Chassis = backup->Firmware.Chassis;
    ZeroMemory(&Current, sizeof(Current));
    rs_capture_firmware(&Current);
    {
        RS_SMBIOS_PAIR* Pairs[3] = { &FirmwareRequest.System,
            &FirmwareRequest.Board, &FirmwareRequest.Chassis };
        RS_SMBIOS_PAIR* BackupPairs[3] = { &backup->Firmware.System,
            &backup->Firmware.Board, &backup->Firmware.Chassis };
        const RS_SMBIOS_PAIR* CurrentPairs[3] = { &Current.System,
            &Current.Board, &Current.Chassis };
        for (Index = 0; Index < 3; ++Index) {
            RS_SMBIOS_PAIR Original;
            if (!Pairs[Index]->Replacement[0]) {
                ZeroMemory(Pairs[Index], sizeof(*Pairs[Index]));
                continue;
            }
            Original = *Pairs[Index];
            if (CurrentPairs[Index]->Current[0] &&
                strcmp(CurrentPairs[Index]->Current, Original.Current) == 0) {
                ZeroMemory(Pairs[Index], sizeof(*Pairs[Index]));
                backup->Firmware.AppliedMask &= ~(1UL << Index);
                ZeroMemory(BackupPairs[Index]->Replacement,
                    sizeof(BackupPairs[Index]->Replacement));
            } else if (CurrentPairs[Index]->Current[0] &&
                strcmp(CurrentPairs[Index]->Current, Original.Replacement) == 0) {
                strcpy_s(Pairs[Index]->Current, sizeof(Pairs[Index]->Current),
                    Original.Replacement);
                strcpy_s(Pairs[Index]->Replacement, sizeof(Pairs[Index]->Replacement),
                    Original.Current);
                NeedDriver = 1;
            } else {
                ZeroMemory(Pairs[Index], sizeof(*Pairs[Index]));
                fwprintf(stderr, L"  SMBIOS item %d is unexpected/unavailable; left unchanged.\n", Index);
                ++Failures;
            }
        }
    }

    if (NeedDriver) {
        ZeroMemory(Error, sizeof(Error));
        if (!rs_driver_ensure(Error, _countof(Error))) {
            fwprintf(stderr, L"Cannot restore runtime values: %s\n", Error);
            ++Failures;
        }
    }
    if (rs_driver_open()) {
        for (Disk = 0; Disk < RS_MAX_DISKS; ++Disk) {
            char Serial[RS_SERIAL_CAP];
            if (!rs_query_disk(Disk, Serial, sizeof(Serial)) ||
                strcmp(Serial, backup->Disks[Disk].Replacement) != 0)
                continue;
            {
                LONG Status = rs_driver_set_serial(Disk, backup->Disks[Disk].Original,
                    backup->Disks[Disk].OriginalModel,
                    backup->Disks[Disk].OriginalRevision);
                if (Status < 0 || !rs_query_disk(Disk, Serial, sizeof(Serial)) ||
                    strcmp(Serial, backup->Disks[Disk].Original) != 0) {
                    fwprintf(stderr, L"  PhysicalDrive%lu restore failed (0x%08lX).\n",
                        Disk, (ULONG)Status);
                    ++Failures;
                } else {
                    backup->Disks[Disk].Applied = 0;
                    backup->Disks[Disk].Attempted = 0;
                    ZeroMemory(backup->Disks[Disk].Replacement,
                        sizeof(backup->Disks[Disk].Replacement));
                    wprintf(L"  PhysicalDrive%lu: original serial restored\n", Disk);
                }
            }
        }
        if (FirmwareRequest.System.Replacement[0] ||
            FirmwareRequest.Board.Replacement[0] ||
            FirmwareRequest.Chassis.Replacement[0] ||
            (g_Bios.Captured && rs_bios_has_smbios(&g_Bios))) {
            RS_SMBIOS_REPLY Reply;
            LONG Status = rs_send_firmware(&FirmwareRequest.System,
                &FirmwareRequest.Board, &FirmwareRequest.Chassis,
                &g_Bios, 1, &Reply);
            RS_FIRMWARE_STATE Check;
            RS_SMBIOS_PAIR* RequestPairs[3] = { &FirmwareRequest.System,
                &FirmwareRequest.Board, &FirmwareRequest.Chassis };
            RS_SMBIOS_PAIR* BackupPairs[3] = { &backup->Firmware.System,
                &backup->Firmware.Board, &backup->Firmware.Chassis };
            const RS_SMBIOS_PAIR* CurrentPairs[3] = { &Check.System,
                &Check.Board, &Check.Chassis };
            if (Status < 0)
                fwprintf(stderr, L"  SMBIOS restore request reported 0x%08lX; checking the raw table.\n",
                    (ULONG)Status);
            wprintf(L"  SMBIOS driver restore write mask: 0x%lX\n",
                Reply.AppliedMask);
            ZeroMemory(&Check, sizeof(Check));
            rs_capture_firmware(&Check);
            for (Index = 0; Index < 3; ++Index) {
                if (!RequestPairs[Index]->Replacement[0])
                    continue;
                if (CurrentPairs[Index]->Current[0] &&
                    strcmp(CurrentPairs[Index]->Current,
                        BackupPairs[Index]->Current) == 0) {
                    backup->Firmware.AppliedMask &= ~(1UL << Index);
                    ZeroMemory(BackupPairs[Index]->Replacement,
                        sizeof(BackupPairs[Index]->Replacement));
                    wprintf(L"  SMBIOS item %d: original serial verified\n", Index);
                } else {
                    fwprintf(stderr, L"  SMBIOS item %d did not verify after restore.\n", Index);
                    ++Failures;
                }
            }
            if (g_Bios.Captured && rs_bios_has_smbios(&g_Bios)) {
                UCHAR* Firmware;
                DWORD FirmwareSize;
                DWORD FirmwareTable;
                Firmware = (UCHAR*)rs_read_firmware(&FirmwareSize);
                if (!Firmware || !rs_firmware_valid(Firmware, FirmwareSize,
                        &FirmwareTable) ||
                    rs_bios_verify_raw(&g_Bios, Firmware + 8, FirmwareTable,
                        1, Error, _countof(Error))) {
                    fwprintf(stderr, L"  Full SMBIOS identity did not verify after restore.\n");
                    ++Failures;
                } else {
                    wprintf(L"  Full SMBIOS identity: original verified\n");
                }
                free(Firmware);
            }
            if ((g_Bios.Captured &&
                 (options->Firmware || options->BiosRegistry)) ||
                (options->WinId && g_WinId.Captured)) {
                wprintf(L"  Refreshing WMI hardware caches...\n");
                if (!rs_refresh_wmi())
                    fwprintf(stderr, L"  WMI refresh failed; reboot to refresh WMI.\n");
            }
        }
        if (!rs_driver_disable()) {
            fwprintf(stderr, L"Driver disable reported busy/failure; reboot to clear runtime state.\n");
            ++Failures;
        }
    }

    backup->Firmware.Attempted = backup->Firmware.AppliedMask != 0;
    if (!rs_save_backup(backup))
        ++Failures;
    return Failures;
}

static int rs_selftest(void)
{
    wchar_t Temp[MAX_PATH * 2];
    wchar_t Path[MAX_PATH * 2];
    RS_BACKUP Backup;
    RS_BACKUP Loaded;
    char RandomA[32];
    char RandomB[32];
    HRSRC Mapper;
    HRSRC Driver;
    DWORD Length;

    Length = GetTempPathW(_countof(Temp), Temp);
    if (!Length || Length >= _countof(Temp))
        return 0;
    _snwprintf_s(Path, _countof(Path), _TRUNCATE,
        L"%sMidnight-selftest-%lu.dat", Temp, GetCurrentProcessId());
    ZeroMemory(&Backup, sizeof(Backup));
    Backup.Registry[0].Captured = 1;
    Backup.Registry[0].Exists = 1;
    Backup.Registry[0].Type = REG_SZ;
    Backup.Volume.Captured = 1;
    Backup.Volume.Job.OriginalSerial = 0x12345678;
    Backup.Volume.Job.ReplacementSerial = 0x87654321;
    if (!rs_backup_save(Path, &Backup) || rs_backup_load(Path, &Loaded) != 1 ||
        Loaded.Volume.Job.OriginalSerial != 0x12345678 ||
        Loaded.Volume.Job.ReplacementSerial != 0x87654321) {
        DeleteFileW(Path);
        fwprintf(stderr, L"SELFTEST: atomic backup round trip FAILED\n");
        return 0;
    }
    DeleteFileW(Path);
    rs_random_text(RandomA, 31);
    rs_random_text(RandomB, 31);
    if (strlen(RandomA) != 31 || strcmp(RandomA, RandomB) == 0) {
        fwprintf(stderr, L"SELFTEST: random generation FAILED\n");
        return 0;
    }
    Mapper = FindResourceW(NULL, MAKEINTRESOURCEW(RS_RCDATA_MAPPER), RT_RCDATA);
    Driver = FindResourceW(NULL, MAKEINTRESOURCEW(RS_RCDATA_DRIVER), RT_RCDATA);
    if (!Mapper || !Driver || !SizeofResource(NULL, Mapper) ||
        !SizeofResource(NULL, Driver)) {
        fwprintf(stderr, L"SELFTEST: embedded payload FAILED\n");
        return 0;
    }
    wprintf(L"SELFTEST OK: backup, random generation, and embedded payload checks passed.\n");
    return 1;
}

static int rs_parse_volume(const wchar_t* text, RS_OPTIONS* options)
{
    if (!text || !((text[0] >= L'C' && text[0] <= L'Z') ||
        (text[0] >= L'c' && text[0] <= L'z')))
        return 0;
    if (text[1] != L':' || (text[2] && text[2] != L'\\') || (text[2] && text[3]))
        return 0;
    options->VolumeRoot[0] = (wchar_t)towupper(text[0]);
    options->VolumeRoot[1] = L':';
    options->VolumeRoot[2] = L'\\';
    options->VolumeRoot[3] = 0;
    options->Volume = 1;
    return 1;
}

int wmain(int argc, wchar_t** argv)
{
    RS_OPTIONS Options;
    RS_BACKUP Backup;
    int Failures = 0;
    int Index;

    _setmode(_fileno(stdout), _O_U8TEXT);
    _setmode(_fileno(stderr), _O_U8TEXT);
    ZeroMemory(&Options, sizeof(Options));
    ZeroMemory(&Backup, sizeof(Backup));
    Options.Disk = 1;
    Options.Firmware = 1;
    Options.BiosRegistry = 1;
    Options.Nic = 1;
    Options.Gpu = 1;
    Options.Monitor = 1;
    Options.WinId = 1;
    if (argc < 2) {
        FreeConsole();
        return rs_gui_run(GetModuleHandleW(NULL));
    }
    if (argc == 2 && !_wcsicmp(argv[1], L"--gui")) {
        FreeConsole();
        return rs_gui_run(GetModuleHandleW(NULL));
    }
    if (!_wcsicmp(argv[1], L"gpuid")) {
        rs_gpu_probe_mode(argc > 2 && !_wcsicmp(argv[2], L"patch"));
        return 0;
    }
    if (!_wcsicmp(argv[1], L"machinesid") || !_wcsicmp(argv[1], L"msid-worker"))
        return rs_msid_command(argc, argv);
    if (!_wcsicmp(argv[1], L"nicfilter")) {
        if (argc < 3) {
            fwprintf(stderr, L"Use nicfilter install, remove, or status.\n");
            return 2;
        }
        return rs_nicfilter_command(argv[2]);
    }
    for (Index = 2; Index < argc; ++Index) {
        if (!_wcsicmp(argv[Index], L"--yes"))
            Options.Yes = 1;
        else if (!_wcsicmp(argv[Index], L"--no-disk"))
            Options.Disk = 0;
        else if (!_wcsicmp(argv[Index], L"--no-firmware"))
            Options.Firmware = 0;
        else if (!_wcsicmp(argv[Index], L"--no-bios-registry"))
            Options.BiosRegistry = 0;
        else if (!_wcsicmp(argv[Index], L"--no-nic"))
            Options.Nic = 0;
        else if (!_wcsicmp(argv[Index], L"--no-gpu"))
            Options.Gpu = 0;
        else if (!_wcsicmp(argv[Index], L"--no-monitor"))
            Options.Monitor = 0;
        else if (!_wcsicmp(argv[Index], L"--no-winid"))
            Options.WinId = 0;
        else if (!_wcsicmp(argv[Index], L"--machine-guid"))
            Options.MachineGuid = 1;
        else if (!_wcsicmp(argv[Index], L"--machine-sid"))
            Options.MachineSid = 1;
        else if (!_wcsicmp(argv[Index], L"--product-id"))
            Options.ProductId = 1;
        else if (!_wcsicmp(argv[Index], L"--allow-system-volume"))
            Options.AllowSystemVolume = 1;
        else if (!_wcsicmp(argv[Index], L"--volume") && Index + 1 < argc) {
            if (!rs_parse_volume(argv[++Index], &Options)) {
                fwprintf(stderr, L"Invalid --volume root. Use a drive such as D:.\n");
                return 2;
            }
        } else {
            fwprintf(stderr, L"Unknown or incomplete option: %s\n", argv[Index]);
            return 2;
        }
    }

    if (!_wcsicmp(argv[1], L"selftest"))
        return rs_selftest() ? 0 : 1;
    if (!_wcsicmp(argv[1], L"--help") || !_wcsicmp(argv[1], L"/?")) {
        rs_usage();
        return 0;
    }
    if (!_wcsicmp(argv[1], L"scan")) {
        rs_scan(&Options);
        return 0;
    }
    if (!_wcsicmp(argv[1], L"--enable-testsigning"))
        return rs_enable_testsigning();
    if (!_wcsicmp(argv[1], L"disable")) {
        if (!rs_driver_open()) {
            wprintf(L"Standalone spoofer driver is not loaded.\n");
            return 0;
        }
        return rs_driver_disable() ? 0 : 1;
    }
    if (!rs_backup_location())
        return 1;
    if (!_wcsicmp(argv[1], L"apply")) {
        static const wchar_t* names[6] = { L"backup", L"nic", L"bios",
            L"gpu", L"monitor", L"winid" };
        int loads[6];
        int step;
        loads[0] = rs_load_backup(&Backup, 1);
        loads[1] = rs_load_nic(1);
        loads[2] = rs_load_bios(1);
        loads[3] = rs_load_gpu(1);
        loads[4] = rs_load_monitor(1);
        loads[5] = rs_load_winid(1);
        for (step = 0; step < 6; ++step) {
            if (!loads[step]) {
                fwprintf(stderr, L"The %ls state file could not be read.\n",
                    names[step]);
                return 2;
            }
        }
        if (!rs_confirm(&Options, L"Apply"))
            return 2;
        Failures = rs_apply(&Options, &Backup);
        wprintf(L"\nApply finished with %d issue(s). Verification:\n", Failures);
        Failures += rs_verify(&Backup, RS_SIDE_SPOOF, &Options, 0);
    } else if (!_wcsicmp(argv[1], L"verify")) {
        if (!rs_load_backup(&Backup, 0))
            return 2;
        if (!rs_load_nic(1) || !rs_load_bios(1) ||
            !rs_load_gpu(1) || !rs_load_monitor(1) ||
            !rs_load_winid(1))
            return 2;
        Failures = rs_verify(&Backup, RS_SIDE_ANY, &Options, 1);
    } else if (!_wcsicmp(argv[1], L"restore")) {
        static const wchar_t* restore_names[5] = { L"nic", L"bios",
            L"gpu", L"monitor", L"winid" };
        int restore_loads[5];
        int restore_step;
        wprintf(L"Restore: reading recorded state...\n");
        if (!rs_load_backup(&Backup, 1)) {
            fwprintf(stderr, L"The recorded backup file could not be read.\n");
            return 2;
        }
        restore_loads[0] = rs_load_nic(1);
        restore_loads[1] = rs_load_bios(1);
        restore_loads[2] = rs_load_gpu(1);
        restore_loads[3] = rs_load_monitor(1);
        restore_loads[4] = rs_load_winid(1);
        for (restore_step = 0; restore_step < 5; ++restore_step) {
            if (!restore_loads[restore_step]) {
                fwprintf(stderr, L"The %ls state file could not be read.\n",
                    restore_names[restore_step]);
                return 2;
            }
        }
        if (Options.Volume && (!Backup.Volume.Captured ||
            _wcsicmp(Options.VolumeRoot, Backup.Volume.Job.Root) != 0)) {
            fwprintf(stderr, L"The selected volume does not match the recorded volume backup.\n");
            return 2;
        }
        if (!rs_confirm(&Options, L"Restore"))
            return 2;
        Failures = rs_restore(&Options, &Backup);
        wprintf(L"\nRestore finished with %d issue(s). Verification:\n", Failures);
        Failures += rs_verify(&Backup, RS_SIDE_ORIGINAL, &Options, 0);
    } else {
        rs_usage();
        return 2;
    }
    rs_driver_close();
    return Failures ? 1 : 0;
}