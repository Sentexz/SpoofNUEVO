/* transport.c - the conversation with the driver.
 *
 * Lesson: the driver is mapped on demand and authenticated with a key. Every
 * request is a fixed-size message; a closed transport returns a specific status
 * so callers can tell "not mapped yet" from "rejected".
 *
 * The driver is normally loaded as a signed kernel service: Easy Anti-Cheat
 * refuses to start while Driver Signature Enforcement is patched off, which is
 * exactly what a manual mapper leaves behind. The mapper stays as a fallback.
 */
#include "transport.h"
#include "resources.h"
#include <identity.h>
#include <winternl.h>
#include <winsvc.h>
#include <stdio.h>
#include <string.h>
#include <sddl.h>
#include <aclapi.h>

#define RS_MAPPER_NAME RT_NAME_BASE L"Mapper.exe"
#define RS_DRIVER_NAME RT_NAME_BASE L".sys"
#define RS_CONFIG_NAME L"kd2.cfg"
#define RS_SERVICE_NAME RT_NAME_BASE

typedef NTSTATUS(WINAPI* RS_NTCREATEFILE)(PHANDLE, ACCESS_MASK,
    POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG, ULONG,
    ULONG, ULONG, PVOID, ULONG);
typedef NTSTATUS(WINAPI* RS_NTIOCTL)(HANDLE, HANDLE, PVOID, PVOID,
    PIO_STATUS_BLOCK, ULONG, PVOID, ULONG, PVOID, ULONG);

static HANDLE g_Device = NULL;
static RS_NTIOCTL g_Ioctl = NULL;
static ULONG g_Key = 0;
static LONG g_OpenStatus = 0;
static int g_ProbeFailed = 0;
static int g_CiReported = 0;

static void rs_join(const wchar_t* base, const wchar_t* leaf,
    wchar_t* output, size_t capacity)
{
    _snwprintf_s(output, capacity, _TRUNCATE, L"%s\\%s", base, leaf);
}

static int rs_make_directory(const wchar_t* path)
{
    return CreateDirectoryW(path, NULL) || GetLastError() == ERROR_ALREADY_EXISTS;
}

int rs_state_directory(wchar_t* output, size_t capacity)
{
    wchar_t Base[MAX_PATH];
    DWORD Length = GetEnvironmentVariableW(L"ProgramData", Base, _countof(Base));
    if (!Length || Length >= _countof(Base))
        wcsncpy_s(Base, _countof(Base), L"C:\\ProgramData", _TRUNCATE);
    _snwprintf_s(output, capacity, _TRUNCATE, L"%s\\" RT_NAME_BASE, Base);
    if (!rs_make_directory(output))
        return 0;
    {
        PSECURITY_DESCRIPTOR Security = NULL;
        PACL Dacl = NULL;
        BOOL DaclPresent = FALSE;
        BOOL DaclDefaulted = FALSE;
        DWORD Status;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)",
                SDDL_REVISION_1, &Security, NULL))
            return 0;
        if (!GetSecurityDescriptorDacl(Security, &DaclPresent, &Dacl,
                &DaclDefaulted) || !DaclPresent || !Dacl) {
            LocalFree(Security);
            return 0;
        }
        Status = SetNamedSecurityInfoW(output, SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            NULL, NULL, Dacl, NULL);
        LocalFree(Security);
        if (Status != ERROR_SUCCESS)
            return 0;
    }
    return 1;
}

int rs_runtime_directory(wchar_t* output, size_t capacity)
{
    wchar_t State[MAX_PATH * 2];
    if (!rs_state_directory(State, _countof(State)))
        return 0;
    rs_join(State, L"runtime", output, capacity);
    return rs_make_directory(output);
}

static ULONG rs_mix(ULONG seed)
{
    ULONGLONG Value = (ULONGLONG)seed + 0x9E3779B97F4A7C15ULL;
    Value = (Value ^ (Value >> 30)) * 0xBF58476D1CE4E5B9ULL;
    Value = (Value ^ (Value >> 27)) * 0x94D049BB133111EBULL;
    Value ^= Value >> 31;
    return (ULONG)(Value ^ (Value >> 32)) ^ RT_ID_SEED;
}

static ULONG rs_boot_id(void)
{
    HKEY Key = NULL;
    DWORD Value = 0;
    DWORD Size = sizeof(Value);
    DWORD Type = 0;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
            L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management\\PrefetchParameters",
            0, KEY_READ, &Key) == ERROR_SUCCESS) {
        RegQueryValueExW(Key, L"BootId", NULL, &Type, (LPBYTE)&Value, &Size);
        RegCloseKey(Key);
    }
    return Value;
}

static ULONG rs_session_key(void)
{
    ULONG Boot = rs_boot_id();
    ULONG Key = Boot ? rs_mix(Boot ^ RT_KEY_SALT) : 0x52C19E47UL;
    return Key ? Key : 0x52C19E47UL;
}

static LONG rs_raw_ioctl(HANDLE Device, ULONG Code, void* Input,
    ULONG InputLength, void* Output, ULONG OutputLength, PULONG Information)
{
    IO_STATUS_BLOCK StatusBlock;
    NTSTATUS Status;
    ZeroMemory(&StatusBlock, sizeof(StatusBlock));
    if (Information)
        *Information = 0;
    Status = g_Ioctl(Device, NULL, NULL, NULL, &StatusBlock, Code,
        Input, InputLength, Output, OutputLength);
    if (Information)
        *Information = (ULONG)StatusBlock.Information;
    if (Status < 0)
        return Status;
    return StatusBlock.Status;
}

static int rs_probe_handle(HANDLE Device)
{
    RS_PROBE_REQUEST Request;
    RS_PROBE_REPLY Reply;
    ULONG Information = 0;
    LONG Status;

    Request.Key = g_Key;
    Request.Magic = RS_PROBE_MAGIC;
    ZeroMemory(&Reply, sizeof(Reply));
    Status = rs_raw_ioctl(Device, RT_OP_PROBE, &Request, sizeof(Request),
        &Reply, sizeof(Reply), &Information);
    return Status >= 0 && Information == sizeof(Reply) &&
        Reply.Magic == RS_REPLY_MAGIC && Reply.Version == RS_PROTOCOL_VERSION;
}

int rs_driver_open(void)
{
    HMODULE Ntdll;
    RS_NTCREATEFILE Create;
    ULONG Attempt;

    if (g_Device && g_Ioctl)
        return 1;
    Ntdll = GetModuleHandleW(L"ntdll.dll");
    Create = Ntdll ? (RS_NTCREATEFILE)GetProcAddress(Ntdll, "NtCreateFile") : NULL;
    g_Ioctl = Ntdll ? (RS_NTIOCTL)GetProcAddress(Ntdll, "NtDeviceIoControlFile") : NULL;
    g_Key = rs_session_key();
    if (!Create || !g_Ioctl || !g_Key)
        return 0;

    for (Attempt = 0; Attempt < RT_ATTEMPTS; ++Attempt) {
        wchar_t Path[64];
        UNICODE_STRING Name;
        OBJECT_ATTRIBUTES Attributes;
        IO_STATUS_BLOCK StatusBlock;
        HANDLE Device = NULL;
        NTSTATUS Status;

        _snwprintf_s(Path, _countof(Path), _TRUNCATE,
            Attempt ? L"\\Device\\" RT_NAME_BASE L"%lu" : L"\\Device\\" RT_NAME_BASE, Attempt);
        Name.Buffer = Path;
        Name.Length = (USHORT)(wcslen(Path) * sizeof(wchar_t));
        Name.MaximumLength = (USHORT)(Name.Length + sizeof(wchar_t));
        InitializeObjectAttributes(&Attributes, &Name, 0, NULL, NULL);
        ZeroMemory(&StatusBlock, sizeof(StatusBlock));
        Status = Create(&Device, GENERIC_READ | GENERIC_WRITE, &Attributes,
            &StatusBlock, NULL, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
            FILE_OPEN, 0, NULL, 0);
        g_OpenStatus = Status;
        if (Status < 0 || !Device)
            continue;
        if (rs_probe_handle(Device)) {
            g_Device = Device;
            g_ProbeFailed = 0;
            return 1;
        }
        g_ProbeFailed = 1;
        CloseHandle(Device);
    }
    g_Ioctl = NULL;
    return 0;
}

static int rs_write_resource(int resource, const wchar_t* path)
{
    HRSRC Resource = FindResourceW(NULL, MAKEINTRESOURCEW(resource), RT_RCDATA);
    HGLOBAL Loaded;
    const void* Data;
    DWORD Size;
    HANDLE File;
    DWORD Written = 0;
    BOOL Ok;

    if (!Resource)
        return 0;
    Loaded = LoadResource(NULL, Resource);
    Data = Loaded ? LockResource(Loaded) : NULL;
    Size = SizeofResource(NULL, Resource);
    if (!Data || !Size)
        return 0;
    File = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return 0;
    Ok = WriteFile(File, Data, Size, &Written, NULL) && Written == Size &&
        FlushFileBuffers(File);
    CloseHandle(File);
    return Ok != 0;
}

static int rs_driver_target(wchar_t* output, size_t capacity)
{
    wchar_t Windows[MAX_PATH];
    if (!GetWindowsDirectoryW(Windows, _countof(Windows)))
        return 0;
    _snwprintf_s(output, capacity, _TRUNCATE,
        L"%s\\System32\\drivers\\" RT_NAME_BASE L".sys", Windows);
    return 1;
}

/* Loads the driver as a signed kernel service. This is the path that leaves
 * Driver Signature Enforcement untouched, which is what Easy Anti-Cheat wants. */
static int rs_service_load(wchar_t* error, size_t error_capacity)
{
    wchar_t Target[MAX_PATH * 2];
    SC_HANDLE Manager;
    SC_HANDLE Service;
    SERVICE_STATUS Status;
    DWORD Code;
    ULONG Attempt;

    if (!rs_driver_target(Target, _countof(Target))) {
        _snwprintf_s(error, error_capacity, _TRUNCATE,
            L"Could not resolve the driver directory.");
        return 0;
    }
    /* A stale copy is tolerated: the image may be in use by a running service. */
    if (!rs_write_resource(RS_RCDATA_DRIVER, Target) &&
        GetFileAttributesW(Target) == INVALID_FILE_ATTRIBUTES) {
        _snwprintf_s(error, error_capacity, _TRUNCATE,
            L"Could not stage the signed driver in System32\\drivers.");
        return 0;
    }
    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!Manager) {
        _snwprintf_s(error, error_capacity, _TRUNCATE,
            L"OpenSCManager failed (%lu).", GetLastError());
        return 0;
    }
    Service = OpenServiceW(Manager, RS_SERVICE_NAME,
        SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_CHANGE_CONFIG);
    if (Service)
        ChangeServiceConfigW(Service, SERVICE_NO_CHANGE, SERVICE_DEMAND_START,
            SERVICE_NO_CHANGE, Target, NULL, NULL, NULL, NULL, NULL, NULL);
    else {
        Service = CreateServiceW(Manager, RS_SERVICE_NAME, RS_SERVICE_NAME,
            SERVICE_START | SERVICE_QUERY_STATUS | SERVICE_CHANGE_CONFIG,
            SERVICE_KERNEL_DRIVER, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL,
            Target, NULL, NULL, NULL, NULL, NULL);
        if (!Service && GetLastError() == ERROR_SERVICE_EXISTS)
            Service = OpenServiceW(Manager, RS_SERVICE_NAME,
                SERVICE_START | SERVICE_QUERY_STATUS);
    }
    if (!Service) {
        Code = GetLastError();
        CloseServiceHandle(Manager);
        _snwprintf_s(error, error_capacity, _TRUNCATE,
            L"Could not register the driver service (%lu).", Code);
        return 0;
    }

    ZeroMemory(&Status, sizeof(Status));
    if (!StartServiceW(Service, 0, NULL)) {
        Code = GetLastError();
        if (Code != ERROR_SERVICE_ALREADY_RUNNING) {
            QueryServiceStatus(Service, &Status);
            CloseServiceHandle(Service);
            CloseServiceHandle(Manager);
            _snwprintf_s(error, error_capacity, _TRUNCATE,
                L"The driver service did not start (%lu, state %lu, exit 0x%08lX). "
                L"The image must be signed and test signing must be on.",
                Code, Status.dwCurrentState, Status.dwWin32ExitCode);
            return 0;
        }
    }
    for (Attempt = 0; Attempt < 25; ++Attempt) {
        if (QueryServiceStatus(Service, &Status) &&
            Status.dwCurrentState == SERVICE_RUNNING)
            break;
        if (Status.dwCurrentState == SERVICE_STOPPED)
            break;
        Sleep(200);
    }
    CloseServiceHandle(Service);
    CloseServiceHandle(Manager);
    if (Status.dwCurrentState != SERVICE_RUNNING) {
        _snwprintf_s(error, error_capacity, _TRUNCATE,
            L"The driver service stopped while loading (state %lu, exit 0x%08lX). "
            L"Check the signature and test signing.",
            Status.dwCurrentState, Status.dwWin32ExitCode);
        return 0;
    }
    return 1;
}

/* Best effort: a mapper-loaded driver has no service and this is a no-op. */
static void rs_service_unload(void)
{
    SC_HANDLE Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    SC_HANDLE Service;
    SERVICE_STATUS Status;
    ULONG Attempt;

    if (!Manager)
        return;
    Service = OpenServiceW(Manager, RS_SERVICE_NAME,
        SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (!Service) {
        CloseServiceHandle(Manager);
        return;
    }
    ZeroMemory(&Status, sizeof(Status));
    if (ControlService(Service, SERVICE_CONTROL_STOP, &Status)) {
        for (Attempt = 0; Attempt < 25; ++Attempt) {
            if (!QueryServiceStatus(Service, &Status) ||
                Status.dwCurrentState == SERVICE_STOPPED)
                break;
            Sleep(200);
        }
        DeleteService(Service);
    }
    CloseServiceHandle(Service);
    CloseServiceHandle(Manager);
}

static void rs_print_mapper_log(const wchar_t* path)
{
    FILE* File = _wfopen(path, L"r");
    wchar_t Line[2048];
    if (!File)
        return;
    while (fgetws(Line, _countof(Line), File))
        fwprintf(stderr, L"%s", Line);
    fclose(File);
}

static int rs_extract_and_map(wchar_t* error, size_t error_capacity)
{
    wchar_t Runtime[MAX_PATH * 2];
    wchar_t Mapper[MAX_PATH * 2];
    wchar_t Driver[MAX_PATH * 2];
    wchar_t Config[MAX_PATH * 2];
    wchar_t MapperLog[MAX_PATH * 2];
    wchar_t Command[MAX_PATH * 4];
    HANDLE LogHandle;
    FILE* File;
    STARTUPINFOW Startup;
    PROCESS_INFORMATION Process;
    DWORD Wait;
    DWORD ExitCode = 1;

    if (!rs_runtime_directory(Runtime, _countof(Runtime))) {
        _snwprintf_s(error, error_capacity, _TRUNCATE,
            L"Could not create the standalone runtime folder.");
        return 0;
    }
    rs_join(Runtime, RS_MAPPER_NAME, Mapper, _countof(Mapper));
    rs_join(Runtime, RS_DRIVER_NAME, Driver, _countof(Driver));
    rs_join(Runtime, RS_CONFIG_NAME, Config, _countof(Config));
    rs_join(Runtime, L"mapper.log", MapperLog, _countof(MapperLog));
    if (!rs_write_resource(RS_RCDATA_MAPPER, Mapper) ||
        !rs_write_resource(RS_RCDATA_DRIVER, Driver)) {
        _snwprintf_s(error, error_capacity, _TRUNCATE,
            L"Could not extract the standalone mapper/driver payload.");
        return 0;
    }

    File = _wfopen(Config, L"w");
    if (!File) {
        _snwprintf_s(error, error_capacity, _TRUNCATE,
            L"Could not write the standalone mapper configuration.");
        return 0;
    }
    fwprintf(File, L"backend=dse\ncleanup=false\ndriver_dir_system=false\n");
    fclose(File);

    _snwprintf_s(Command, _countof(Command), _TRUNCATE,
        L"\"%s\" --auto \"%s\"", Mapper, Driver);
    LogHandle = CreateFileW(MapperLog, GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (LogHandle == INVALID_HANDLE_VALUE) {
        _snwprintf_s(error, error_capacity, _TRUNCATE,
            L"Could not create the mapper diagnostic log.");
        return 0;
    }
    SetHandleInformation(LogHandle, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    ZeroMemory(&Startup, sizeof(Startup));
    ZeroMemory(&Process, sizeof(Process));
    Startup.cb = sizeof(Startup);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    Startup.hStdOutput = LogHandle;
    Startup.hStdError = LogHandle;
    if (!CreateProcessW(Mapper, Command, NULL, NULL, TRUE, CREATE_NO_WINDOW,
            NULL, Runtime, &Startup, &Process)) {
        CloseHandle(LogHandle);
        _snwprintf_s(error, error_capacity, _TRUNCATE,
            L"Could not start the standalone mapper (%lu).", GetLastError());
        return 0;
    }
    CloseHandle(LogHandle);
    Wait = WaitForSingleObject(Process.hProcess, 120000);
    if (Wait == WAIT_OBJECT_0)
        GetExitCodeProcess(Process.hProcess, &ExitCode);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    if (Wait != WAIT_OBJECT_0 || ExitCode != 0) {
        rs_print_mapper_log(MapperLog);
        _snwprintf_s(error, error_capacity, _TRUNCATE,
            L"Standalone driver mapping failed (wait=%lu, exit=%lu). "
            L"No boot settings were changed. Reboot if a previous mapping is stuck.",
            Wait, ExitCode);
        return 0;
    }
    return 1;
}

/* Reports the code integrity bit once per session. Without this, a failed clean
 * shows up only as a 30007 from the game with no clue which step broke. */
static void rs_report_ci(void)
{
    RS_KEY_REQUEST Request;
    RS_STATUS_REPLY Reply;
    ULONG Information = 0;
    LONG Status;

    if (g_CiReported || !g_Device || !g_Ioctl)
        return;
    g_CiReported = 1;
    ZeroMemory(&Request, sizeof(Request));
    Request.Key = g_Key;
    ZeroMemory(&Reply, sizeof(Reply));
    Status = rs_raw_ioctl(g_Device, RT_OP_STATUS, &Request, sizeof(Request),
        &Reply, sizeof(Reply), &Information);
    if (Status < 0 || Information != sizeof(Reply)) {
        fwprintf(stderr,
            L"  Code integrity: state unavailable (0x%08lX)\n", (ULONG)Status);
        return;
    }
    if (Reply.CiActive)
        fwprintf(stderr,
            L"  Code integrity: test signing bit cleared (0x%08lX).\n",
            (ULONG)Reply.CiCleanStatus);
    else
        fwprintf(stderr,
            L"  Code integrity: test signing bit STILL SET (clean=0x%08lX); "
            L"EAC will answer 30007.\n", (ULONG)Reply.CiCleanStatus);
}

int rs_driver_ensure(wchar_t* error, size_t error_capacity)
{
    wchar_t ServiceError[512];
    ULONG Attempt;

    if (rs_driver_open()) {
        rs_report_ci();
        return 1;
    }

    ZeroMemory(ServiceError, sizeof(ServiceError));
    if (rs_service_load(ServiceError, _countof(ServiceError))) {
        for (Attempt = 0; Attempt < 25; ++Attempt) {
            if (rs_driver_open()) {
                rs_report_ci();
                return 1;
            }
            Sleep(200);
        }
        _snwprintf_s(error, error_capacity, _TRUNCATE,
            L"The driver service is running but its device never answered "
            L"(create=0x%08lX, probe_failed=%d).", (ULONG)g_OpenStatus,
            g_ProbeFailed);
        return 0;
    }

    fwprintf(stderr, L"  Signed service load failed, falling back to the mapper: %s\n",
        ServiceError);

    {
        wchar_t MapperError[512];
        ZeroMemory(MapperError, sizeof(MapperError));
        if (!rs_extract_and_map(MapperError, _countof(MapperError))) {
            _snwprintf_s(error, error_capacity, _TRUNCATE,
                L"service: %s | mapper: %s", ServiceError, MapperError);
            return 0;
        }
    }
    for (Attempt = 0; Attempt < 25; ++Attempt) {
        if (rs_driver_open()) {
            rs_report_ci();
            return 1;
        }
        Sleep(200);
    }
    _snwprintf_s(error, error_capacity, _TRUNCATE,
        L"The mapped driver did not answer its authenticated probe.");
    return 0;
}

LONG rs_driver_set_serial(ULONG disk, const char* serial, const char* model,
    const char* revision)
{
    RS_SERIAL_REQUEST Request;
    if (!g_Device || !g_Ioctl || !serial)
        return STATUS_INVALID_PARAMETER;
    ZeroMemory(&Request, sizeof(Request));
    Request.Key = g_Key;
    Request.Disk = disk;
    strncpy_s(Request.Serial, sizeof(Request.Serial), serial, _TRUNCATE);
    if (model)
        strncpy_s(Request.Model, sizeof(Request.Model), model, _TRUNCATE);
    if (revision)
        strncpy_s(Request.Revision, sizeof(Request.Revision), revision,
            _TRUNCATE);
    return rs_raw_ioctl(g_Device, RT_OP_SERIAL, &Request, sizeof(Request),
        NULL, 0, NULL);
}

LONG rs_driver_nic(const RS_NIC_REQUEST* request)
{
    RS_NIC_REQUEST Local;
    if (!g_Device || !g_Ioctl || !request)
        return STATUS_INVALID_PARAMETER;
    Local = *request;
    Local.Key = g_Key;
    return rs_raw_ioctl(g_Device, RT_OP_NIC, &Local, sizeof(Local),
        NULL, 0, NULL);
}

LONG rs_driver_nic_status(RS_STATUS_REPLY* reply, ULONG* information)
{
    RS_KEY_REQUEST Request;
    if (!g_Device || !g_Ioctl || !reply)
        return STATUS_INVALID_PARAMETER;
    ZeroMemory(&Request, sizeof(Request));
    Request.Key = g_Key;
    return rs_raw_ioctl(g_Device, RT_OP_STATUS, &Request, sizeof(Request),
        reply, sizeof(*reply), information);
}

LONG rs_driver_gpu(const RS_GPU_REQUEST* request, RS_GPU_REPLY* reply,
    ULONG* information)
{
    RS_GPU_REQUEST Local;
    if (!g_Device || !g_Ioctl || !request || !reply)
        return STATUS_INVALID_PARAMETER;
    Local = *request;
    Local.Key = g_Key;
    return rs_raw_ioctl(g_Device, RT_OP_GPU, &Local, sizeof(Local),
        reply, sizeof(*reply), information);
}

static void rs_print_smbios_diagnostics(void);

void rs_driver_close(void)
{
    if (g_Device)
        rs_print_smbios_diagnostics();
    if (g_Device)
        CloseHandle(g_Device);
    g_Device = NULL;
    g_Ioctl = NULL;
    g_CiReported = 0;
}

static void rs_print_smbios_diagnostics(void)
{
    RS_KEY_REQUEST Request;
    RS_STATUS_REPLY Reply;
    ULONG Information = 0;
    LONG Status;
    if (!g_Device || !g_Ioctl)
        return;
    Request.Key = g_Key;
    ZeroMemory(&Reply, sizeof(Reply));
    Status = rs_raw_ioctl(g_Device, RT_OP_STATUS, &Request, sizeof(Request),
        &Reply, sizeof(Reply), &Information);
    if (Status < 0 || Information != sizeof(Reply))
        return;
    fwprintf(stderr,
        L"  SMBIOS diagnostics: candidates=%lu valid_tables=%lu "
        L"bigpool_count=%lu bigpool_stride=%lu bigpool_pages=%lu physical_pages=%lu\n"
        L"  bigpool=0x%08lX extension=0x%08lX image=0x%08lX physical=0x%08lX ntos_base=0x%llX\n",
        Reply.Candidates, Reply.ValidTables, Reply.BigPoolCount,
        Reply.BigPoolStride, Reply.BigPoolPages, Reply.PhysicalPages,
        (ULONG)Reply.BigPoolStatus, (ULONG)Reply.ExtensionStatus,
        (ULONG)Reply.ImageStatus, (ULONG)Reply.PhysicalStatus,
        Reply.NtosBase);
    fwprintf(stderr,
        L"  physical candidates: var0=0x%llX value0=0x%llX available0=0x%lX length0=0x%lX\n"
        L"                       var1=0x%llX value1=0x%llX available1=0x%lX length1=0x%lX\n"
        L"  firmware: hook=0x%08lX provider=0x%08lX calls=%lu prefixes=%lu "
        L"buffer=0x%llX length=%lu\n",
        Reply.PhysicalVariable0, Reply.PhysicalValue0,
        Reply.PhysicalAvailable0, Reply.PhysicalLength0,
        Reply.PhysicalVariable1, Reply.PhysicalValue1,
        Reply.PhysicalAvailable1, Reply.PhysicalLength1,
        (ULONG)Reply.FirmwareHookStatus, Reply.FirmwareProvider,
        Reply.FirmwareCalls, Reply.FirmwarePrefixMatches,
        Reply.FirmwareBuffer, Reply.FirmwareBufferLength);
    {
        ULONG Index;
        fwprintf(stderr, L"  physical probe0 map=0x%08lX validate=0x%08lX: ",
            (ULONG)Reply.PhysicalMapStatus0,
            (ULONG)Reply.PhysicalValidate0);
        for (Index = 0; Index < sizeof(Reply.PhysicalProbe0); ++Index)
            fwprintf(stderr, L"%02X ", Reply.PhysicalProbe0[Index]);
        fwprintf(stderr, L"\n  physical probe1 map=0x%08lX validate=0x%08lX: ",
            (ULONG)Reply.PhysicalMapStatus1,
            (ULONG)Reply.PhysicalValidate1);
        for (Index = 0; Index < sizeof(Reply.PhysicalProbe1); ++Index)
            fwprintf(stderr, L"%02X ", Reply.PhysicalProbe1[Index]);
        fwprintf(stderr, L"\n");
    }
    fwprintf(stderr,
        L"  physical try0 result=%d found=0x%lX applied=0x%lX write=0x%08lX system=%S\n"
        L"  physical try1 result=%d found=0x%lX applied=0x%lX write=0x%08lX system=%S\n",
        Reply.PhysicalResult0, Reply.PhysicalFound0,
        Reply.PhysicalApplied0, (ULONG)Reply.PhysicalWrite0,
        Reply.PhysicalSystem0, Reply.PhysicalResult1,
        Reply.PhysicalFound1, Reply.PhysicalApplied1,
        (ULONG)Reply.PhysicalWrite1, Reply.PhysicalSystem1);
}

static DWORD WINAPI rs_smbios_progress(PVOID parameter)
{
    HANDLE Done = (HANDLE)parameter;
    ULONG Pool = 0;
    ULONG Physical = 0;

    while (WaitForSingleObject(Done, 2000) == WAIT_TIMEOUT) {
        RS_KEY_REQUEST Request;
        RS_STATUS_REPLY Reply;
        ULONG Information = 0;
        LONG Status;
        Request.Key = g_Key;
        ZeroMemory(&Reply, sizeof(Reply));
        Status = rs_raw_ioctl(g_Device, RT_OP_STATUS, &Request,
            sizeof(Request), &Reply, sizeof(Reply), &Information);
        if (Status < 0 || Information != sizeof(Reply))
            continue;
        if (Reply.BigPoolPages != Pool || Reply.PhysicalPages != Physical) {
            Pool = Reply.BigPoolPages;
            Physical = Reply.PhysicalPages;
            fwprintf(stderr,
                L"  SMBIOS progress: pool_pages=%lu physical_pages=%lu\n",
                Pool, Physical);
        }
    }
    return 0;
}

LONG rs_driver_smbios(const RS_SMBIOS_REQUEST* request, RS_SMBIOS_REPLY* reply)
{
    RS_SMBIOS_REQUEST Authenticated;
    ULONG Information = 0;
    LONG Status;
    HANDLE Done;
    HANDLE Progress;
    if (!g_Device || !g_Ioctl || !request || !reply)
        return STATUS_INVALID_PARAMETER;
    Authenticated = *request;
    Authenticated.Key = g_Key;
    Authenticated.Reserved = 0;
    ZeroMemory(reply, sizeof(*reply));
    fwprintf(stderr, L"  SMBIOS request system=%S board=%S chassis=%S\n",
        request->System.Current, request->Board.Current,
        request->Chassis.Current);
    fwprintf(stderr, L"  SMBIOS: starting bounded pool/physical discovery...\n");
    Done = CreateEventW(NULL, TRUE, FALSE, NULL);
    Progress = Done ? CreateThread(NULL, 0, rs_smbios_progress,
        Done, 0, NULL) : NULL;
    Status = rs_raw_ioctl(g_Device, RT_OP_SMBIOS, &Authenticated,
        sizeof(Authenticated), reply, sizeof(*reply), &Information);
    if (Done)
        SetEvent(Done);
    if (Progress) {
        WaitForSingleObject(Progress, INFINITE);
        CloseHandle(Progress);
    }
    if (Done)
        CloseHandle(Done);
    if (Status >= 0 && Information != sizeof(*reply))
        return STATUS_INVALID_PARAMETER;
    rs_print_smbios_diagnostics();
    return Status;
}

int rs_driver_disable(void)
{
    RS_KEY_REQUEST Request;
    LONG Status;
    if (!g_Device || !g_Ioctl)
        return 0;
    Request.Key = g_Key;
    Status = rs_raw_ioctl(g_Device, RT_OP_DISABLE, &Request, sizeof(Request),
        NULL, 0, NULL);
    rs_driver_close();
    rs_service_unload();
    return Status >= 0;
}