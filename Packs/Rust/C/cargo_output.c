/**
    @file cargo_output.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Reads rustc's and Cargo's console output.
    @details
    The port of ../Sources/CargoOutputParser.swift. It takes:
    - cargo's `--message-format=json` lines: compiler messages, their
      primary span giving the place and their children the notes; other
      JSON lines are taken and dropped.
    - rustc's ` --> path:line:column` line, the place of the diagnostic
      above it (the loader reads `error[E0308]: message` itself, as a
      diagnostic without a place).
    - `cargo test`'s `test name ... ok|FAILED|ignored`, and a panic's
      `thread 'name' panicked at path:line:column:` with its message on
      the next line (or the older one-line form).
    - rustc's and Cargo's summaries ("could not compile", "aborting due
      to"), which repeat the errors and are dropped.

    The Swift parser's regular expressions are matched by hand here; each
    matcher says which expression it is.
*/

#include "cargo_output.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/// @brief A piece of a line: where it starts and how long it is.
typedef struct span {
    const char *start;
    size_t length;
} span_t;

/// @brief Whether a byte is whitespace, as \s matches in a line.
static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\v' || c == '\f' || c == '\r' || c == '\n';
}

/// @brief Whether a byte is a word character, as \w matches.
static bool is_word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || ((unsigned char)c >= 0x80);
}

/// @brief Whether a byte is a decimal digit.
static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

/// @brief Whether text holds a string, within a length.
static bool contains(const char *text, size_t length, const char *needle) {
    size_t needle_length = strlen(needle);
    for (size_t i = 0; i + needle_length <= length; i++) {
        if (memcmp(text + i, needle, needle_length) == 0) {
            return true;
        }
    }
    return false;
}

/// @brief Whether text at a position starts with a string, within its end.
static bool starts(const char *at, const char *end, const char *prefix) {
    size_t length = strlen(prefix);
    return (size_t)(end - at) >= length && memcmp(at, prefix, length) == 0;
}

/// @brief Reads a run of digits as an integer.
/// @param digits The digits
/// @return The value, or 0 when too large
static int64_t to_integer(span_t digits) {
    int64_t value = 0;
    for (size_t i = 0; i < digits.length; i++) {
        if (value > (INT64_MAX - 9) / 10) {
            return 0;
        }
        value = value * 10 + (digits.start[i] - '0');
    }
    return value;
}

/// @brief Matches `(\S[^:]*):(\d+):(\d+)` at a position, followed by a
/// suffix and the end of the line.
/// @param at Where the path starts
/// @param end The line's end
/// @param suffix What must follow the column ("" or ":")
/// @param path Set to the path
/// @param line Set to the line's digits
/// @param column Set to the column's digits
/// @return Whether it matched
static bool match_place(const char *at, const char *end, const char *suffix, span_t *path, span_t *line, span_t *column) {
    if (at >= end || is_space(*at)) {
        return false;
    }
    const char *cursor = at + 1;
    while (cursor < end && *cursor != ':') {
        cursor++;
    }
    if (cursor >= end) {
        return false;
    }
    *path = (span_t){at, (size_t)(cursor - at)};
    cursor++;
    const char *digits = cursor;
    while (cursor < end && is_digit(*cursor)) {
        cursor++;
    }
    if (cursor == digits || cursor >= end || *cursor != ':') {
        return false;
    }
    *line = (span_t){digits, (size_t)(cursor - digits)};
    cursor++;
    digits = cursor;
    while (cursor < end && is_digit(*cursor)) {
        cursor++;
    }
    if (cursor == digits) {
        return false;
    }
    *column = (span_t){digits, (size_t)(cursor - digits)};
    size_t suffix_length = strlen(suffix);
    return (size_t)(end - cursor) == suffix_length && memcmp(cursor, suffix, suffix_length) == 0;
}

/// @brief Matches `^\s*--> (\S[^:]*):(\d+):(\d+)$`.
static bool match_place_line(const char *line, const char *end, span_t *path, span_t *row, span_t *column) {
    const char *cursor = line;
    while (cursor < end && is_space(*cursor)) {
        cursor++;
    }
    if (!starts(cursor, end, "--> ")) {
        return false;
    }
    return match_place(cursor + 4, end, "", path, row, column);
}

/// @brief Matches `(?:fatal error|error|warning)(?:\[\w+\])?: .*(?:could
/// not compile|aborting due to)` at a position.
static bool match_summary_body(const char *at, const char *end) {
    const char *cursor = at;
    if (starts(cursor, end, "fatal error")) {
        cursor += strlen("fatal error");
    } else if (starts(cursor, end, "error")) {
        cursor += strlen("error");
    } else if (starts(cursor, end, "warning")) {
        cursor += strlen("warning");
    } else {
        return false;
    }
    // The bracketed code is optional: try with it, then without
    const char *after_code = NULL;
    if (cursor < end && *cursor == '[') {
        const char *word = cursor + 1;
        while (word < end && is_word(*word)) {
            word++;
        }
        if (word > cursor + 1 && word < end && *word == ']') {
            after_code = word + 1;
        }
    }
    const char *candidates[] = {after_code, cursor};
    for (size_t i = 0; i < 2; i++) {
        const char *rest = candidates[i];
        if (rest != NULL && starts(rest, end, ": ")) {
            rest += 2;
            if (contains(rest, (size_t)(end - rest), "could not compile") || contains(rest, (size_t)(end - rest), "aborting due to")) {
                return true;
            }
        }
    }
    return false;
}

/// @brief Matches `^(?:[\w.+-]+: )?(?:fatal error|error|warning)
/// (?:\[\w+\])?: .*(?:could not compile|aborting due to)`.
static bool match_summary(const char *line, const char *end) {
    const char *cursor = line;
    while (cursor < end && (is_word(*cursor) || *cursor == '.' || *cursor == '+' || *cursor == '-')) {
        cursor++;
    }
    if (cursor > line && starts(cursor, end, ": ") && match_summary_body(cursor + 2, end)) {
        return true;
    }
    return match_summary_body(line, end);
}

/// @brief Whether text holds `generated \d+ warnings?`.
static bool has_generated_warnings(const char *text) {
    for (const char *at = strstr(text, "generated "); at != NULL; at = strstr(at + 1, "generated ")) {
        const char *cursor = at + strlen("generated ");
        const char *digits = cursor;
        while (is_digit(*cursor)) {
            cursor++;
        }
        if (cursor > digits && strncmp(cursor, " warning", strlen(" warning")) == 0) {
            return true;
        }
    }
    return false;
}

bool cargo_output_is_summary(const char *message) {
    return strstr(message, "could not compile") != NULL || strstr(message, "aborting due to") != NULL;
}

/// @brief Writes a key and a span's text.
static void field_span(aember_json_writer_t *writer, const char *key, span_t span) {
    aember_json_key(writer, key);
    aember_json_string_bytes(writer, span.start, span.length);
}

/// @brief Writes a key and an integer, when the value is a whole number.
static void field_json_integer(aember_json_writer_t *writer, const char *key, const aember_json_t *value) {
    if (aember_json_type(value) != AEMBER_JSON_NUMBER) {
        return;
    }
    int64_t number = aember_json_integer(value, INT64_MIN);
    if (number != INT64_MIN) {
        aember_json_field_integer(writer, key, number);
    }
}

/// @brief A message's primary span, else its first.
/// @param message A compiler message or one of its children
/// @return The span, or NULL without spans
static const aember_json_t *primary_span(const aember_json_t *message) {
    const aember_json_t *spans = aember_json_get(message, "spans");
    if (aember_json_type(spans) != AEMBER_JSON_ARRAY) {
        return NULL;
    }
    for (size_t i = 0; i < aember_json_count(spans); i++) {
        const aember_json_t *span = aember_json_at(spans, i);
        if (aember_json_type(aember_json_get(span, "is_primary")) == AEMBER_JSON_BOOL && aember_json_bool(aember_json_get(span, "is_primary"), false)) {
            return span;
        }
    }
    return aember_json_at(spans, 0);
}

/// @brief Writes a span's place: its file, line and column.
static void write_span_place(aember_json_writer_t *writer, const aember_json_t *span) {
    aember_json_field_string(writer, "path", aember_json_get_string(span, "file_name"));
    field_json_integer(writer, "line", aember_json_get(span, "line_start"));
    field_json_integer(writer, "column", aember_json_get(span, "column_start"));
}

/// @brief Parses a cargo `--message-format=json` line into a diagnostic.
/// @param line The JSON line
/// @param length Its length
/// @param records The open records array
static void parse_message(const char *line, size_t length, aember_json_writer_t *records) {
    aember_json_t *object = aember_json_parse(line, length);
    const aember_json_t *message = aember_json_get(object, "message");
    const char *reason = aember_json_get_string(object, "reason");
    const char *text = aember_json_get_string(message, "message");
    const char *level = aember_json_get_string(message, "level");
    if (aember_json_type(object) != AEMBER_JSON_OBJECT || reason == NULL || strcmp(reason, "compiler-message") != 0 || aember_json_type(message) != AEMBER_JSON_OBJECT || text == NULL || level == NULL) {
        aember_json_free(object);
        return;
    }
    const char *severity = NULL;
    if (strcmp(level, "error") == 0 || strcmp(level, "error: internal compiler error") == 0) {
        severity = "error";
    } else if (strcmp(level, "warning") == 0) {
        severity = "warning";
    }
    if (severity == NULL || cargo_output_is_summary(text) || has_generated_warnings(text)) {
        aember_json_free(object);
        return;
    }
    aember_json_begin_object(records);
    aember_json_field_string(records, "op", "add");
    aember_json_key(records, "diagnostic");
    aember_json_begin_object(records);
    write_span_place(records, primary_span(message));
    aember_json_field_string(records, "severity", severity);
    aember_json_field_string(records, "message", text);
    aember_json_key(records, "notes");
    aember_json_begin_array(records);
    const aember_json_t *children = aember_json_get(message, "children");
    for (size_t i = 0; aember_json_type(children) == AEMBER_JSON_ARRAY && i < aember_json_count(children); i++) {
        const aember_json_t *child = aember_json_at(children, i);
        const char *child_text = aember_json_get_string(child, "message");
        if (aember_json_type(child) != AEMBER_JSON_OBJECT || child_text == NULL) {
            continue;
        }
        aember_json_begin_object(records);
        write_span_place(records, primary_span(child));
        aember_json_field_string(records, "message", child_text);
        aember_json_end_object(records);
    }
    aember_json_end_array(records);
    aember_json_end_object(records);
    aember_json_end_object(records);
    aember_json_free(object);
}

/// @brief Writes a test's result.
/// @param records The open records array
/// @param name The test's name
/// @param outcome "passed", "failed" or "skipped"
/// @param path Its file, or a span of no length
/// @param line Its line's digits, or none
/// @param column Its column's digits, or none
/// @param message Its message, or none
static void write_test(aember_json_writer_t *records, span_t name, const char *outcome, span_t path, span_t line, span_t column, span_t message) {
    aember_json_begin_object(records);
    aember_json_field_string(records, "op", "test");
    aember_json_key(records, "result");
    aember_json_begin_object(records);
    field_span(records, "name", name);
    if (path.start != NULL) {
        field_span(records, "path", path);
    }
    if (line.start != NULL) {
        aember_json_field_integer(records, "line", to_integer(line));
    }
    if (column.start != NULL) {
        aember_json_field_integer(records, "column", to_integer(column));
    }
    aember_json_field_string(records, "outcome", outcome);
    if (message.start != NULL) {
        field_span(records, "message", message);
    }
    aember_json_end_object(records);
    aember_json_end_object(records);
}

/// @brief Matches `^thread '([^']+)' panicked at ` and gives the name and
/// where the rest starts.
static bool match_thread(const char *line, const char *end, span_t *name, const char **rest) {
    if (!starts(line, end, "thread '")) {
        return false;
    }
    const char *start = line + strlen("thread '");
    const char *cursor = start;
    while (cursor < end && *cursor != '\'') {
        cursor++;
    }
    if (cursor == start || cursor >= end || !starts(cursor, end, "' panicked at ")) {
        return false;
    }
    *name = (span_t){start, (size_t)(cursor - start)};
    *rest = cursor + strlen("' panicked at ");
    return true;
}

/// @brief Parses `cargo test`'s result and panic lines.
/// @param parser The parser
/// @param line The line
/// @param end Its end
/// @param records The open records array
/// @return Whether the line was one
static bool parse_test(cargo_output_parser_t *parser, const char *line, const char *end, aember_json_writer_t *records) {
    static const span_t none = {NULL, 0};
    // ^test (\S+) \.\.\. (ok|FAILED|ignored)
    if (starts(line, end, "test ")) {
        const char *start = line + 5;
        const char *cursor = start;
        while (cursor < end && !is_space(*cursor)) {
            cursor++;
        }
        if (cursor > start && starts(cursor, end, " ... ")) {
            const char *word = cursor + 5;
            const char *outcome = NULL;
            if (starts(word, end, "ok")) {
                outcome = "passed";
            } else if (starts(word, end, "FAILED")) {
                outcome = "failed";
            } else if (starts(word, end, "ignored")) {
                outcome = "skipped";
            }
            if (outcome != NULL) {
                write_test(records, (span_t){start, (size_t)(cursor - start)}, outcome, none, none, none, none);
                return true;
            }
        }
    }
    span_t name;
    const char *rest = NULL;
    if (!match_thread(line, end, &name, &rest)) {
        return false;
    }
    // ^thread '([^']+)' panicked at (\S[^:]*):(\d+):(\d+):$
    span_t path, row, column;
    if (match_place(rest, end, ":", &path, &row, &column)) {
        write_test(records, name, "failed", path, row, column, none);
        char *test = malloc(name.length + 1);
        if (test != NULL) {
            memcpy(test, name.start, name.length);
            test[name.length] = '\0';
        }
        free(parser->panicked_test);
        parser->panicked_test = test;
        return true;
    }
    // ^thread '([^']+)' panicked at '(.*)', (\S[^:]*):(\d+):(\d+)$: the
    // message runs to the last "', " the place can follow
    if (rest < end && *rest == '\'') {
        const char *message = rest + 1;
        for (const char *at = end; at > message;) {
            at--;
            if (starts(at, end, "', ") && match_place(at + 3, end, "", &path, &row, &column)) {
                write_test(records, name, "failed", path, row, column, (span_t){message, (size_t)(at - message)});
                return true;
            }
        }
    }
    return false;
}

cargo_output_parser_t *cargo_output_create(void) {
    return calloc(1, sizeof(cargo_output_parser_t));
}

void cargo_output_destroy(cargo_output_parser_t *parser) {
    if (parser != NULL) {
        free(parser->panicked_test);
        free(parser);
    }
}

bool cargo_output_reading_block(const cargo_output_parser_t *parser) {
    return parser->panicked_test != NULL;
}

bool cargo_output_read(cargo_output_parser_t *parser, const char *line, size_t length, aember_json_writer_t *records) {
    const char *end = line + length;
    if (parser->panicked_test != NULL) {
        char *test = parser->panicked_test;
        parser->panicked_test = NULL;
        const char *start = line;
        const char *stop = end;
        while (start < stop && (*start == ' ' || *start == '\t')) {
            start++;
        }
        while (stop > start && (stop[-1] == ' ' || stop[-1] == '\t')) {
            stop--;
        }
        if (stop > start && !starts(start, stop, "note:")) {
            static const span_t none = {NULL, 0};
            write_test(records, (span_t){test, strlen(test)}, "failed", none, none, none, (span_t){start, (size_t)(stop - start)});
            free(test);
            return true;
        }
        free(test);
    }
    if (starts(line, end, "{\"reason\":")) {
        parse_message(line, length, records);
        return true;
    }
    if (parse_test(parser, line, end, records)) {
        return true;
    }
    span_t path, row, column;
    if (match_place_line(line, end, &path, &row, &column)) {
        aember_json_begin_object(records);
        aember_json_field_string(records, "op", "placeLast");
        field_span(records, "path", path);
        int64_t number = to_integer(row);
        aember_json_field_integer(records, "line", number != 0 ? number : 1);
        aember_json_field_integer(records, "column", to_integer(column));
        aember_json_end_object(records);
        return true;
    }
    // A summary of the errors above it
    return match_summary(line, end);
}
