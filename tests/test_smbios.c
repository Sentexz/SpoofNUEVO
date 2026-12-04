/* Offline synthetic tests for shared/smbios_format.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../shared/smbios_format.h"

#define TEST_TABLE_CAP 1024

typedef struct _TEST_TABLE {
    unsigned char bytes[TEST_TABLE_CAP];
    size_t size;
    size_t serial_offsets[4];
} TEST_TABLE;

static int test_failures = 0;

#define CHECK(condition)                                                      \
    do {                                                                      \
        if (!(condition)) {                                                   \
            printf("    FAIL line %d: %s\n", __LINE__, #condition);         \
            ++test_failures;                                                  \
            return;                                                           \
        }                                                                     \
    } while (0)

typedef void (*TEST_ROUTINE)(void);

static void run_test(const char *name, TEST_ROUTINE routine)
{
    int before = test_failures;

    printf("[TEST] %s\n", name);
    routine();
    if (test_failures == before)
        printf("[ OK ] %s\n", name);
    else
        printf("[FAIL] %s\n", name);
}

static const char *test_serial(int type)
{
    switch (type) {
    case 1:
        return "SYS0001";
    case 2:
        return "BRD0001";
    case 3:
        return "CHS0001";
    default:
        return "";
    }
}

static const char *test_replacement(int type)
{
    switch (type) {
    case 1:
        return "SYS0002";
    case 2:
        return "BRD0002";
    case 3:
        return "CHS0002";
    default:
        return "";
    }
}

static void test_append(TEST_TABLE *table, const void *bytes, size_t size)
{
    if (size > TEST_TABLE_CAP - table->size) {
        printf("    synthetic table overflow\n");
        exit(2);
    }
    memcpy(table->bytes + table->size, bytes, size);
    table->size += size;
}

static void test_add_structure(TEST_TABLE *table, int type,
    const char *serial)
{
    unsigned char formatted[8];
    unsigned char zero = 0;
    size_t formatted_size = serial != NULL ? 8 : 4;

    memset(formatted, 0, sizeof(formatted));
    formatted[0] = (unsigned char)type;
    formatted[1] = (unsigned char)formatted_size;
    formatted[2] = (unsigned char)type;
    if (serial != NULL)
        formatted[7] = 1;

    test_append(table, formatted, formatted_size);
    if (serial != NULL) {
        table->serial_offsets[type] = table->size;
        test_append(table, serial, strlen(serial));
        test_append(table, &zero, 1);
    } else {
        test_append(table, &zero, 1);
    }
    test_append(table, &zero, 1);
}

static void test_build_full_table(TEST_TABLE *table)
{
    memset(table, 0, sizeof(*table));
    test_add_structure(table, 0, NULL);
    test_add_structure(table, 1, test_serial(1));
    test_add_structure(table, 2, test_serial(2));
    test_add_structure(table, 3, test_serial(3));
    test_add_structure(table, 127, NULL);
}

static unsigned int test_sum(const unsigned char *bytes, size_t size)
{
    unsigned int sum = 0;
    size_t index;

    for (index = 0; index < size; ++index)
        sum = (sum + bytes[index]) & 0xFFU;
    return sum;
}

static void test_set_checksum(unsigned char *bytes, size_t checksum_offset,
    size_t start, size_t size)
{
    bytes[checksum_offset] = 0;
    bytes[checksum_offset] = (unsigned char)(0U -
        test_sum(bytes + start, size));
}

static void test_build_entry2(unsigned char *entry, size_t table_size)
{
    memset(entry, 0, 0x20);
    memcpy(entry, "_SM_", 4);
    memcpy(entry + 0x10, "_DMI_", 5);
    entry[0x05] = 0x1F;
    entry[0x06] = 2;
    entry[0x07] = 8;
    entry[0x16] = (unsigned char)(table_size & 0xFFU);
    entry[0x17] = (unsigned char)((table_size >> 8) & 0xFFU);
    entry[0x1C] = 5;
    entry[0x1E] = 0x28;
    test_set_checksum(entry, 0x15, 0x10, 0x0F);
    test_set_checksum(entry, 0x04, 0, 0x1F);
}

static void test_build_entry3(unsigned char *entry, unsigned long table_size)
{
    memset(entry, 0, 0x18);
    memcpy(entry, "_SM3_", 5);
    entry[0x06] = 0x18;
    entry[0x07] = 3;
    entry[0x08] = 7;
    entry[0x0C] = (unsigned char)(table_size & 0xFFUL);
    entry[0x0D] = (unsigned char)((table_size >> 8) & 0xFFUL);
    entry[0x0E] = (unsigned char)((table_size >> 16) & 0xFFUL);
    entry[0x0F] = (unsigned char)((table_size >> 24) & 0xFFUL);
    test_set_checksum(entry, 0x05, 0, 0x18);
}

static void test_table_valid(void)
{
    TEST_TABLE table;
    size_t used = 0;

    test_build_full_table(&table);
    CHECK(rs_smbios_table_validate(table.bytes, table.size, &used) ==
        RS_SMBIOS_VALID);
    CHECK(used == table.size);

    /* Trailing allocation contents are not included in the used byte count. */
    table.bytes[table.size] = 0xA5;
    used = 0;
    CHECK(rs_smbios_table_validate(table.bytes, table.size + 1, &used) ==
        RS_SMBIOS_VALID);
    CHECK(used == table.size);
    CHECK(rs_smbios_table_validate(NULL, 0, &used) == RS_SMBIOS_INVALID);
}

static void test_table_truncation(void)
{
    TEST_TABLE table;
    size_t size;

    test_build_full_table(&table);
    for (size = 0; size < table.size; ++size) {
        size_t used = 123;
        CHECK(rs_smbios_table_validate(table.bytes, size, &used) ==
            RS_SMBIOS_INCOMPLETE);
        CHECK(used == 0);
    }
}

static void test_table_bad_formatted_length(void)
{
    TEST_TABLE table;
    size_t used = 99;

    test_build_full_table(&table);
    table.bytes[table.serial_offsets[1] - 8 + 1] = 3;
    CHECK(rs_smbios_table_validate(table.bytes, table.size, &used) ==
        RS_SMBIOS_INVALID);
    CHECK(used == 0);

    test_build_full_table(&table);
    table.bytes[1] = 0;
    CHECK(rs_smbios_table_validate(table.bytes, table.size, &used) ==
        RS_SMBIOS_INVALID);
}

static void test_table_missing_string_terminator(void)
{
    static const unsigned char no_strings[] = { 0, 4, 0, 0, 0 };
    static const unsigned char unterminated[] = { 0, 4, 0, 0, 'X', 0 };
    static const unsigned char no_nul[] = { 0, 4, 0, 0, 'X' };
    size_t used = 7;

    CHECK(rs_smbios_table_validate(no_strings, sizeof(no_strings), &used) ==
        RS_SMBIOS_INCOMPLETE);
    CHECK(rs_smbios_table_validate(unterminated, sizeof(unterminated),
        &used) == RS_SMBIOS_INCOMPLETE);
    CHECK(rs_smbios_table_validate(no_nul, sizeof(no_nul), &used) ==
        RS_SMBIOS_INCOMPLETE);
    CHECK(used == 0);
}

static void test_table_missing_type127(void)
{
    TEST_TABLE table;
    size_t used = 11;

    memset(&table, 0, sizeof(table));
    test_add_structure(&table, 0, NULL);
    test_add_structure(&table, 1, test_serial(1));
    test_add_structure(&table, 2, test_serial(2));
    test_add_structure(&table, 3, test_serial(3));
    CHECK(rs_smbios_table_validate(table.bytes, table.size, &used) ==
        RS_SMBIOS_INCOMPLETE);
    CHECK(used == 0);
}

static void test_table_required_structure_order(void)
{
    TEST_TABLE table;
    static const unsigned char wrong_first[] = {
        127, 4, 0, 0, 0, 0
    };
    size_t used = 0;

    CHECK(rs_smbios_table_validate(wrong_first, sizeof(wrong_first), &used) ==
        RS_SMBIOS_INVALID);

    /* Type 0 followed by type 127 is the minimum complete two-structure table. */
    memset(&table, 0, sizeof(table));
    test_add_structure(&table, 0, NULL);
    test_add_structure(&table, 127, NULL);
    CHECK(rs_smbios_table_validate(table.bytes, table.size, &used) ==
        RS_SMBIOS_VALID);
    CHECK(used == table.size);
}

static void test_entry2_valid(void)
{
    unsigned char entry[0x20];
    size_t offset = 0;
    size_t size = 0;

    test_build_entry2(entry, 0x234);
    CHECK(test_sum(entry, 0x1F) == 0);
    CHECK(test_sum(entry + 0x10, 0x0F) == 0);
    CHECK(rs_smbios_entry_validate(entry, sizeof(entry), &offset, &size) ==
        RS_SMBIOS_VALID);
    CHECK(offset == 0x20);
    CHECK(size == 0x234);
}

static void test_entry3_valid_and_size_cap(void)
{
    unsigned char entry[0x18];
    size_t offset = 0;
    size_t size = 0;

    test_build_entry3(entry, 0x345);
    CHECK(test_sum(entry, sizeof(entry)) == 0);
    CHECK(rs_smbios_entry_validate(entry, sizeof(entry), &offset, &size) ==
        RS_SMBIOS_VALID);
    CHECK(offset == 0x18);
    CHECK(size == 0x345);

    test_build_entry3(entry, 0x00020000UL);
    CHECK(rs_smbios_entry_validate(entry, sizeof(entry), &offset, &size) ==
        RS_SMBIOS_VALID);
    CHECK(offset == 0x18);
    CHECK(size == 65536);
}

static void test_entry_truncation(void)
{
    unsigned char entry2[0x20];
    unsigned char entry3[0x18];
    size_t size;

    test_build_entry2(entry2, 0x100);
    test_build_entry3(entry3, 0x100);
    for (size = 0; size < sizeof(entry2); ++size) {
        CHECK(rs_smbios_entry_validate(entry2, size, NULL, NULL) ==
            RS_SMBIOS_INCOMPLETE);
    }
    for (size = 0; size < sizeof(entry3); ++size) {
        CHECK(rs_smbios_entry_validate(entry3, size, NULL, NULL) ==
            RS_SMBIOS_INCOMPLETE);
    }
    CHECK(rs_smbios_entry_validate(NULL, 0, NULL, NULL) ==
        RS_SMBIOS_INVALID);
}

static void test_entry_bad_lengths_and_checksums(void)
{
    unsigned char entry2[0x20];
    unsigned char entry3[0x18];
    unsigned char unrelated[0x20];

    memset(unrelated, 0, sizeof(unrelated));
    CHECK(rs_smbios_entry_validate(unrelated, sizeof(unrelated), NULL, NULL) ==
        RS_SMBIOS_INVALID);

    test_build_entry2(entry2, 0x100);
    entry2[0x04] ^= 1;
    CHECK(rs_smbios_entry_validate(entry2, sizeof(entry2), NULL, NULL) ==
        RS_SMBIOS_INVALID);

    /* Keep the overall checksum valid to isolate the intermediate check. */
    test_build_entry2(entry2, 0x100);
    entry2[0x15] ^= 1;
    test_set_checksum(entry2, 0x04, 0, 0x1F);
    CHECK(test_sum(entry2, 0x1F) == 0);
    CHECK(rs_smbios_entry_validate(entry2, sizeof(entry2), NULL, NULL) ==
        RS_SMBIOS_INVALID);

    test_build_entry2(entry2, 0x100);
    entry2[0x05] = 0x1E;
    test_set_checksum(entry2, 0x04, 0, 0x1E);
    CHECK(rs_smbios_entry_validate(entry2, sizeof(entry2), NULL, NULL) ==
        RS_SMBIOS_INVALID);

    test_build_entry3(entry3, 0x100);
    entry3[0x05] ^= 1;
    CHECK(rs_smbios_entry_validate(entry3, sizeof(entry3), NULL, NULL) ==
        RS_SMBIOS_INVALID);

    test_build_entry3(entry3, 0x100);
    entry3[0x06] = 0x17;
    test_set_checksum(entry3, 0x05, 0, 0x17);
    CHECK(rs_smbios_entry_validate(entry3, sizeof(entry3), NULL, NULL) ==
        RS_SMBIOS_INVALID);
}

static void test_entry2_optional_dmi_area(void)
{
    unsigned char entry[0x20];
    size_t offset = 0;
    size_t size = 0;

    test_build_entry2(entry, 0x180);
    memset(entry + 0x10, 0, 6);
    test_set_checksum(entry, 0x04, 0, 0x1F);
    CHECK(rs_smbios_entry_validate(entry, sizeof(entry), &offset, &size) ==
        RS_SMBIOS_VALID);
    CHECK(offset == 0x20 && size == 0x180);

    entry[0x04] = 0xA5;
    rs_smbios_entry_fix_checksums(entry, sizeof(entry));
    CHECK(test_sum(entry, sizeof(entry) - 1) == 0);
    CHECK(entry[0x10] == 0 && entry[0x15] == 0);
    CHECK(rs_smbios_entry_validate(entry, sizeof(entry), NULL, NULL) ==
        RS_SMBIOS_VALID);
}

static void test_get_serial_each_type(void)
{
    TEST_TABLE table;
    char output[64];
    int type;

    test_build_full_table(&table);
    for (type = 1; type <= 3; ++type) {
        memset(output, 'X', sizeof(output));
        CHECK(rs_smbios_get_serial(table.bytes, table.size, type, output,
            sizeof(output)) == 1);
        CHECK(strcmp(output, test_serial(type)) == 0);
    }
}

static void test_get_serial_absent_empty_and_bad_args(void)
{
    TEST_TABLE table;
    char output[32];

    memset(&table, 0, sizeof(table));
    test_add_structure(&table, 0, NULL);
    test_add_structure(&table, 1, test_serial(1));
    test_add_structure(&table, 2, test_serial(2));
    test_add_structure(&table, 127, NULL);
    CHECK(rs_smbios_get_serial(table.bytes, table.size, 3, output,
        sizeof(output)) == 0);
    CHECK(output[0] == '\0');

    memset(&table, 0, sizeof(table));
    test_add_structure(&table, 0, NULL);
    test_add_structure(&table, 3, "");
    test_add_structure(&table, 127, NULL);
    CHECK(rs_smbios_get_serial(table.bytes, table.size, 3, output,
        sizeof(output)) == 0);

    test_build_full_table(&table);
    CHECK(rs_smbios_get_serial(table.bytes, table.size, 1, output, 7) == -1);
    CHECK(rs_smbios_get_serial(table.bytes, table.size, 4, output,
        sizeof(output)) == -1);
    CHECK(rs_smbios_get_serial(table.bytes, table.size, 1, NULL,
        sizeof(output)) == -1);
    CHECK(rs_smbios_get_serial(table.bytes, table.size, 1, output, 0) == -1);
    CHECK(rs_smbios_get_serial(table.bytes, table.size - 1, 1, output,
        sizeof(output)) == -1);
}

static void test_patch_serial_each_type(void)
{
    TEST_TABLE table;
    unsigned char before[TEST_TABLE_CAP];
    char output[32];
    size_t serial_length;
    size_t offset;
    int type;

    for (type = 1; type <= 3; ++type) {
        test_build_full_table(&table);
        memcpy(before, table.bytes, table.size);
        serial_length = strlen(test_serial(type));
        offset = table.serial_offsets[type];

        CHECK(rs_smbios_patch_serial(table.bytes, table.size, type,
            test_serial(type), test_replacement(type)) == 1);
        CHECK(memcmp(table.bytes, before, offset) == 0);
        CHECK(memcmp(table.bytes + offset, test_replacement(type),
            serial_length) == 0);
        CHECK(memcmp(table.bytes + offset + serial_length,
            before + offset + serial_length,
            table.size - offset - serial_length) == 0);
        CHECK(rs_smbios_table_validate(table.bytes, table.size, NULL) ==
            RS_SMBIOS_VALID);
        CHECK(rs_smbios_get_serial(table.bytes, table.size, type, output,
            sizeof(output)) == 1);
        CHECK(strcmp(output, test_replacement(type)) == 0);
    }
}

static void test_patch_wrong_original(void)
{
    TEST_TABLE table;
    unsigned char before[TEST_TABLE_CAP];

    test_build_full_table(&table);
    memcpy(before, table.bytes, table.size);
    CHECK(rs_smbios_patch_serial(table.bytes, table.size, 1, "SYS9999",
        test_replacement(1)) == 0);
    CHECK(memcmp(table.bytes, before, table.size) == 0);
}

static void test_patch_replacement_length_mismatch(void)
{
    TEST_TABLE table;
    unsigned char before[TEST_TABLE_CAP];

    test_build_full_table(&table);
    memcpy(before, table.bytes, table.size);
    CHECK(rs_smbios_patch_serial(table.bytes, table.size, 1, test_serial(1),
        "SHORT") == -1);
    CHECK(rs_smbios_patch_serial(table.bytes, table.size, 1, test_serial(1),
        "") == -1);
    CHECK(rs_smbios_patch_serial(table.bytes, table.size, 1, "",
        test_replacement(1)) == -1);
    CHECK(memcmp(table.bytes, before, table.size) == 0);
}

static void test_patch_absent_and_malformed(void)
{
    TEST_TABLE table;

    memset(&table, 0, sizeof(table));
    test_add_structure(&table, 0, NULL);
    test_add_structure(&table, 1, test_serial(1));
    test_add_structure(&table, 127, NULL);
    CHECK(rs_smbios_patch_serial(table.bytes, table.size, 3, test_serial(3),
        test_replacement(3)) == 0);

    memset(&table, 0, sizeof(table));
    test_add_structure(&table, 0, NULL);
    test_add_structure(&table, 1, NULL);
    test_add_structure(&table, 127, NULL);
    CHECK(rs_smbios_patch_serial(table.bytes, table.size, 1, test_serial(1),
        test_replacement(1)) == -1);

    test_build_full_table(&table);
    CHECK(rs_smbios_patch_serial(table.bytes, table.size - 1, 1,
        test_serial(1), test_replacement(1)) == -1);
    CHECK(rs_smbios_patch_serial(table.bytes, table.size, 4, test_serial(1),
        test_replacement(1)) == -1);
}

static void test_checksum_fix2_table_length_regression(void)
{
    static const unsigned int lengths[] = { 0x0000, 0x0001, 0x1234, 0xFFFF };
    unsigned char entry[0x20];
    unsigned char before[0x20];
    size_t offset;
    size_t size;
    size_t index;
    unsigned int test_index;

    for (test_index = 0;
         test_index < sizeof(lengths) / sizeof(lengths[0]); ++test_index) {
        unsigned int length = lengths[test_index];

        test_build_entry2(entry, 0x200);
        entry[0x16] = (unsigned char)(length & 0xFFU);
        entry[0x17] = (unsigned char)((length >> 8) & 0xFFU);
        entry[0x04] = 0xA5;
        entry[0x15] = 0x5A;
        memcpy(before, entry, sizeof(entry));

        rs_smbios_entry_fix_checksums(entry, sizeof(entry));
        CHECK(entry[0x16] == before[0x16]);
        CHECK(entry[0x17] == before[0x17]);
        for (index = 0; index < sizeof(entry); ++index) {
            if (index != 0x04 && index != 0x15)
                CHECK(entry[index] == before[index]);
        }
        CHECK(test_sum(entry, 0x1F) == 0);
        CHECK(test_sum(entry + 0x10, 0x0F) == 0);
        CHECK(rs_smbios_entry_validate(entry, sizeof(entry), &offset, &size) ==
            RS_SMBIOS_VALID);
        CHECK(offset == 0x20);
        CHECK(size == length);
    }
}

static void test_checksum_fix3(void)
{
    unsigned char entry[0x18];
    unsigned char before[0x18];
    size_t size;
    size_t index;

    test_build_entry3(entry, 0x00020000UL);
    entry[0x05] = 0xA5;
    memcpy(before, entry, sizeof(entry));
    rs_smbios_entry_fix_checksums(entry, sizeof(entry));

    for (index = 0; index < sizeof(entry); ++index) {
        if (index != 0x05)
            CHECK(entry[index] == before[index]);
    }
    CHECK(test_sum(entry, sizeof(entry)) == 0);
    CHECK(rs_smbios_entry_validate(entry, sizeof(entry), NULL, &size) ==
        RS_SMBIOS_VALID);
    CHECK(size == 65536);
}

static void test_identity_field_and_uuid(void)
{
    TEST_TABLE table;
    unsigned char uuid[16];
    unsigned char replacement[16];
    char value[32];
    size_t offset;
    size_t string_start;
    unsigned char* formatted;
    int index;

    test_build_full_table(&table);
    formatted = table.bytes + table.serial_offsets[1] - 8;
    formatted[5] = 1;
    CHECK(rs_smbios_get_field(table.bytes, table.size, 1, 5,
        value, sizeof(value)) == 1);
    CHECK(strcmp(value, "SYS0001") == 0);
    CHECK(rs_smbios_patch_field(table.bytes, table.size, 1, 5,
        "SYS0001", "SYS0002") == 1);
    CHECK(rs_smbios_get_field(table.bytes, table.size, 1, 5,
        value, sizeof(value)) == 1);
    CHECK(strcmp(value, "SYS0002") == 0);

    test_build_full_table(&table);
    offset = table.serial_offsets[1] - 8;
    string_start = offset + 8;
    memmove(table.bytes + string_start + 16,
        table.bytes + string_start, table.size - string_start);
    table.size += 16;
    memset(table.bytes + offset + 8, 0, 16);
    for (index = 0; index < 16; ++index)
        table.bytes[offset + 8 + index] = (unsigned char)(index + 1);
    table.bytes[offset + 1] = 24;
    CHECK(rs_smbios_get_uuid(table.bytes, table.size, uuid) == 1);
    for (index = 0; index < 16; ++index)
        replacement[index] = (unsigned char)(0xF0 - index);
    CHECK(rs_smbios_patch_uuid(table.bytes, table.size, uuid,
        replacement) == 1);
    CHECK(rs_smbios_get_uuid(table.bytes, table.size, uuid) == 1);
    CHECK(memcmp(uuid, replacement, 16) == 0);
}

int main(void)
{
    run_test("valid SMBIOS table and exact used size", test_table_valid);
    run_test("every truncated table prefix", test_table_truncation);
    run_test("bad formatted lengths", test_table_bad_formatted_length);
    run_test("missing string termination", test_table_missing_string_terminator);
    run_test("missing type 127", test_table_missing_type127);
    run_test("type 0 first and two-structure minimum",
        test_table_required_structure_order);
    run_test("valid SMBIOS 2.x entry and checksums", test_entry2_valid);
    run_test("valid SMBIOS 3.x entry and table-size cap",
        test_entry3_valid_and_size_cap);
    run_test("every truncated entry-point prefix", test_entry_truncation);
    run_test("bad entry lengths and checksums",
        test_entry_bad_lengths_and_checksums);
    run_test("optional SMBIOS 2.x intermediate area",
        test_entry2_optional_dmi_area);
    run_test("extract each type 1/2/3 serial", test_get_serial_each_type);
    run_test("serial extraction absence and bad arguments",
        test_get_serial_absent_empty_and_bad_args);
    run_test("patch each type 1/2/3 serial only",
        test_patch_serial_each_type);
    run_test("wrong original serial does not patch", test_patch_wrong_original);
    run_test("replacement length mismatch",
        test_patch_replacement_length_mismatch);
    run_test("patch absent and malformed tables",
        test_patch_absent_and_malformed);
    run_test("SMBIOS 2.x checksum fix preserves bytes 0x16/0x17",
        test_checksum_fix2_table_length_regression);
    run_test("SMBIOS 3.x checksum fix", test_checksum_fix3);
    run_test("generic identity field and UUID patching",
        test_identity_field_and_uuid);

    if (test_failures != 0) {
        printf("%d test assertion(s) failed\n", test_failures);
        return 1;
    }
    printf("All SMBIOS tests passed\n");
    return 0;
}
