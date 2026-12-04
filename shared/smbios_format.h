#ifndef FELONIOUS_SMBIOS_FORMAT_H
#define FELONIOUS_SMBIOS_FORMAT_H

/*
 * Bounded SMBIOS structure and entry-point helpers.
 *
 * This header deliberately depends only on <stddef.h>.  All routines are
 * static so the same file can be included by user-mode and kernel-mode C
 * translation units without introducing a library or CRT dependency.
 * Callers must still ensure that the supplied buffer really contains size
 * readable (or writable, for patching) bytes.
 */
#include <stddef.h>

enum rs_smbios_status {
    RS_SMBIOS_INVALID = -1,
    RS_SMBIOS_INCOMPLETE = 0,
    RS_SMBIOS_VALID = 1
};

static size_t rs_smbios_local_strlen(const char *text)
{
    size_t length = 0;
    while (text[length] != '\0')
        ++length;
    return length;
}

static int rs_smbios_local_equal(const void *left, const void *right,
    size_t size)
{
    const unsigned char *a = (const unsigned char *)left;
    const unsigned char *b = (const unsigned char *)right;
    size_t index;

    for (index = 0; index < size; ++index) {
        if (a[index] != b[index])
            return 0;
    }
    return 1;
}

static void rs_smbios_local_copy(void *destination, const void *source,
    size_t size)
{
    unsigned char *to = (unsigned char *)destination;
    const unsigned char *from = (const unsigned char *)source;
    size_t index;

    for (index = 0; index < size; ++index)
        to[index] = from[index];
}

static unsigned int rs_smbios_read16(const unsigned char *bytes)
{
    return (unsigned int)bytes[0] |
        ((unsigned int)bytes[1] << 8);
}

static unsigned long rs_smbios_read32(const unsigned char *bytes)
{
    return (unsigned long)bytes[0] |
        ((unsigned long)bytes[1] << 8) |
        ((unsigned long)bytes[2] << 16) |
        ((unsigned long)bytes[3] << 24);
}

static unsigned char rs_smbios_byte_sum(const unsigned char *bytes,
    size_t size)
{
    unsigned int sum = 0;
    size_t index;

    for (index = 0; index < size; ++index)
        sum = (sum + bytes[index]) & 0xFFU;
    return (unsigned char)sum;
}

/*
 * Validate a raw SMBIOS structure table.  A valid prefix for which additional
 * bytes could supply the missing formatted area or string terminator returns
 * RS_SMBIOS_INCOMPLETE.  Bytes following type 127 are not part of the table.
 */
static int rs_smbios_table_validate(const void *table, size_t size,
    size_t *used)
{
    const unsigned char *bytes = (const unsigned char *)table;
    size_t offset = 0;
    size_t structures = 0;

    if (used != NULL)
        *used = 0;
    if (table == NULL)
        return RS_SMBIOS_INVALID;
    if (size == 0)
        return RS_SMBIOS_INCOMPLETE;

    for (;;) {
        unsigned int type;
        size_t formatted_length;
        size_t position;
        size_t next;

        if (offset == size)
            return RS_SMBIOS_INCOMPLETE;

        type = bytes[offset];
        if (offset == 0 && type != 0)
            return RS_SMBIOS_INVALID;
        if (size - offset < 2)
            return RS_SMBIOS_INCOMPLETE;

        formatted_length = bytes[offset + 1];
        if (formatted_length < 4)
            return RS_SMBIOS_INVALID;
        if (formatted_length > size - offset)
            return RS_SMBIOS_INCOMPLETE;

        position = offset + formatted_length;
        for (;;) {
            if (position == size)
                return RS_SMBIOS_INCOMPLETE;
            if (bytes[position] == 0) {
                if (size - position < 2)
                    return RS_SMBIOS_INCOMPLETE;
                if (bytes[position + 1] == 0)
                    break;
            }
            ++position;
        }

        next = position + 2;
        ++structures;
        if (type == 127) {
            if (structures < 2)
                return RS_SMBIOS_INVALID;
            if (used != NULL)
                *used = next;
            return RS_SMBIOS_VALID;
        }
        offset = next;
    }
}

/*
 * Validate a 32-bit (_SM_) or 64-bit (_SM3_) entry point at buffer offset 0.
 * The table is contiguous with the entry-point area used by this project.
 * Output pointers may be NULL; they are cleared before validation.
 */
static int rs_smbios_entry_validate(const void *entry, size_t size,
    size_t *table_offset, size_t *table_size)
{
    const unsigned char *bytes = (const unsigned char *)entry;
    size_t length;
    unsigned long claimed_table_size;

    if (table_offset != NULL)
        *table_offset = 0;
    if (table_size != NULL)
        *table_size = 0;
    if (entry == NULL)
        return RS_SMBIOS_INVALID;

    /* Distinguish a recognizable truncated anchor from unrelated bytes. */
    if (size < 5) {
        if (size <= 4 && rs_smbios_local_equal(bytes, "_SM_", size))
            return RS_SMBIOS_INCOMPLETE;
        if (rs_smbios_local_equal(bytes, "_SM3_", size))
            return RS_SMBIOS_INCOMPLETE;
        return RS_SMBIOS_INVALID;
    }

    if (rs_smbios_local_equal(bytes, "_SM_", 4)) {
        if (size < 6)
            return RS_SMBIOS_INCOMPLETE;
        length = bytes[5];
        if (length != 0x1FU)
            return RS_SMBIOS_INVALID;
        if (size < length)
            return RS_SMBIOS_INCOMPLETE;
        if (rs_smbios_byte_sum(bytes, length) != 0)
            return RS_SMBIOS_INVALID;

        /* The intermediate area is optional, but checksummed when present. */
        if (rs_smbios_local_equal(bytes + 0x10, "_DMI_", 5) &&
            rs_smbios_byte_sum(bytes + 0x10, 0x0F) != 0)
            return RS_SMBIOS_INVALID;

        if (size < 0x20)
            return RS_SMBIOS_INCOMPLETE;
        claimed_table_size = rs_smbios_read16(bytes + 0x16);
        if (claimed_table_size > 65536UL)
            claimed_table_size = 65536UL;
        if (table_offset != NULL)
            *table_offset = 0x20;
        if (table_size != NULL)
            *table_size = (size_t)claimed_table_size;
        return RS_SMBIOS_VALID;
    }

    if (rs_smbios_local_equal(bytes, "_SM3_", 5)) {
        if (size < 7)
            return RS_SMBIOS_INCOMPLETE;
        length = bytes[6];
        if (length != 0x18U)
            return RS_SMBIOS_INVALID;
        if (size < length)
            return RS_SMBIOS_INCOMPLETE;
        if (rs_smbios_byte_sum(bytes, length) != 0)
            return RS_SMBIOS_INVALID;

        claimed_table_size = rs_smbios_read32(bytes + 0x0C);
        if (claimed_table_size > 65536UL)
            claimed_table_size = 65536UL;
        if (table_offset != NULL)
            *table_offset = 0x18;
        if (table_size != NULL)
            *table_size = (size_t)claimed_table_size;
        return RS_SMBIOS_VALID;
    }

    return RS_SMBIOS_INVALID;
}

/* Recompute checksums in place.  No table-length field is ever written. */
static void rs_smbios_entry_fix_checksums(void *entry, size_t size)
{
    unsigned char *bytes = (unsigned char *)entry;
    size_t length;

    if (entry == NULL || size < 6)
        return;

    if (rs_smbios_local_equal(bytes, "_SM_", 4)) {
        length = bytes[5];
        if (length != 0x1FU || size < length)
            return;

        if (rs_smbios_local_equal(bytes + 0x10, "_DMI_", 5)) {
            bytes[0x15] = 0;
            bytes[0x15] = (unsigned char)(0U -
                (unsigned int)rs_smbios_byte_sum(bytes + 0x10, 0x0F));
        }

        /* This must follow the intermediate checksum update. */
        bytes[0x04] = 0;
        bytes[0x04] = (unsigned char)(0U -
            (unsigned int)rs_smbios_byte_sum(bytes, length));
        return;
    }

    if (rs_smbios_local_equal(bytes, "_SM3_", 5)) {
        if (size < 7)
            return;
        length = bytes[6];
        if (length != 0x18U || size < length)
            return;
        bytes[0x05] = 0;
        bytes[0x05] = (unsigned char)(0U -
            (unsigned int)rs_smbios_byte_sum(bytes, length));
    }
}

/*
 * The following two helpers operate only after the complete-table validator
 * has succeeded.  They retain their own bounds checks to avoid relying on
 * alignment or on a particular structure layout.
 */
static int rs_smbios_structure_bounds(const unsigned char *bytes, size_t size,
    size_t offset, size_t *formatted_end, size_t *next)
{
    size_t length;
    size_t position;

    if (offset > size || size - offset < 2)
        return 0;
    length = bytes[offset + 1];
    if (length < 4 || length > size - offset)
        return 0;

    *formatted_end = offset + length;
    position = *formatted_end;
    while (size - position >= 2) {
        if (bytes[position] == 0 && bytes[position + 1] == 0) {
            *next = position + 2;
            return 1;
        }
        ++position;
    }
    return 0;
}

/* Return one-based SMBIOS string number wanted, including an empty string. */
static int rs_smbios_string_at(const unsigned char *strings, size_t size,
    unsigned int wanted, const unsigned char **value, size_t *length)
{
    size_t position = 0;
    unsigned int current = 1;

    if (wanted == 0)
        return 0;

    while (position < size) {
        size_t end = position;

        while (end < size && strings[end] != 0)
            ++end;
        if (end == size)
            return 0;
        if (current == wanted) {
            *value = strings + position;
            *length = end - position;
            return 1;
        }
        position = end + 1;
        ++current;
    }
    return 0;
}

static int rs_smbios_get_serial(const void *table, size_t size,
    int structure_type, char *out, size_t capacity)
{
    const unsigned char *bytes = (const unsigned char *)table;
    size_t used = 0;
    size_t offset = 0;

    if (out != NULL && capacity != 0)
        out[0] = '\0';
    if (table == NULL || out == NULL || capacity == 0 ||
        (structure_type != 1 && structure_type != 2 && structure_type != 3))
        return -1;
    if (rs_smbios_table_validate(table, size, &used) != RS_SMBIOS_VALID)
        return -1;

    while (offset < used) {
        size_t formatted_end;
        size_t next;

        if (!rs_smbios_structure_bounds(bytes, used, offset,
                &formatted_end, &next))
            return -1;

        if (bytes[offset] == (unsigned char)structure_type) {
            const unsigned char *serial;
            size_t serial_length;

            /* Byte 7 is the one-based serial string number for types 1-3. */
            if (bytes[offset + 1] <= 7)
                return -1;
            if (rs_smbios_string_at(bytes + formatted_end,
                    next - formatted_end, bytes[offset + 7],
                    &serial, &serial_length) && serial_length != 0) {
                if (serial_length >= capacity)
                    return -1;
                rs_smbios_local_copy(out, serial, serial_length);
                out[serial_length] = '\0';
                return 1;
            }
        }
        offset = next;
    }
    return 0;
}

static int rs_smbios_patch_serial(void *table, size_t size,
    int structure_type, const char *expected, const char *replacement)
{
    unsigned char *bytes = (unsigned char *)table;
    size_t expected_length;
    size_t replacement_length;
    size_t used = 0;
    size_t offset = 0;

    if (table == NULL || expected == NULL || replacement == NULL ||
        (structure_type != 1 && structure_type != 2 && structure_type != 3))
        return -1;

    expected_length = rs_smbios_local_strlen(expected);
    replacement_length = rs_smbios_local_strlen(replacement);
    if (expected_length == 0 || expected_length != replacement_length)
        return -1;
    if (rs_smbios_table_validate(table, size, &used) != RS_SMBIOS_VALID)
        return -1;

    while (offset < used) {
        size_t formatted_end;
        size_t next;

        if (!rs_smbios_structure_bounds(bytes, used, offset,
                &formatted_end, &next))
            return -1;

        if (bytes[offset] == (unsigned char)structure_type) {
            const unsigned char *serial;
            size_t serial_length;

            if (bytes[offset + 1] <= 7)
                return -1;
            if (rs_smbios_string_at(bytes + formatted_end,
                    next - formatted_end, bytes[offset + 7],
                    &serial, &serial_length) &&
                serial_length == expected_length &&
                rs_smbios_local_equal(serial, expected, expected_length)) {
                /* The terminator and every non-serial byte remain untouched. */
                rs_smbios_local_copy((void *)serial, replacement,
                    replacement_length);
                return 1;
            }
        }
        offset = next;
    }
    return 0;
}

static int rs_smbios_get_field(const void *table, size_t size,
    int structure_type, size_t field_offset, char *out, size_t capacity)
{
    const unsigned char *bytes = (const unsigned char *)table;
    size_t used = 0;
    size_t offset = 0;

    if (out != NULL && capacity != 0)
        out[0] = '\0';
    if (table == NULL || out == NULL || capacity == 0)
        return -1;
    if (rs_smbios_table_validate(table, size, &used) != RS_SMBIOS_VALID)
        return -1;

    while (offset < used) {
        size_t formatted_end;
        size_t next;
        if (!rs_smbios_structure_bounds(bytes, used, offset,
                &formatted_end, &next))
            return -1;
        if (bytes[offset] == (unsigned char)structure_type) {
            const unsigned char *value;
            size_t value_length;
            if (bytes[offset + 1] <= field_offset)
                return -1;
            if (rs_smbios_string_at(bytes + formatted_end,
                    next - formatted_end, bytes[offset + field_offset],
                    &value, &value_length) && value_length != 0) {
                if (value_length >= capacity)
                    return -1;
                rs_smbios_local_copy(out, value, value_length);
                out[value_length] = '\0';
                return 1;
            }
        }
        offset = next;
    }
    return 0;
}

static int rs_smbios_patch_field(void *table, size_t size,
    int structure_type, size_t field_offset,
    const char *expected, const char *replacement)
{
    unsigned char *bytes = (unsigned char *)table;
    size_t expected_length;
    size_t replacement_length;
    size_t used = 0;
    size_t offset = 0;

    if (table == NULL || expected == NULL || replacement == NULL)
        return -1;
    expected_length = rs_smbios_local_strlen(expected);
    replacement_length = rs_smbios_local_strlen(replacement);
    if (expected_length == 0 || expected_length != replacement_length)
        return -1;
    if (rs_smbios_table_validate(table, size, &used) != RS_SMBIOS_VALID)
        return -1;

    while (offset < used) {
        size_t formatted_end;
        size_t next;
        if (!rs_smbios_structure_bounds(bytes, used, offset,
                &formatted_end, &next))
            return -1;
        if (bytes[offset] == (unsigned char)structure_type) {
            const unsigned char *value;
            size_t value_length;
            if (bytes[offset + 1] <= field_offset)
                return -1;
            if (rs_smbios_string_at(bytes + formatted_end,
                    next - formatted_end, bytes[offset + field_offset],
                    &value, &value_length) &&
                value_length == expected_length &&
                rs_smbios_local_equal(value, expected, expected_length)) {
                rs_smbios_local_copy((void *)value, replacement,
                    replacement_length);
                return 1;
            }
        }
        offset = next;
    }
    return 0;
}

static int rs_smbios_get_field_instance(const void *table, size_t size,
    int structure_type, size_t field_offset, unsigned int wanted,
    char *out, size_t capacity)
{
    const unsigned char *bytes = (const unsigned char *)table;
    size_t used = 0;
    size_t offset = 0;
    unsigned int found = 0;

    if (out != NULL && capacity != 0)
        out[0] = '\0';
    if (table == NULL || out == NULL || capacity == 0)
        return -1;
    if (rs_smbios_table_validate(table, size, &used) != RS_SMBIOS_VALID)
        return -1;
    while (offset < used) {
        size_t formatted_end;
        size_t next;
        if (!rs_smbios_structure_bounds(bytes, used, offset,
                &formatted_end, &next))
            return -1;
        if (bytes[offset] == (unsigned char)structure_type) {
            if (found == wanted) {
                const unsigned char *value;
                size_t value_length;
                if (bytes[offset + 1] <= field_offset)
                    return -1;
                if (rs_smbios_string_at(bytes + formatted_end,
                        next - formatted_end, bytes[offset + field_offset],
                        &value, &value_length) && value_length != 0) {
                    if (value_length >= capacity)
                        return -1;
                    rs_smbios_local_copy(out, value, value_length);
                    out[value_length] = '\0';
                    return 1;
                }
                return 0;
            }
            ++found;
        }
        offset = next;
    }
    return 0;
}

static int rs_smbios_patch_field_instance(void *table, size_t size,
    int structure_type, size_t field_offset, unsigned int wanted,
    const char *expected, const char *replacement)
{
    unsigned char *bytes = (unsigned char *)table;
    size_t expected_length;
    size_t replacement_length;
    size_t used = 0;
    size_t offset = 0;
    unsigned int found = 0;

    if (table == NULL || expected == NULL || replacement == NULL)
        return -1;
    expected_length = rs_smbios_local_strlen(expected);
    replacement_length = rs_smbios_local_strlen(replacement);
    if (expected_length == 0 || expected_length != replacement_length)
        return -1;
    if (rs_smbios_table_validate(table, size, &used) != RS_SMBIOS_VALID)
        return -1;
    while (offset < used) {
        size_t formatted_end;
        size_t next;
        if (!rs_smbios_structure_bounds(bytes, used, offset,
                &formatted_end, &next))
            return -1;
        if (bytes[offset] == (unsigned char)structure_type) {
            if (found == wanted) {
                const unsigned char *value;
                size_t value_length;
                if (bytes[offset + 1] <= field_offset)
                    return -1;
                if (rs_smbios_string_at(bytes + formatted_end,
                        next - formatted_end, bytes[offset + field_offset],
                        &value, &value_length) &&
                    value_length == expected_length &&
                    rs_smbios_local_equal(value, expected,
                        expected_length)) {
                    rs_smbios_local_copy((void *)value, replacement,
                        replacement_length);
                    return 1;
                }
                return 0;
            }
            ++found;
        }
        offset = next;
    }
    return 0;
}

static int rs_smbios_get_uuid(const void *table, size_t size,
    unsigned char uuid[16])
{
    const unsigned char *bytes = (const unsigned char *)table;
    size_t used = 0;
    size_t offset = 0;
    int any = 0;
    int index;

    if (table == NULL || uuid == NULL)
        return -1;
    if (rs_smbios_table_validate(table, size, &used) != RS_SMBIOS_VALID)
        return -1;
    while (offset < used) {
        size_t formatted_end;
        size_t next;
        if (!rs_smbios_structure_bounds(bytes, used, offset,
                &formatted_end, &next))
            return -1;
        if (bytes[offset] == 1 && bytes[offset + 1] >= 24) {
            for (index = 0; index < 16; ++index) {
                uuid[index] = bytes[offset + 8 + index];
                if (uuid[index])
                    any = 1;
            }
            return any ? 1 : 0;
        }
        offset = next;
    }
    return 0;
}

static int rs_smbios_patch_uuid(void *table, size_t size,
    const unsigned char expected[16], const unsigned char replacement[16])
{
    unsigned char *bytes = (unsigned char *)table;
    size_t used = 0;
    size_t offset = 0;

    if (table == NULL || expected == NULL || replacement == NULL)
        return -1;
    if (rs_smbios_table_validate(table, size, &used) != RS_SMBIOS_VALID)
        return -1;
    while (offset < used) {
        size_t formatted_end;
        size_t next;
        if (!rs_smbios_structure_bounds(bytes, used, offset,
                &formatted_end, &next))
            return -1;
        if (bytes[offset] == 1 && bytes[offset + 1] >= 24 &&
            rs_smbios_local_equal(bytes + offset + 8, expected, 16)) {
            rs_smbios_local_copy(bytes + offset + 8, replacement, 16);
            return 1;
        }
        offset = next;
    }
    return 0;
}

#endif /* FELONIOUS_SMBIOS_FORMAT_H */
