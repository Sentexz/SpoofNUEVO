#ifndef RS_GPU_H_INCLUDED
#define RS_GPU_H_INCLUDED

#include <stddef.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RS_GPU_MAX 8
#define RS_GPU_TEXT_CAP 256
#define RS_GPU_VALUE_COUNT 5
#define RS_GPU_CV_VALUES 5

typedef struct _RS_GPU_VALUE {
    ULONG Exists;
    ULONG Applied;
    DWORD Type;
    DWORD DataSize;
    UCHAR Data[RS_GPU_TEXT_CAP];
    CHAR Current[RS_GPU_TEXT_CAP];
    CHAR Replacement[RS_GPU_TEXT_CAP];
} RS_GPU_VALUE;

typedef struct _RS_GPU_STATE {
    ULONG Captured;
    WCHAR KeyPath[512];
    WCHAR Friendly[128];
    RS_GPU_VALUE Value[RS_GPU_VALUE_COUNT];
    /* The display's PnP description ("@oem24.inf,%nvidia_dev.2702%;Name").
     * This is what DXGI reports through IDXGIAdapter::GetDesc, and it is only
     * re-read when the adapter starts. */
    ULONG EnumCaptured;
    ULONG EnumApplied;
    WCHAR EnumInstance[512];
    WCHAR EnumKeyPath[512];
    WCHAR EnumOriginal[RS_GPU_TEXT_CAP];
    WCHAR EnumSpoof[RS_GPU_TEXT_CAP];
    /* Control\Video\{GUID}\000x mirrors the class key and is read by the
     * display stack (and by games). The driver rewrites it on every adapter
     * start, so apply rewrites it after its own restart. */
    ULONG CvCaptured;
    ULONG CvApplied;
    ULONG CvValueMask;
    ULONG CvIndexMask;
    WCHAR CvGuid[64];
    WCHAR CvOriginal[RS_GPU_CV_VALUES][RS_GPU_TEXT_CAP];
    /* Cached PnP property (DEVPKEY_Device_DeviceDesc). SetupAPI hands this to
     * games and Device Manager; it does not follow the DeviceDesc value. */
    ULONG PropCaptured;
    ULONG PropApplied;
    WCHAR PropOriginal[RS_GPU_TEXT_CAP];
    /* Video memory reported for the spoofed card, so the numbers match the
     * name instead of the physical card. */
    ULONG MemoryCaptured;
    ULONG MemoryApplied;
    ULONGLONG MemoryOriginalBytes;
    ULONG MemoryOriginalLegacy;
    ULONGLONG MemorySpoofBytes;
    ULONG MemorySpoofLegacy;
} RS_GPU_STATE;

int rs_gpu_load(const wchar_t* path, RS_GPU_STATE* items, ULONG* count);
int rs_gpu_save(const wchar_t* path, const RS_GPU_STATE* items, ULONG count);
int rs_gpu_capture(RS_GPU_STATE* items, ULONG* count,
    wchar_t* error, size_t error_capacity);
int rs_gpu_apply(RS_GPU_STATE* items, ULONG count, const wchar_t* path,
    wchar_t* error, size_t error_capacity);
int rs_gpu_restore(RS_GPU_STATE* items, ULONG count, const wchar_t* path,
    wchar_t* error, size_t error_capacity);
int rs_gpu_verify(const RS_GPU_STATE* items, ULONG count,
    int require_original);
void rs_gpu_print_scan(void);
void rs_gpu_probe_mode(int patch);

#ifdef __cplusplus
}
#endif

#endif
