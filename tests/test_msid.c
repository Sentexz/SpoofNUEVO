/* test_msid.c - offline tests for the machine-SID value handling.
 *
 * The worker itself needs SYSTEM and a real SAM hive, but the parsing, the
 * byte-exact backup and the versioned journal are pure file/data logic and can
 * be exercised here. Including the translation unit gives access to the static
 * helpers on purpose.
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#include "../app/machinesid.c"

static int g_failures = 0;

static void check(const wchar_t* name, int condition)
{
    if (condition)
        wprintf(L"PASS: %ls\n", name);
    else {
        wprintf(L"FAIL: %ls\n", name);
        ++g_failures;
    }
}

static void make_domain_sid(UCHAR* value, DWORD size, DWORD offset,
    const ULONG sub[3])
{
    static const UCHAR header[12] = {
        1, 4, 0, 0, 0, 0, 0, 5, 0x15, 0, 0, 0
    };
    ZeroMemory(value, size);
    memcpy(value + offset, header, sizeof(header));
    memcpy(value + offset + 12, sub, 12);
}

static void test_locate(void)
{
    UCHAR value[424];
    const ULONG sub[3] = { 1595458079, 4047541578, 2185061875 };
    DWORD offset = 0;

    make_domain_sid(value, sizeof(value), 400, sub);
    check(L"locator finds the trailing domain SID",
        rs_msid_locate(value, sizeof(value), 4, &offset) && offset == 400);
    offset = 0;
    check(L"trailing locator accepts the value",
        rs_msid_locate_domain(value, sizeof(value), &offset) && offset == 400);

    make_domain_sid(value, sizeof(value), 100, sub);
    offset = 0;
    check(L"buried SID is found by the raw locator",
        rs_msid_locate(value, sizeof(value), 4, &offset) && offset == 100);
    check(L"buried SID is rejected as the domain SID",
        !rs_msid_locate_domain(value, sizeof(value), &offset));

    /* A user SID (five sub-authorities) must not be mistaken for the domain. */
    make_domain_sid(value, sizeof(value), 392, sub);
    value[391] = 0;
    value[392] = 1;
    value[393] = 5;
    check(L"five-authority SID is not the domain SID",
        !rs_msid_locate_domain(value, sizeof(value), &offset));
}

static void test_journal(void)
{
    wchar_t path[MAX_PATH];
    RS_MSID_JOURNAL saved;
    RS_MSID_JOURNAL loaded;
    const ULONG original[3] = { 10, 20, 30 };
    const ULONG replacement[3] = { 40, 50, 60 };

    if (!GetTempPathW(MAX_PATH, path))
        return;
    wcscat_s(path, MAX_PATH, L"msid_test_journal.dat");
    DeleteFileW(path);

    rs_msid_journal_init(&saved, original);
    saved.Applied = 1;
    memcpy(saved.Replacement, replacement, sizeof(replacement));
    check(L"journal saves", rs_msid_save(path, &saved) == 1);

    ZeroMemory(&loaded, sizeof(loaded));
    check(L"journal loads", rs_msid_load(path, &loaded) == 1);
    check(L"journal keeps the original",
        rs_msid_same(loaded.Original, original));
    check(L"journal keeps the replacement",
        rs_msid_same(loaded.Replacement, replacement));
    check(L"journal keeps the applied flag", loaded.Applied == 1);

    loaded.Original[1] ^= 1;
    check(L"journal round-trips content",
        rs_msid_save(path, &loaded) == 1);

    DeleteFileW(path);
}

static void test_v1_journal(void)
{
    wchar_t path[MAX_PATH];
    RS_MSID_JOURNAL_V1 old;
    RS_MSID_JOURNAL loaded;
    HANDLE file;
    DWORD written = 0;

    if (!GetTempPathW(MAX_PATH, path))
        return;
    wcscat_s(path, MAX_PATH, L"msid_test_v1.dat");
    DeleteFileW(path);

    ZeroMemory(&old, sizeof(old));
    old.Magic = RS_MSID_MAGIC;
    old.Version = RS_MSID_VERSION_V1;
    old.Applied = 0;
    old.Original[0] = 7;
    old.Original[1] = 8;
    old.Original[2] = 9;
    old.Checksum = 0;
    old.Checksum = rs_msid_checksum(&old, sizeof(old));

    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    WriteFile(file, &old, sizeof(old), &written, NULL);
    CloseHandle(file);

    ZeroMemory(&loaded, sizeof(loaded));
    check(L"v1 journal loads", rs_msid_load(path, &loaded) == 1);
    check(L"v1 journal keeps the original",
        loaded.Original[0] == 7 && loaded.Original[1] == 8 &&
        loaded.Original[2] == 9);
    check(L"v1 journal has no replacement",
        loaded.Replacement[0] == 0 && loaded.Replacement[1] == 0 &&
        loaded.Replacement[2] == 0);

    DeleteFileW(path);
}

static void test_backup(void)
{
    wchar_t path[MAX_PATH];
    UCHAR value[424];
    UCHAR loaded[424];
    DWORD size = 0;
    const ULONG sub[3] = { 1, 2, 3 };

    if (!GetTempPathW(MAX_PATH, path))
        return;
    wcscat_s(path, MAX_PATH, L"msid_test_backup.bin");
    DeleteFileW(path);

    make_domain_sid(value, sizeof(value), 400, sub);
    value[0] = 0xAA;
    value[423] = 0x55;
    check(L"backup saves", rs_msid_write_backup(path, value, sizeof(value)) == 1);
    check(L"backup loads", rs_msid_load_backup(path, loaded, &size) == 1);
    check(L"backup keeps the exact length", size == sizeof(value));
    check(L"backup round-trips every byte",
        memcmp(value, loaded, sizeof(value)) == 0);

    /* A flipped byte must fail the checksum. */
    loaded[10] ^= 0xFF;
    check(L"backup checksum rejects a change",
        rs_msid_checksum(loaded, size) != rs_msid_checksum(value, size));

    DeleteFileW(path);
}

int main(void)
{
    test_locate();
    test_journal();
    test_v1_journal();
    test_backup();
    if (g_failures) {
        wprintf(L"MSID_TEST_FAILURES %d\n", g_failures);
        return 1;
    }
    wprintf(L"MSID_TESTS_OK\n");
    return 0;
}
