#ifndef RS_NICFILT_H_INCLUDED
#define RS_NICFILT_H_INCLUDED

#include <stddef.h>
#include <windows.h>

struct _RS_NIC_STATE;

#ifdef __cplusplus
extern "C" {
#endif

int rs_nicf_apply(const struct _RS_NIC_STATE* items, ULONG count,
    wchar_t* error, size_t error_capacity);
int rs_nicf_clear(wchar_t* error, size_t error_capacity);
int rs_nicf_query_permanent(const wchar_t* guid, UCHAR mac[6]);
void rs_nicf_print_state(void);

#ifdef __cplusplus
}
#endif

#endif /* RS_NICFILT_H_INCLUDED */
