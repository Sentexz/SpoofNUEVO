/* Felonious NIC identity filter.
 *
 * Makes OID_802_3_PERMANENT_ADDRESS agree with the current (overridden)
 * address so a permanent-MAC read cannot reveal the physical NIC.  When no
 * NetworkAddress override is present the filter is transparent.
 *
 * The override is read straight from the miniport's registry instance key at
 * attach and at every restart, because a pause/restart cycle does not re-attach
 * the filter module.
 */
#include <ndis.h>
#include <ntstrsafe.h>
#include "nicfilter.h"

static NDIS_HANDLE g_FilterDriverHandle;
static PDRIVER_OBJECT g_DriverObject;

typedef struct _MS_FILTER {
    NDIS_HANDLE FilterHandle;
    NDIS_STRING FilterModuleName;
    NDIS_STRING MiniportName;
    NDIS_STRING InstanceName;
    UCHAR PhysicalMac[NDIS_MAX_PHYS_ADDRESS_LENGTH];
    ULONG PhysicalMacLength;
    UCHAR CurrentMac[NDIS_MAX_PHYS_ADDRESS_LENGTH];
    ULONG CurrentMacLength;
    LONG Paused;
} MS_FILTER, *PMS_FILTER;

static const NDIS_STRING FriendlyName =
    NDIS_STRING_CONST("Felonious NIC Identity Filter");
static const NDIS_STRING UniqueName =
    NDIS_STRING_CONST("{9f2f8ba5-7d20-4d18-91f3-6dce8d1e4a71}");
static const NDIS_STRING ServiceName =
    NDIS_STRING_CONST("RRSpooferNic");

static VOID FilterUnload(PDRIVER_OBJECT DriverObject);
static NDIS_STATUS FilterAttach(NDIS_HANDLE, NDIS_HANDLE,
    PNDIS_FILTER_ATTACH_PARAMETERS);
static VOID FilterDetach(NDIS_HANDLE);
static NDIS_STATUS FilterRestart(NDIS_HANDLE,
    PNDIS_FILTER_RESTART_PARAMETERS);
static NDIS_STATUS FilterPause(NDIS_HANDLE,
    PNDIS_FILTER_PAUSE_PARAMETERS);
static NDIS_STATUS FilterOidRequest(NDIS_HANDLE, PNDIS_OID_REQUEST);
static VOID FilterOidRequestComplete(NDIS_HANDLE, PNDIS_OID_REQUEST,
    NDIS_STATUS);
static VOID FilterCancelOidRequest(NDIS_HANDLE, PVOID);

static VOID CopyName(PNDIS_STRING Destination, PNDIS_STRING Source,
    PUCHAR* Cursor)
{
    if (!Source || !Source->Length) {
        Destination->Length = 0;
        Destination->MaximumLength = 0;
        Destination->Buffer = (PWSTR)*Cursor;
        return;
    }
    Destination->Length = Source->Length;
    Destination->MaximumLength = Source->Length;
    Destination->Buffer = (PWSTR)*Cursor;
    NdisMoveMemory(Destination->Buffer, Source->Buffer, Source->Length);
    *Cursor += Source->Length;
}

static int HexNibble(WCHAR Character)
{
    if (Character >= L'0' && Character <= L'9')
        return Character - L'0';
    if (Character >= L'a' && Character <= L'f')
        return Character - L'a' + 10;
    if (Character >= L'A' && Character <= L'F')
        return Character - L'A' + 10;
    return -1;
}

/* Reads NetworkAddress from the miniport instance key.  Returns TRUE when a
 * well-formed 12 hex digit value was found. */
static BOOLEAN ReadRegistryMac(PMS_FILTER Filter, UCHAR Output[6])
{
    WCHAR PathText[208];
    UNICODE_STRING Path;
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING ValueName;
    HANDLE Key = NULL;
    UCHAR Buffer[128];
    ULONG Size = sizeof(Buffer);
    PKEY_VALUE_PARTIAL_INFORMATION Partial =
        (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    ULONG Index;
    UCHAR Mac[6];
    int High;
    int Low;

    if (Filter->InstanceName.Length == 0 ||
        Filter->InstanceName.Length > 400)
        return FALSE;

    Path.Length = Filter->InstanceName.Length;
    Path.MaximumLength = Filter->InstanceName.Length + sizeof(WCHAR);
    if (Path.MaximumLength > sizeof(PathText))
        return FALSE;
    Path.Buffer = PathText;
    NdisMoveMemory(PathText, Filter->InstanceName.Buffer,
        Filter->InstanceName.Length);
    PathText[Filter->InstanceName.Length / sizeof(WCHAR)] = 0;

    InitializeObjectAttributes(&Attributes, &Path,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&Key, KEY_READ, &Attributes)))
        return FALSE;

    RtlInitUnicodeString(&ValueName, L"NetworkAddress");
    if (!NT_SUCCESS(ZwQueryValueKey(Key, &ValueName,
            KeyValuePartialInformation, Buffer, Size, &Size))) {
        ZwClose(Key);
        return FALSE;
    }
    ZwClose(Key);

    if (Partial->Type != REG_SZ || Partial->DataLength < 12 * sizeof(WCHAR))
        return FALSE;
    if (Partial->DataLength > 12 * sizeof(WCHAR) + sizeof(WCHAR))
        return FALSE;

    {
        const WCHAR* Text = (const WCHAR*)Partial->Data;
        for (Index = 0; Index < 6; ++Index) {
            High = HexNibble(Text[Index * 2]);
            Low = HexNibble(Text[Index * 2 + 1]);
            if (High < 0 || Low < 0)
                return FALSE;
            Mac[Index] = (UCHAR)((High << 4) | Low);
        }
    }
    NdisMoveMemory(Output, Mac, 6);
    return TRUE;
}

static VOID RefreshCurrentMac(PMS_FILTER Filter)
{
    if (Filter->PhysicalMacLength != 6)
        return;
    NdisMoveMemory(Filter->CurrentMac, Filter->PhysicalMac, 6);
    Filter->CurrentMacLength = 6;
    if (ReadRegistryMac(Filter, Filter->CurrentMac))
        Filter->CurrentMacLength = 6;
}

static NDIS_STATUS FilterAttach(NDIS_HANDLE NdisFilterHandle,
    NDIS_HANDLE FilterDriverContext,
    PNDIS_FILTER_ATTACH_PARAMETERS AttachParameters)
{
    PMS_FILTER Filter;
    NDIS_FILTER_ATTRIBUTES Attributes;
    NDIS_STATUS Status;
    ULONG Size = sizeof(MS_FILTER) +
        (AttachParameters->FilterModuleGuidName ?
            AttachParameters->FilterModuleGuidName->Length : 0) +
        (AttachParameters->BaseMiniportName ?
            AttachParameters->BaseMiniportName->Length : 0) +
        (AttachParameters->BaseMiniportInstanceName ?
            AttachParameters->BaseMiniportInstanceName->Length : 0);
    PUCHAR Cursor;

    if (FilterDriverContext != (NDIS_HANDLE)g_DriverObject)
        return NDIS_STATUS_INVALID_PARAMETER;
    if (AttachParameters->MiniportMediaType != NdisMedium802_3 &&
        AttachParameters->MiniportMediaType != NdisMediumNative802_11)
        return NDIS_STATUS_INVALID_PARAMETER;

    Filter = (PMS_FILTER)NdisAllocateMemoryWithTagPriority(NdisFilterHandle,
        Size, FILTER_TAG, NormalPoolPriority);
    if (!Filter)
        return NDIS_STATUS_RESOURCES;
    NdisZeroMemory(Filter, sizeof(*Filter));

    Cursor = (PUCHAR)Filter + sizeof(*Filter);
    CopyName(&Filter->FilterModuleName,
        AttachParameters->FilterModuleGuidName, &Cursor);
    CopyName(&Filter->MiniportName,
        AttachParameters->BaseMiniportName, &Cursor);
    CopyName(&Filter->InstanceName,
        AttachParameters->BaseMiniportInstanceName, &Cursor);

    Filter->FilterHandle = NdisFilterHandle;
    Filter->Paused = TRUE;
    Filter->PhysicalMacLength =
        min(AttachParameters->MacAddressLength, sizeof(Filter->PhysicalMac));
    NdisMoveMemory(Filter->PhysicalMac, AttachParameters->CurrentMacAddress,
        Filter->PhysicalMacLength);
    RefreshCurrentMac(Filter);

    NdisZeroMemory(&Attributes, sizeof(Attributes));
    Attributes.Header.Type = NDIS_OBJECT_TYPE_FILTER_ATTRIBUTES;
    Attributes.Header.Revision = NDIS_FILTER_ATTRIBUTES_REVISION_1;
    Attributes.Header.Size = sizeof(Attributes);
    Status = NdisFSetAttributes(NdisFilterHandle, Filter, &Attributes);
    if (Status != NDIS_STATUS_SUCCESS) {
        NdisFreeMemoryWithTagPriority(NdisFilterHandle, Filter, FILTER_TAG);
        return Status;
    }
    return NDIS_STATUS_SUCCESS;
}

static VOID FilterDetach(NDIS_HANDLE FilterModuleContext)
{
    PMS_FILTER Filter = (PMS_FILTER)FilterModuleContext;
    if (Filter)
        NdisFreeMemoryWithTagPriority(Filter->FilterHandle, Filter, FILTER_TAG);
}

static NDIS_STATUS FilterRestart(NDIS_HANDLE FilterModuleContext,
    PNDIS_FILTER_RESTART_PARAMETERS RestartParameters)
{
    PMS_FILTER Filter = (PMS_FILTER)FilterModuleContext;
    UNREFERENCED_PARAMETER(RestartParameters);
    /* The adapter was re-enabled; re-read the override before answering. */
    RefreshCurrentMac(Filter);
    InterlockedExchange(&Filter->Paused, FALSE);
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS FilterPause(NDIS_HANDLE FilterModuleContext,
    PNDIS_FILTER_PAUSE_PARAMETERS PauseParameters)
{
    PMS_FILTER Filter = (PMS_FILTER)FilterModuleContext;
    UNREFERENCED_PARAMETER(PauseParameters);
    InterlockedExchange(&Filter->Paused, TRUE);
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS FilterOidRequest(NDIS_HANDLE FilterModuleContext,
    PNDIS_OID_REQUEST Request)
{
    PMS_FILTER Filter = (PMS_FILTER)FilterModuleContext;
    PNDIS_OID_REQUEST Clone = NULL;
    PNDIS_OID_REQUEST* Saved;
    NDIS_STATUS Status;

    /* Clone every request, exactly like the reference lightweight filter.
     * Every request that NDIS later completes through
     * FilterOidRequestComplete is then one of our clones with a valid saved
     * pointer, so the caller's request is completed once and only once. */
    Status = NdisAllocateCloneOidRequest(Filter->FilterHandle, Request,
        FILTER_TAG, &Clone);
    if (Status != NDIS_STATUS_SUCCESS) {
        switch (Request->RequestType) {
        case NdisRequestMethod:
            Request->DATA.METHOD_INFORMATION.BytesRead = 0;
            Request->DATA.METHOD_INFORMATION.BytesNeeded = 0;
            Request->DATA.METHOD_INFORMATION.BytesWritten = 0;
            break;
        case NdisRequestSetInformation:
            Request->DATA.SET_INFORMATION.BytesRead = 0;
            Request->DATA.SET_INFORMATION.BytesNeeded = 0;
            break;
        default:
            Request->DATA.QUERY_INFORMATION.BytesWritten = 0;
            Request->DATA.QUERY_INFORMATION.BytesNeeded = 0;
            break;
        }
        return NDIS_STATUS_FAILURE;
    }

    Saved = (PNDIS_OID_REQUEST*)&Clone->SourceReserved[0];
    *Saved = Request;
    Clone->RequestId = Request->RequestId;

    Status = NdisFOidRequest(Filter->FilterHandle, Clone);
    if (Status != NDIS_STATUS_PENDING) {
        FilterOidRequestComplete(Filter, Clone, Status);
        Status = NDIS_STATUS_PENDING;
    }
    return Status;
}

/* Called by NDIS for every clone we submitted.  Copy the result into the
 * caller's request and complete it exactly once. */
static VOID FilterOidRequestComplete(NDIS_HANDLE FilterModuleContext,
    PNDIS_OID_REQUEST Request, NDIS_STATUS Status)
{
    PMS_FILTER Filter = (PMS_FILTER)FilterModuleContext;
    PNDIS_OID_REQUEST* Saved =
        (PNDIS_OID_REQUEST*)&Request->SourceReserved[0];
    PNDIS_OID_REQUEST Original = *Saved;

    if (!Original)
        return;

    if (Request->RequestType == NdisRequestQueryInformation) {
        ULONG Oid = Request->DATA.QUERY_INFORMATION.Oid;

        if (Oid == OID_802_3_CURRENT_ADDRESS && NT_SUCCESS(Status) &&
            Request->DATA.QUERY_INFORMATION.BytesWritten >= 6 &&
            Request->DATA.QUERY_INFORMATION.InformationBuffer) {
            NdisMoveMemory(Filter->CurrentMac,
                Request->DATA.QUERY_INFORMATION.InformationBuffer, 6);
            Filter->CurrentMacLength = 6;
        }

        /* Report the overridden address as the permanent address. */
        if ((Oid == OID_802_3_PERMANENT_ADDRESS ||
             Oid == OID_802_3_CURRENT_ADDRESS) && NT_SUCCESS(Status) &&
            Request->DATA.QUERY_INFORMATION.InformationBuffer &&
            Request->DATA.QUERY_INFORMATION.InformationBufferLength >= 6) {
            static const UCHAR Marker[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
            NdisMoveMemory(Request->DATA.QUERY_INFORMATION.InformationBuffer,
                Marker, 6);
            Request->DATA.QUERY_INFORMATION.BytesWritten = 6;
            Request->DATA.QUERY_INFORMATION.BytesNeeded = 6;
        }

        Original->DATA.QUERY_INFORMATION.BytesWritten =
            Request->DATA.QUERY_INFORMATION.BytesWritten;
        Original->DATA.QUERY_INFORMATION.BytesNeeded =
            Request->DATA.QUERY_INFORMATION.BytesNeeded;
    } else if (Request->RequestType == NdisRequestSetInformation) {
        Original->DATA.SET_INFORMATION.BytesRead =
            Request->DATA.SET_INFORMATION.BytesRead;
        Original->DATA.SET_INFORMATION.BytesNeeded =
            Request->DATA.SET_INFORMATION.BytesNeeded;
    } else {
        Original->DATA.METHOD_INFORMATION.OutputBufferLength =
            Request->DATA.METHOD_INFORMATION.OutputBufferLength;
        Original->DATA.METHOD_INFORMATION.BytesRead =
            Request->DATA.METHOD_INFORMATION.BytesRead;
        Original->DATA.METHOD_INFORMATION.BytesNeeded =
            Request->DATA.METHOD_INFORMATION.BytesNeeded;
        Original->DATA.METHOD_INFORMATION.BytesWritten =
            Request->DATA.METHOD_INFORMATION.BytesWritten;
    }

    *Saved = NULL;
    NdisFreeCloneOidRequest(Filter->FilterHandle, Request);
    NdisFOidRequestComplete(Filter->FilterHandle, Original, Status);
}

static VOID FilterCancelOidRequest(NDIS_HANDLE FilterModuleContext,
    PVOID RequestId)
{
    PMS_FILTER Filter = (PMS_FILTER)FilterModuleContext;
    NdisFCancelOidRequest(Filter->FilterHandle, RequestId);
}

static VOID FilterUnload(PDRIVER_OBJECT DriverObject)
{
    UNREFERENCED_PARAMETER(DriverObject);
    if (g_FilterDriverHandle)
        NdisFDeregisterFilterDriver(g_FilterDriverHandle);
}

/* Writes the registration status under the driver's service key.  This is the
 * only reliable way to see why a filter failed to start, since SCM collapses
 * most NDIS errors into a generic load failure. */
static VOID RecordRegistrationStatus(ULONG Status)
{
    UNICODE_STRING Path;
    UNICODE_STRING ValueName;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Key = NULL;

    RtlInitUnicodeString(&Path,
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\RRSpooferNic");
    InitializeObjectAttributes(&Attributes, &Path,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&Key, KEY_SET_VALUE, &Attributes)))
        return;
    RtlInitUnicodeString(&ValueName, L"RegistrationStatus");
    ZwSetValueKey(Key, &ValueName, 0, REG_DWORD, &Status, sizeof(Status));
    ZwClose(Key);
}

static VOID RecordProbe(ULONG Index, ULONG Status)
{
    UNICODE_STRING Path;
    UNICODE_STRING ValueName;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE Key = NULL;
    WCHAR Name[32];

    RtlInitUnicodeString(&Path,
        L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\RRSpooferNic");
    InitializeObjectAttributes(&Attributes, &Path,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&Key, KEY_SET_VALUE, &Attributes)))
        return;
    RtlStringCchPrintfW(Name, 32, L"Probe%lu", Index);
    RtlInitUnicodeString(&ValueName, Name);
    ZwSetValueKey(Key, &ValueName, 0, REG_DWORD, &Status, sizeof(Status));
    ZwClose(Key);
}

static ULONG ProbeRegistration(PDRIVER_OBJECT DriverObject, ULONG Mode)
{
    NDIS_FILTER_DRIVER_CHARACTERISTICS Characteristics;
    NDIS_HANDLE Handle = NULL;
    NDIS_STATUS Status;

    NdisZeroMemory(&Characteristics, sizeof(Characteristics));
    Characteristics.Header.Type = NDIS_OBJECT_TYPE_FILTER_DRIVER_CHARACTERISTICS;
    Characteristics.Header.Size = sizeof(Characteristics);
    Characteristics.Header.Revision = Mode == 1 ?
        NDIS_FILTER_CHARACTERISTICS_REVISION_1 :
        NDIS_FILTER_CHARACTERISTICS_REVISION_2;
    Characteristics.MajorNdisVersion = 6;
    Characteristics.MinorNdisVersion = Mode == 1 ? 20 : 30;
    Characteristics.MajorDriverVersion = 1;
    Characteristics.MinorDriverVersion = 0;
    Characteristics.Flags = 0;
    Characteristics.FriendlyName = FriendlyName;
    Characteristics.UniqueName = UniqueName;
    Characteristics.ServiceName = ServiceName;
    Characteristics.AttachHandler = FilterAttach;
    Characteristics.DetachHandler = FilterDetach;
    if (Mode != 1) {
        Characteristics.RestartHandler = FilterRestart;
        Characteristics.PauseHandler = FilterPause;
    }
    if (Mode == 2)
        Characteristics.OidRequestHandler = FilterOidRequest;

    Status = NdisFRegisterFilterDriver(DriverObject,
        (NDIS_HANDLE)g_DriverObject, &Characteristics, &Handle);
    if (Status == NDIS_STATUS_SUCCESS)
        NdisFDeregisterFilterDriver(Handle);
    return (ULONG)Status;
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    NDIS_FILTER_DRIVER_CHARACTERISTICS Characteristics;
    NDIS_STATUS Status;
    UNREFERENCED_PARAMETER(RegistryPath);

    g_DriverObject = DriverObject;
    NdisZeroMemory(&Characteristics, sizeof(Characteristics));
    Characteristics.Header.Type = NDIS_OBJECT_TYPE_FILTER_DRIVER_CHARACTERISTICS;
    Characteristics.Header.Revision = NDIS_FILTER_CHARACTERISTICS_REVISION_2;
    Characteristics.Header.Size = sizeof(Characteristics);
    Characteristics.MajorNdisVersion = 6;
    Characteristics.MinorNdisVersion = 30;
    Characteristics.MajorDriverVersion = 1;
    Characteristics.MinorDriverVersion = 0;
    Characteristics.Flags = 0;
    Characteristics.FriendlyName = FriendlyName;
    Characteristics.UniqueName = UniqueName;
    Characteristics.ServiceName = ServiceName;
    Characteristics.AttachHandler = FilterAttach;
    Characteristics.DetachHandler = FilterDetach;
    Characteristics.RestartHandler = FilterRestart;
    Characteristics.PauseHandler = FilterPause;
    Characteristics.OidRequestHandler = FilterOidRequest;
    Characteristics.OidRequestCompleteHandler = FilterOidRequestComplete;
    Characteristics.CancelOidRequestHandler = FilterCancelOidRequest;
    DriverObject->DriverUnload = FilterUnload;

    Status = NdisFRegisterFilterDriver(DriverObject,
        (NDIS_HANDLE)g_DriverObject, &Characteristics, &g_FilterDriverHandle);
    RecordRegistrationStatus((ULONG)Status);
    if (Status != NDIS_STATUS_SUCCESS) {
        ULONG Mode;
        for (Mode = 0; Mode < 3; ++Mode)
            RecordProbe(Mode, ProbeRegistration(DriverObject, Mode));
    }
    return Status;
}
