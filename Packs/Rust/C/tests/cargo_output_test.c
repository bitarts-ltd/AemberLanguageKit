/**
    @file cargo_output_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for cargo_output.c, the parser of rustc's and Cargo's
    output.
    @details
    The cases of the Swift pack's CargoOutputParserTests, against the same
    output captured from real builds: cargo's JSON messages, cargo test's
    results with panics, and rustc's human-readable output, whose messages
    the loader reads and whose places and summaries the parser takes. The
    parser's operations are applied to records here as the loader applies
    them (BuildRecords), and the lines it leaves are kept, as the Swift
    tests' parseOutput does. A few cases more cover the older one-line
    panic and the block a panic starts.
*/

#define _POSIX_C_SOURCE 200809L

#include "cargo_output.h"
#include "test_support.h"

// MARK: - Records

#define MAX_RECORDS 64

/// @brief A diagnostic as recorded.
typedef struct diagnostic {
    char *path;
    int64_t line;
    int64_t column;
    char *severity;
    char *message;
    char *notes[8];
    size_t note_count;
} diagnostic_t;

/// @brief A test's result as recorded.
typedef struct test_result {
    char *name;
    char *outcome;
    char *path;
    int64_t line;
    int64_t column;
    char *message;
} test_result_t;

/// @brief What a run found, and the lines no parser took.
typedef struct parsed {
    diagnostic_t diagnostics[MAX_RECORDS];
    size_t diagnostic_count;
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

/// @brief Whether two strings are equal, NULLs too.
static bool equal_or_null(const char *a, const char *b) {
    return (a == NULL && b == NULL) || same(a, b);
}

/// @brief Applies one operation, as BuildRecords does.
static void apply(parsed_t *parsed, const aember_json_t *record) {
    const char *op = aember_json_get_string(record, "op");
    if (same(op, "add")) {
        const aember_json_t *given = aember_json_get(record, "diagnostic");
        const char *path = aember_json_get_string(given, "path");
        int64_t line = aember_json_integer(aember_json_get(given, "line"), 0);
        int64_t column = aember_json_integer(aember_json_get(given, "column"), 0);
        const char *severity = aember_json_get_string(given, "severity");
        const char *message = aember_json_get_string(given, "message");
        for (size_t i = 0; i < parsed->diagnostic_count; i++) {
            diagnostic_t *other = &parsed->diagnostics[i];
            if (equal_or_null(other->path, path) && other->line == line && other->column == column && same(other->severity, severity) && same(other->message, message)) {
                return;
            }
        }
        if (parsed->diagnostic_count == MAX_RECORDS) {
            return;
        }
        diagnostic_t *diagnostic = &parsed->diagnostics[parsed->diagnostic_count++];
        memset(diagnostic, 0, sizeof(*diagnostic));
        diagnostic->path = path != NULL ? strdup(path) : NULL;
        diagnostic->line = line;
        diagnostic->column = column;
        diagnostic->severity = strdup(severity != NULL ? severity : "");
        diagnostic->message = strdup(message != NULL ? message : "");
        const aember_json_t *notes = aember_json_get(given, "notes");
        for (size_t i = 0; i < aember_json_count(notes) && diagnostic->note_count < 8; i++) {
            diagnostic->notes[diagnostic->note_count++] = copy_string(aember_json_get(aember_json_at(notes, i), "message"));
        }
    } else if (same(op, "placeLast")) {
        if (parsed->diagnostic_count > 0 && parsed->diagnostics[parsed->diagnostic_count - 1].path == NULL) {
            diagnostic_t *last = &parsed->diagnostics[parsed->diagnostic_count - 1];
            last->path = copy_string(aember_json_get(record, "path"));
            last->line = aember_json_integer(aember_json_get(record, "line"), 0);
            last->column = aember_json_integer(aember_json_get(record, "column"), 0);
        }
    } else if (same(op, "test")) {
        const aember_json_t *result = aember_json_get(record, "result");
        const char *name = aember_json_get_string(result, "name");
        const char *outcome = aember_json_get_string(result, "outcome");
        const char *message = aember_json_get_string(result, "message");
        test_result_t *test = NULL;
        for (size_t i = 0; i < parsed->test_count && test == NULL; i++) {
            if (same(parsed->tests[i].name, name)) {
                test = &parsed->tests[i];
            }
        }
        if (test == NULL) {
            if (parsed->test_count == MAX_RECORDS) {
                return;
            }
            test = &parsed->tests[parsed->test_count++];
            memset(test, 0, sizeof(*test));
            test->name = strdup(name != NULL ? name : "");
            test->outcome = strdup(outcome != NULL ? outcome : "");
            test->path = copy_string(aember_json_get(result, "path"));
            test->line = aember_json_integer(aember_json_get(result, "line"), 0);
            test->column = aember_json_integer(aember_json_get(result, "column"), 0);
            test->message = message != NULL ? strdup(message) : NULL;
            return;
        }
        // A failure stays a failure when a summary line follows
        if (!(same(test->outcome, "failed") && same(outcome, "passed"))) {
            free(test->outcome);
            test->outcome = strdup(outcome != NULL ? outcome : "");
        }
        if (test->path == NULL) {
            test->path = copy_string(aember_json_get(result, "path"));
            test->line = aember_json_integer(aember_json_get(result, "line"), 0);
            test->column = aember_json_integer(aember_json_get(result, "column"), 0);
        }
        if (message != NULL && message[0] != '\0') {
            if (test->message == NULL) {
                test->message = strdup(message);
            } else {
                size_t length = strlen(test->message) + strlen(message) + 2;
                char *joined = malloc(length);
                snprintf(joined, length, "%s\n%s", test->message, message);
                free(test->message);
                test->message = joined;
            }
        }
    }
}

/// @brief Feeds each line of text to a parser, as Swift's parseOutput.
static void parse_output(const char *text, parsed_t *parsed) {
    memset(parsed, 0, sizeof(*parsed));
    cargo_output_parser_t *parser = cargo_output_create();
    const char *start = text;
    for (;;) {
        const char *newline = strchr(start, '\n');
        size_t length = newline != NULL ? (size_t)(newline - start) : strlen(start);
        aember_json_writer_t writer;
        aember_json_writer_init(&writer);
        aember_json_begin_array(&writer);
        bool taken = cargo_output_read(parser, start, length, &writer);
        aember_json_end_array(&writer);
        aember_json_t *records = written(&writer);
        CHECK(records != NULL);
        if (taken) {
            for (size_t i = 0; i < aember_json_count(records); i++) {
                apply(parsed, aember_json_at(records, i));
            }
        } else {
            CHECK(aember_json_count(records) == 0);
            if (parsed->unread_count < MAX_RECORDS) {
                parsed->unread[parsed->unread_count++] = strndup(start, length);
            }
        }
        aember_json_free(records);
        if (newline == NULL) {
            break;
        }
        start = newline + 1;
    }
    cargo_output_destroy(parser);
}

/// @brief Frees what a run found.
static void parsed_free(parsed_t *parsed) {
    for (size_t i = 0; i < parsed->diagnostic_count; i++) {
        diagnostic_t *diagnostic = &parsed->diagnostics[i];
        free(diagnostic->path);
        free(diagnostic->severity);
        free(diagnostic->message);
        for (size_t j = 0; j < diagnostic->note_count; j++) {
            free(diagnostic->notes[j]);
        }
    }
    for (size_t i = 0; i < parsed->test_count; i++) {
        free(parsed->tests[i].name);
        free(parsed->tests[i].outcome);
        free(parsed->tests[i].path);
        free(parsed->tests[i].message);
    }
    for (size_t i = 0; i < parsed->unread_count; i++) {
        free(parsed->unread[i]);
    }
}

/// @brief How many diagnostics have a severity.
static size_t count_severity(const parsed_t *parsed, const char *severity) {
    size_t count = 0;
    for (size_t i = 0; i < parsed->diagnostic_count; i++) {
        count += same(parsed->diagnostics[i].severity, severity);
    }
    return count;
}

// MARK: - Tests

/// @brief cargo's JSON messages give diagnostics with places and
/// notes.
static void cargo_json_messages_with_notes(void) {
    char *text = read_fixture("cargo-json.txt", NULL);
    parsed_t parsed;
    parse_output(text, &parsed);
    CHECK(count_severity(&parsed, "error") == 1);
    CHECK(count_severity(&parsed, "warning") == 1);
    CHECK(parsed.diagnostic_count > 0);
    if (parsed.diagnostic_count > 0) {
        const diagnostic_t *error = &parsed.diagnostics[0];
        CHECK(same(error->path, "src/main.rs"));
        CHECK(error->line == 4 && error->column == 18);
        CHECK(error->note_count == 1 && same(error->notes[0], "expected `i32`, found `&str`"));
    }
    parsed_free(&parsed);
    free(text);
}

/// @brief cargo test's results, and a panic's place and message.
static void cargo_test_results_and_panics(void) {
    char *text = read_fixture("cargo-test.txt", NULL);
    parsed_t parsed;
    parse_output(text, &parsed);
    CHECK(parsed.test_count == 3);
    if (parsed.test_count == 3) {
        CHECK(same(parsed.tests[0].name, "tests::adds") && same(parsed.tests[1].name, "tests::subtracts") && same(parsed.tests[2].name, "tests::slow"));
        CHECK(same(parsed.tests[0].outcome, "passed") && same(parsed.tests[1].outcome, "failed") && same(parsed.tests[2].outcome, "skipped"));
        const test_result_t *failed = &parsed.tests[1];
        CHECK(same(failed->path, "src/lib.rs"));
        CHECK(failed->line == 20 && failed->column == 9);
        CHECK(same(failed->message, "assertion `left == right` failed"));
    }
    parsed_free(&parsed);
    free(text);
}

/// @brief rustc's places and summaries are taken; its
/// messages are left for the loader.
static void rustc_places_and_summaries_are_taken(void) {
    char *text = read_fixture("rustc-human.txt", NULL);
    parsed_t parsed;
    parse_output(text, &parsed);
    // The messages are left for the loader; their places and the
    // summaries are the parser's
    bool message_left = false;
    bool place_left = false;
    bool summary_left = false;
    for (size_t i = 0; i < parsed.unread_count; i++) {
        message_left = message_left || strncmp(parsed.unread[i], "error[E0425]", strlen("error[E0425]")) == 0;
        place_left = place_left || strstr(parsed.unread[i], "-->") != NULL;
        summary_left = summary_left || strstr(parsed.unread[i], "aborting due to") != NULL || strstr(parsed.unread[i], "could not compile") != NULL;
    }
    CHECK(message_left);
    CHECK(!place_left);
    CHECK(!summary_left);
    parsed_free(&parsed);
    free(text);
}

/// @brief Other tools' lines are left.
static void other_lines_are_left(void) {
    parsed_t parsed;
    parse_output("/p/a.c:1:2: warning: unused\nTest Case '-[M.S testA]' passed (0.001 seconds).", &parsed);
    CHECK(parsed.unread_count == 2);
    parsed_free(&parsed);
}

/// @brief The older one-line panic, and the block a panic starts.
static void older_panics_and_blocks(void) {
    parsed_t parsed;
    parse_output("thread 'tests::old' panicked at 'left: 1, right: 2', src/lib.rs:5:3\n", &parsed);
    CHECK(parsed.test_count == 1);
    if (parsed.test_count == 1) {
        CHECK(same(parsed.tests[0].outcome, "failed"));
        CHECK(same(parsed.tests[0].message, "left: 1, right: 2"));
        CHECK(same(parsed.tests[0].path, "src/lib.rs") && parsed.tests[0].line == 5 && parsed.tests[0].column == 3);
    }
    parsed_free(&parsed);

    cargo_output_parser_t *parser = cargo_output_create();
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    const char *line = "thread 'a' panicked at src/a.rs:1:2:";
    CHECK(cargo_output_read(parser, line, strlen(line), &writer));
    CHECK(cargo_output_reading_block(parser));
    // A note isn't the message, and is left
    line = "note: run with `RUST_BACKTRACE=1`";
    CHECK(!cargo_output_read(parser, line, strlen(line), &writer));
    CHECK(!cargo_output_reading_block(parser));
    aember_json_end_array(&writer);
    aember_json_t *records = written(&writer);
    CHECK(aember_json_count(records) == 1);
    aember_json_free(records);
    cargo_output_destroy(parser);

    CHECK(cargo_output_is_summary("error: could not compile `x`"));
    CHECK(!cargo_output_is_summary("mismatched types"));
}

/// @brief Runs the tests; the first argument is the Fixtures folder.
int main(int argc, char **argv) {
    use_arguments(argc, argv);
    cargo_json_messages_with_notes();
    cargo_test_results_and_panics();
    rustc_places_and_summaries_are_taken();
    other_lines_are_left();
    older_panics_and_blocks();
    return finish("cargo_output_test");
}
