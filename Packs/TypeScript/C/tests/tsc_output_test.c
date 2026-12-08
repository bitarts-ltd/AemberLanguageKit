/**
    @file tsc_output_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for tsc_output.c: tsc's diagnostics and its version.
    @details
    The cases of the Swift pack's TSCOutputParserTests and
    TypeScriptPackTests' typeScriptMajorVersion, plus lines the pattern
    must leave.
*/

#include "test_support.h"
#include "tsc_output.h"

/// @brief Reads a line as text.
static bool read_text(const char *line, tsc_diagnostic_t *diagnostic) {
    return tsc_read_line(line, strlen(line), diagnostic);
}

/// @brief Whether a stretch of text is a string.
static bool stretch_is(const char *start, size_t length, const char *expected) {
    return strlen(expected) == length && memcmp(start, expected, length) == 0;
}

/// @brief tsc.txt's two diagnostics, and its lines all taken.
static void test_tsc_diagnostics(void) {
    char *text = read_fixture("tsc.txt", NULL);
    tsc_diagnostic_t found[4];
    size_t count = 0;
    size_t unread = 0;
    char *cursor = text;
    while (*cursor != '\0') {
        char *end = strchr(cursor, '\n');
        size_t length = end != NULL ? (size_t)(end - cursor) : strlen(cursor);
        if (length > 0) {
            if (count < 4 && tsc_read_line(cursor, length, &found[count])) {
                count++;
            } else {
                unread++;
            }
        }
        cursor += length + (end != NULL ? 1 : 0);
    }
    CHECK(count == 2);
    CHECK(unread == 0);
    CHECK(stretch_is(found[0].path, found[0].path_length, "src/app.ts"));
    CHECK(stretch_is(found[1].path, found[1].path_length, "src/util/x.ts"));
    CHECK(found[0].line == 3);
    CHECK(found[0].column == 7);
    CHECK(!found[0].warning);
    CHECK(found[0].message_length > 8 && memcmp(found[0].message, "TS2322: ", 8) == 0);
    free(text);
}

/// @brief A compiler's line isn't tsc's.
static void test_compiler_lines_are_left(void) {
    tsc_diagnostic_t diagnostic;
    CHECK(!read_text("/p/a.c:1:2: error: x", &diagnostic));
}

/// @brief What the pattern takes and leaves.
static void test_pattern(void) {
    tsc_diagnostic_t diagnostic;
    CHECK(read_text("a b.ts(1,2): warning TS6133: 'x' is declared but never used.", &diagnostic));
    CHECK(diagnostic.warning);
    CHECK(stretch_is(diagnostic.path, diagnostic.path_length, "a b.ts"));
    CHECK(stretch_is(diagnostic.message, diagnostic.message_length, "TS6133: 'x' is declared but never used."));
    // An empty message after the code is still one
    CHECK(read_text("a.ts(1,2): error TS1: ", &diagnostic));
    // A path starting with a space, and lines short of the pattern
    CHECK(!read_text(" a.ts(1,2): error TS1: x", &diagnostic));
    CHECK(!read_text("(1,2): error TS1: x", &diagnostic));
    CHECK(!read_text("a.ts(1): error TS1: x", &diagnostic));
    CHECK(!read_text("a.ts(1,2): note TS1: x", &diagnostic));
    CHECK(!read_text("a.ts(1,2): error 1: x", &diagnostic));
    CHECK(!read_text("a.ts(1,2): error TS: x", &diagnostic));
    CHECK(!read_text("a.ts(1,2): error TS1:x", &diagnostic));
    CHECK(!read_text("a(b).ts(1,2): error TS1: x", &diagnostic));
    // A line too large for a number has none
    CHECK(read_text("a.ts(99999999999999999999,2): error TS1: x", &diagnostic));
    CHECK(diagnostic.line == -1);
    CHECK(diagnostic.column == 2);
}

/// @brief The record a diagnostic makes.
static void test_record(void) {
    tsc_diagnostic_t diagnostic;
    CHECK(read_text("src/app.ts(3,7): error TS2322: Bad.", &diagnostic));
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    tsc_write_record(&writer, &diagnostic);
    aember_json_end_array(&writer);
    aember_json_t *records = written(&writer);
    const aember_json_t *record = aember_json_at(records, 0);
    const aember_json_t *added = aember_json_get(record, "diagnostic");
    CHECK(same(aember_json_get_string(record, "op"), "add"));
    CHECK(same(aember_json_get_string(added, "path"), "src/app.ts"));
    CHECK(aember_json_integer(aember_json_get(added, "line"), 0) == 3);
    CHECK(aember_json_integer(aember_json_get(added, "column"), 0) == 7);
    CHECK(same(aember_json_get_string(added, "severity"), "error"));
    CHECK(same(aember_json_get_string(added, "message"), "TS2322: Bad."));
    aember_json_free(records);
}

/// @brief The major version from `tsc --version`.
static void test_major_version(void) {
    CHECK(typescript_major_version("Version 7.0.2") == 7);
    CHECK(typescript_major_version("Version 10.1.0\n") == 10);
    CHECK(typescript_major_version("  Version 5.9.3  ") == 5);
    CHECK(typescript_major_version("Version 7") == -1);
    CHECK(typescript_major_version("tsc 7.0.0") == -1);
    CHECK(typescript_major_version("") == -1);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_tsc_diagnostics();
    test_compiler_lines_are_left();
    test_pattern();
    test_record();
    test_major_version();
    return finish("tsc_output_test");
}
