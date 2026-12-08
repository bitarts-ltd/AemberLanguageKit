/**
    @file xcresult_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for xcresult.c, the reader of xcresulttool's JSON.
    @details
    The cases of the Swift pack's XcodeResultBundleReaderTests that need no
    host, with the same fixtures: a build's diagnostics (errors, then
    warnings, places 1-based), a test run's cases with their names,
    display names, messages, places and durations, JSON that isn't a
    report, and a source URL's place. Reading a bundle through
    xcresulttool is in swift_pack_test.c.
*/

#define _POSIX_C_SOURCE 200809L

#include "xcresult.h"
#include "test_support.h"

/// @brief Build results: errors then warnings, places 1-based.
static void test_xcode_build_results(void) {
    aember_json_t *results = fixture_json("xcresult-build.json");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    CHECK(xcresult_write_diagnostics(results, &writer));
    aember_json_t *diagnostics = written(&writer);
    CHECK(aember_json_count(diagnostics) == 3);
    CHECK(fields_are(diagnostics, "severity", (const char *[]){"error", "warning", "warning", NULL}));
    const aember_json_t *first = aember_json_at(diagnostics, 0);
    const aember_json_t *second = aember_json_at(diagnostics, 1);
    const aember_json_t *third = aember_json_at(diagnostics, 2);
    CHECK(same(aember_json_get_string(first, "path"), "/Users/dev/Tiny/Sources/Tiny/Broken.swift"));
    CHECK(aember_json_integer(aember_json_get(first, "line"), 0) == 3);
    CHECK(aember_json_integer(aember_json_get(first, "column"), 0) == 12);
    CHECK(aember_json_integer(aember_json_get(second, "line"), 0) == 2 && aember_json_integer(aember_json_get(second, "column"), 0) == 9);
    CHECK(aember_json_get_string(third, "path") == NULL);
    CHECK(same(aember_json_get_string(third, "message"), "A warning without a place"));
    aember_json_free(diagnostics);
    aember_json_free(results);
}

/// @brief Test results: every case, named Target/identifier, with
/// display names, failure messages, places and durations.
static void test_xcode_test_results(void) {
    aember_json_t *results = fixture_json("xcresult-tests.json");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    CHECK(xcresult_write_tests(results, &writer));
    aember_json_t *tests = written(&writer);
    CHECK(fields_are(tests, "name", (const char *[]){"TinyTests/addsNumbers()", "TinyTests/failsOnPurpose()", "TinyTests/LegacyTests/testFails()", "TinyTests/LegacyTests/testPasses()", "TinyTests/Arithmetic/subtracts()", NULL}));
    CHECK(fields_are(tests, "outcome", (const char *[]){"passed", "failed", "failed", "passed", "failed", NULL}));
    CHECK(fields_are(tests, "displayName", (const char *[]){"(null)", "(null)", "(null)", "(null)", "Subtraction works", NULL}));
    CHECK(aember_json_integer(aember_json_get(aember_json_at(tests, 1), "line"), 0) == 10);
    CHECK(same(aember_json_get_string(aember_json_at(tests, 1), "message"), "Expectation failed: add(1, 2) == 4\nadd(1, 2) → 3"));
    CHECK(same(aember_json_get_string(aember_json_at(tests, 2), "path"), "/Users/dev/Tiny/Tests/TinyTests/TinyTests.swift"));
    CHECK(aember_json_number(aember_json_get(aember_json_at(tests, 2), "duration"), 0) == 0.356);
    aember_json_free(tests);
    aember_json_free(results);
}

/// @brief Input that isn't a report reads as nothing.
static void test_not_reports(void) {
    aember_json_t *object = json("{}");
    aember_json_t *array = json("[1]");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    CHECK(!xcresult_write_diagnostics(object, &writer));
    CHECK(!xcresult_write_tests(array, &writer));
    size_t length = 0;
    const char *text = aember_json_writer_text(&writer, &length);
    CHECK(text == NULL || length == 0);
    aember_json_writer_free(&writer);
    aember_json_free(object);
    aember_json_free(array);
}

/// @brief A source URL's fragment gives 0-based places.
static void test_source_url_place(void) {
    xcresult_place_t place;
    CHECK(xcresult_place("file:///a/My%20File.swift#StartingColumnNumber=0&StartingLineNumber=9", &place));
    CHECK(same(place.path, "/a/My File.swift"));
    CHECK(place.has_line && place.line == 10);
    CHECK(place.has_column && place.column == 1);
    xcresult_place_free(&place);
    CHECK(!xcresult_place("https://x", &place));
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_xcode_build_results();
    test_xcode_test_results();
    test_not_reports();
    test_source_url_place();
    return finish("xcresult_test");
}
