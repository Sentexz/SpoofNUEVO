#ifndef FELONIOUS_TRANSPORT_H
#define FELONIOUS_TRANSPORT_H

#include <windows.h>
#include "../shared/protocol.h"

int rs_state_directory(wchar_t* output, size_t capacity);
int rs_runtime_directory(wchar_t* output, size_t capacity);
int rs_driver_open(void);
int rs_driver_ensure(wchar_t* error, size_t error_capacity);
void rs_driver_close(void);
LONG rs_driver_set_serial(ULONG disk, const char* serial, const char* model,
    const char* revision);
LONG rs_driver_smbios(const RS_SMBIOS_REQUEST* request, RS_SMBIOS_REPLY* reply);
LONG rs_driver_nic(const RS_NIC_REQUEST* request);
LONG rs_driver_nic_status(RS_STATUS_REPLY* reply, ULONG* information);

LONG rs_driver_gpu(const RS_GPU_REQUEST* request, RS_GPU_REPLY* reply,
    ULONG* information);
int rs_driver_disable(void);

#endif
