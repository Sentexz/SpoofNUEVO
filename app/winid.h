#ifndef RS_WINID_H_INCLUDED
#define RS_WINID_H_INCLUDED

#include <stddef.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RS_WINID_COUNT 4
#define RS_WINID_CAP 512

typedef struct _RS_WINID_VALUE {
    ULONG Captured;
    ULONG Applied;
    ULONG Exists;
    DWORD Type;
    DWORD Size;
    DWORD ReplacementSize;
    UCHAR Data[RS_WINID_CAP];
    UCHAR Replacement[RS_WINID_CAP];
} RS_WINID_VALUE;

typedef struct _RS_WINID_STATE {
    ULONG Captured;
    RS_WINID_VALUE Value[RS_WINID_COUNT];
} RS_WINID_STATE;

int rs_winid_load(const wchar_t* path, RS_WINID_STATE* state);
int rs_winid_save(const wchar_t* path, const RS_WINID_STATE* state);
int rs_winid_capture(RS_WINID_STATE* state, wchar_t* error,
    size_t error_capacity);
int rs_winid_apply(RS_WINID_STATE* state, const wchar_t* path,
    wchar_t* error, size_t error_capacity);
int rs_winid_restore(RS_WINID_STATE* state, const wchar_t* path,
    wchar_t* error, size_t error_capacity);
int rs_winid_verify(const RS_WINID_STATE* state, int require_original);
void rs_winid_print_scan(void);

#ifdef __cplusplus
}
#endif

#endif
