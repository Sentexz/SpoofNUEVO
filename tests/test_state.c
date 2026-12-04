#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include "../app/state.h"

static int Failures = 0;

static void Check(int condition, const char* name)
{
    printf("%s: %s\n", condition ? "PASS" : "FAIL", name);
    if (!condition)
        ++Failures;
}

static void SetOriginal(RS_REGISTRY_STATE* state, const wchar_t* text)
{
    DWORD Size;
    ZeroMemory(state, sizeof(*state));
    Size = (DWORD)((wcslen(text) + 1) * sizeof(wchar_t));
    state->Captured = 1;
    state->Exists = 1;
    state->Type = REG_SZ;
    state->DataSize = Size;
    memcpy(state->Data, text, Size);
}

int main(void)
{
    RS_REGISTRY_STATE State;
    wchar_t Error[256];
    const wchar_t* Original;
    const wchar_t* Replacement;

    SetOriginal(&State, L"ABC-123");
    Check(rs_registry_prepare(RS_REG_BOARD_SERIAL, &State,
        Error, _countof(Error)) == 1, "serial replacement prepared");
    Original = L"ABC-123";
    Replacement = (const wchar_t*)State.AppliedData;
    Check(wcslen(Original) == wcslen(Replacement) && wcscmp(Original, Replacement) != 0,
        "serial replacement is different and same length");
    Check(Replacement[3] == L'-', "serial punctuation preserved");
    {
        wchar_t First[RS_REG_DATA_CAP / sizeof(wchar_t)];
        memcpy(First, State.AppliedData, State.AppliedSize);
        Check(rs_registry_prepare(RS_REG_BOARD_SERIAL, &State,
            Error, _countof(Error)) == 1 &&
            memcmp(First, State.AppliedData, State.AppliedSize) == 0,
            "repeat preparation preserves the recorded replacement");
    }

    SetOriginal(&State, L"00112233-4455-6677-8899-aabbccddeeff");
    Check(rs_registry_prepare(RS_REG_MACHINE_GUID, &State,
        Error, _countof(Error)) == 1, "GUID replacement prepared");
    Replacement = (const wchar_t*)State.AppliedData;
    Check(wcslen(Replacement) == 36 && Replacement[8] == L'-' &&
        Replacement[13] == L'-' && Replacement[18] == L'-' && Replacement[23] == L'-',
        "GUID shape preserved");
    Check(Replacement[14] == L'4', "GUID version is 4");
    Check(wcschr(L"89ab", Replacement[19]) != NULL, "GUID variant is RFC-compatible");

    SetOriginal(&State, L"12345-67890-12345-AA001");
    Check(rs_registry_prepare(RS_REG_PRODUCT_ID, &State,
        Error, _countof(Error)) == 1, "ProductId replacement prepared");
    Replacement = (const wchar_t*)State.AppliedData;
    Check(wcslen(Replacement) == 23 && Replacement[5] == L'-' &&
        Replacement[11] == L'-' && Replacement[17] == L'-',
        "ProductId grouping preserved");

    ZeroMemory(&State, sizeof(State));
    State.Captured = 1;
    State.Exists = 0;
    Check(rs_registry_prepare(RS_REG_SYSTEM_SERIAL, &State,
        Error, _countof(Error)) == 1 && !State.Exists &&
        State.AppliedSize == 13 * sizeof(wchar_t) &&
        ((wchar_t*)State.AppliedData)[12] == 0,
        "missing BIOS serial is created with a new value");


    printf("STATE_REPLACEMENT_TESTS_%s\n", Failures ? "FAILED" : "OK");
    return Failures ? 1 : 0;
}
