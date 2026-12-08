/**
    @file swift_test_output_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for swift_test_output.c, the parser of swift test's
    output.
    @details
    The cases of the Swift pack's SwiftTestOutputParserTests, with the same
    inputs: a real run of XCTest and Swift Testing tests, parameterized and
    skipped tests, an issue's detail block, and compiler lines left to the
    loader. The parser's operations are applied to records here as the
    loader applies them (BuildRecords: a later outcome replaces an earlier
    one unless a failure is followed by a pass, the first place is kept,
    messages are joined), and the lines it leaves are kept, as the Swift
    tests' parseOutput does.
*/

#define _POSIX_C_SOURCE 200809L

#include "swift_test_output.h"
#include "test_support.h"

// MARK: - Records

#define MAX_RECORDS 32

/// @brief A test's result as recorded.
typedef struct test_result {
    char *name;
    char *display_name;
    char *outcome;
    char *path;
    int64_t line;
    int64_t column;
    char *message;
    double duration;
    bool has_duration;
} test_result_t;

/// @brief What a run found, and the lines no parser took.
typedef struct parsed {
    test_result_t tests[MAX_RECORDS];
    size_t test_count;
    char *unread[MAX_RECORDS];
    size_t unread_count;
} parsed_t;

/// @brief A copy of a JSON string, or NULL.
static char *copy_string(const aember_json_t *value) {
    const char *text = aember_json_string(value);
    return text != NULL ? strdup(text) : NULL;
}

/// @brief Appends a line to a message, joined with a line break.
static void append_line(char **message, const char *line) {
    if (*message == NULL) {
        *message = strdup(line);
        return;
    }
    size_t length = strlen(*message) + 1 + strlen(line) + 1;
    char *joined = malloc(length);
    snprintf(joined, length, "%s\n%s", *message, line);
    free(*message);
    *message = joined;
}

/// @brief The recorded test of a name, or NULL.
static test_result_t *test_named(parsed_t *parsed, const char *name) {
    for (size_t i = 0; i < parsed->test_count; i++) {
        if (same(parsed->tests[i].name, name)) {
            return &parsed->tests[i];
        }
    }
    return NULL;
}

/// @brief Applies one operation, as BuildRecords does.
static void apply(parsed_t *parsed, const aember_json_t *record) {
    const char *op = aember_json_get_string(record, "op");
    if (same(op, "appendToMessage")) {
        test_result_t *test = test_named(parsed, aember_json_get_string(record, "test"));
        if (test != NULL) {
            append_line(&test->message, aember_json_get_string(record, "line"));
        }
        return;
    }
    CHECK(same(op, "test"));
    const aember_json_t *result = aember_json_get(record, "result");
    const char *name = aember_json_get_string(result, "name");
    const char *outcome = aember_json_get_string(result, "outcome");
    const char *message = aember_json_get_string(result, "message");
    const aember_json_t *duration = aember_json_get(result, "duration");
    test_result_t *test = test_named(parsed, name);
    if (test == NULL) {
        if (parsed->test_count == MAX_RECORDS) {
            return;
        }
        test = &parsed->tests[parsed->test_count++];
        memset(test, 0, sizeof(*test));
        test->name = strdup(name != NULL ? name : "");
        test->display_name = copy_string(aember_json_get(result, "displayName"));
        test->outcome = strdup(outcome != NULL ? outcome : "");
        test->path = copy_string(aember_json_get(result, "path"));
        test->line = aember_json_integer(aember_json_get(result, "line"), 0);
        test->column = aember_json_integer(aember_json_get(result, "column"), 0);
        test->message = message != NULL ? strdup(message) : NULL;
        test->has_duration = duration != NULL;
        test->duration = aember_json_number(duration, 0);
        return;
    }
    // A failure stays a failure when a summary line follows
    if (!(same(test->outcome, "failed") && same(outcome, "passed"))) {
        free(test->outcome);
        test->outcome = strdup(outcome != NULL ? outcome : "");
    }
    if (test->display_name == NULL) {
        test->display_name = copy_string(aember_json_get(result, "displayName"));
    }
    if (test->path == NULL) {
        test->path = copy_string(aember_json_get(result, "path"));
        test->line = aember_json_integer(aember_json_get(result, "line"), 0);
        test->column = aember_json_integer(aember_json_get(result, "column"), 0);
    }
    if (message != NULL && message[0] != '\0') {
        append_line(&test->message, message);
    }
    if (duration != NULL) {
        test->has_duration = true;
        test->duration = aember_json_number(duration, 0);
    }
}

/// @brief Gives a line to the parser, applying what it writes.
/// @return Whether the parser took it
static bool consume(swift_test_parser_t *parser, parsed_t *parsed, const char *line, size_t length) {
    aember_json_writer_t *writer = malloc(sizeof(*writer));
    aember_json_writer_init(writer);
    aember_json_begin_array(writer);
    bool taken = swift_test_parser_read(parser, line, length, writer);
    aember_json_end_array(writer);
    aember_json_t *records = written(writer);
    free(writer);
    CHECK(records != NULL);
    for (size_t i = 0; i < aember_json_count(records); i++) {
        apply(parsed, aember_json_at(records, i));
    }
    aember_json_free(records);
    return taken;
}

/// @brief Parses output as parseOutput does: line by line, keeping the
/// lines the parser leaves.
static void parse_output(const char *text, parsed_t *parsed) {
    memset(parsed, 0, sizeof(*parsed));
    swift_test_parser_t parser;
    swift_test_parser_init(&parser);
    const char *start = text;
    while (true) {
        const char *end = strchr(start, '\n');
        size_t length = end != NULL ? (size_t)(end - start) : strlen(start);
        if (!consume(&parser, parsed, start, length) && parsed->unread_count < MAX_RECORDS) {
            char *line = malloc(length + 1);
            memcpy(line, start, length);
            line[length] = '\0';
            parsed->unread[parsed->unread_count++] = line;
        }
        if (end == NULL) {
            break;
        }
        start = end + 1;
    }
    swift_test_parser_finish(&parser);
    swift_test_parser_free(&parser);
}

/// @brief Frees what a run found.
static void parsed_free(parsed_t *parsed) {
    for (size_t i = 0; i < parsed->test_count; i++) {
        test_result_t *test = &parsed->tests[i];
        free(test->name);
        free(test->display_name);
        free(test->outcome);
        free(test->path);
        free(test->message);
    }
    for (size_t i = 0; i < parsed->unread_count; i++) {
        free(parsed->unread[i]);
    }
}

/// @brief How many tests have an outcome.
static size_t count_outcome(const parsed_t *parsed, const char *outcome) {
    size_t count = 0;
    for (size_t i = 0; i < parsed->test_count; i++) {
        count += same(parsed->tests[i].outcome, outcome) ? 1 : 0;
    }
    return count;
}

/// @brief Whether a line was left unread.
static bool left_unread(const parsed_t *parsed, const char *line) {
    for (size_t i = 0; i < parsed->unread_count; i++) {
        if (same(parsed->unread[i], line)) {
            return true;
        }
    }
    return false;
}

// MARK: - Tests

/// @brief A real run: XCTest and Swift Testing results, places, messages
/// and durations; build lines are the loader's.
static void test_swift_test_results(void) {
    char *text = read_fixture("swift-test.txt", NULL);
    parsed_t parsed;
    parse_output(text, &parsed);
    free(text);
    CHECK(count_outcome(&parsed, "passed") == 2);
    CHECK(count_outcome(&parsed, "failed") == 3);

    test_result_t *xctest = test_named(&parsed, "TinyTests.LegacyTests/testFails");
    CHECK(xctest != NULL);
    if (xctest != NULL) {
        CHECK(same(xctest->outcome, "failed"));
        CHECK(same(xctest->path, "/Users/dev/Tiny/Tests/TinyTests/TinyTests.swift"));
        CHECK(xctest->line == 21);
        CHECK(xctest->message != NULL && strncmp(xctest->message, "XCTAssertEqual failed", 21) == 0);
        CHECK(xctest->has_duration && xctest->duration == 0.04);
    }

    test_result_t *named = test_named(&parsed, "Subtraction works");
    CHECK(named != NULL);
    if (named != NULL) {
        CHECK(same(named->display_name, "Subtraction works"));
        CHECK(named->line == 15 && named->column == 9);
        CHECK(same(named->message, "Expectation failed: add(2, -1) == 2\nadd(2, -1) == 2 → false\nadd(2, -1) → 1"));
    }
    for (size_t i = 0; i < parsed.test_count; i++) {
        CHECK(strncmp(parsed.tests[i].name, "run with", 8) != 0);
    }
    // Build lines are Aember's
    CHECK(left_unread(&parsed, "Build complete! (0.70 sec)"));
    parsed_free(&parsed);
}

/// @brief Parameterized, skipped and plain-symbol lines.
static void test_parameterized_skipped_and_plain_symbols(void) {
    parsed_t parsed;
    parse_output("✔ Test parses(input:) with 3 test cases passed after 0.002 seconds.\n➜ Test later() skipped: \"Not yet\"\n✘ Test broken() recorded an issue: Something went wrong\n✘ Test broken() failed after 0.010 seconds with 1 issue.", &parsed);
    CHECK(parsed.test_count == 3);
    if (parsed.test_count == 3) {
        CHECK(same(parsed.tests[0].name, "parses(input:)"));
        CHECK(same(parsed.tests[1].name, "later()"));
        CHECK(same(parsed.tests[2].name, "broken()"));
        CHECK(same(parsed.tests[0].outcome, "passed"));
        CHECK(same(parsed.tests[1].outcome, "skipped"));
        CHECK(same(parsed.tests[2].outcome, "failed"));
        CHECK(same(parsed.tests[1].message, "Not yet"));
        CHECK(same(parsed.tests[2].message, "Something went wrong"));
    }
    parsed_free(&parsed);
}

/// @brief An issue's details follow it as a block, which a compiler line
/// ends.
static void test_issue_details_follow_as_a_block(void) {
    parsed_t parsed;
    memset(&parsed, 0, sizeof(parsed));
    swift_test_parser_t parser;
    swift_test_parser_init(&parser);
    const char *issue = "✘ Test a() recorded an issue at A.swift:1:2: Bad";
    CHECK(consume(&parser, &parsed, issue, strlen(issue)));
    CHECK(swift_test_parser_reading_block(&parser));
    const char *detail = "↳ detail";
    CHECK(consume(&parser, &parsed, detail, strlen(detail)));
    const char *compiler = "/p/a.c:1:2: warning: x";
    CHECK(!consume(&parser, &parsed, compiler, strlen(compiler)));
    CHECK(!swift_test_parser_reading_block(&parser));
    CHECK(parsed.test_count >= 1 && same(parsed.tests[0].message, "Bad\ndetail"));
    swift_test_parser_finish(&parser);
    swift_test_parser_free(&parser);
    parsed_free(&parsed);
}

/// @brief Compiler lines are left, but stray XCTest failures are taken.
static void test_compiler_lines_left_stray_xctest_failures_taken(void) {
    parsed_t parsed;
    parse_output("/p/a.swift:1:2: error: x\n/p/b.swift:3:4: error: -[M.S t] : ", &parsed);
    CHECK(parsed.unread_count == 1 && same(parsed.unread[0], "/p/a.swift:1:2: error: x"));
    parsed_free(&parsed);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_swift_test_results();
    test_parameterized_skipped_and_plain_symbols();
    test_issue_details_follow_as_a_block();
    test_compiler_lines_left_stray_xctest_failures_taken();
    return finish("swift_test_output_test");
}
