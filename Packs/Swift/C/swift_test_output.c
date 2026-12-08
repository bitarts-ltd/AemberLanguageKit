/**
    @file swift_test_output.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Reads XCTest's and Swift Testing's console output.
    @details
    The port of ../Sources/SwiftTestOutputParser.swift; see
    swift_test_output.h. Each of the Swift parser's patterns is a
    matcher here that finds what NSRegularExpression's first match
    would, lazy groups shortest first and optional groups tried taken
    first:

        stray    ^(\S[^:]*):\d+:(?:\d+:)?\s+(?:fatal error|error|warning|note|remark):\s*-\[.*\] :
        summary  ^(?:[\w.+-]+: )?(?:fatal error|error|warning)(?:\[\w+\])?: .*(?:fatalError|Fatal error: could not build)
        failure  ^(\S.*?):(\d+): error: -\[(\S+) (\S+)\] : (.*)$
        result   ^Test Case '(?:-\[)?([^\s\]']+?)[ .]([^\s\]'.]+)\]?' (passed|failed|skipped) \(([\d.]+) seconds\)
        issue    ^Test (?!run with )(.+?) recorded an issue(?: at (\S+?):(\d+):(\d+))?: (.*)$
        ended    ^Test (?!run with )(.+?) (passed|failed) after ([\d.]+) seconds
        skipped  ^Test (?!run with )(.+?) skipped(?:: "?(.*?)"?)?\.?$
*/

#include "swift_test_output.h"
#include "swift_common.h"

#include <stdlib.h>
#include <string.h>

/// The most detail lines kept under an issue
#define MAX_ISSUE_DETAILS 4

/// @brief A piece of a line: where it starts and how long it is; a NULL
/// start is a group that didn't take part.
typedef struct span {
    const char *start;
    size_t length;
} span_t;

/// @brief A test's result, as the record operation's "result" writes it.
typedef struct test_result {
    span_t name;
    span_t display_name;
    span_t path;
    span_t line;
    span_t column;
    const char *outcome;
    span_t message;
    span_t duration;
    /// A name built from two groups ("Suite/test"), when not NULL
    char *joined_name;
} test_result_t;

void swift_test_parser_init(swift_test_parser_t *parser) {
    parser->issue_test = NULL;
    parser->issue_details = 0;
}

void swift_test_parser_free(swift_test_parser_t *parser) {
    free(parser->issue_test);
    parser->issue_test = NULL;
}

bool swift_test_parser_reading_block(const swift_test_parser_t *parser) {
    return parser->issue_test != NULL;
}

void swift_test_parser_finish(swift_test_parser_t *parser) {
    free(parser->issue_test);
    parser->issue_test = NULL;
}

// MARK: - Matching

/// @brief Whether a byte is a word character, as \w matches it: ASCII
/// letters, digits and _, and any byte of a non-ASCII character.
static bool is_word(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c >= 0x80;
}

/// @brief Whether a byte is a digit.
static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

/// @brief How many digits start text.
static size_t digits(const char *text) {
    size_t count = 0;
    while (is_digit(text[count])) {
        count++;
    }
    return count;
}

/// @brief How many digits and dots start text, as [\d.]+ takes them.
static size_t digits_and_dots(const char *text) {
    size_t count = 0;
    while (is_digit(text[count]) || text[count] == '.') {
        count++;
    }
    return count;
}

/// @brief Whether text starts with a prefix.
static bool starts(const char *text, const char *prefix) {
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

/// @brief A span of a line.
static span_t span_of(const char *start, size_t length) {
    span_t span = {start, length};
    return span;
}

/// @brief The rest of the stray pattern after its first colon and line
/// number: \s+(?:fatal error|error|warning|note|remark):\s*-\[.*\] :
static bool stray_rest(const char *text) {
    size_t index = 0;
    while (sw_is_space((unsigned char)text[index])) {
        index++;
    }
    if (index == 0) {
        return false;
    }
    static const char *const keywords[] = {"fatal error", "error", "warning", "note", "remark"};
    for (size_t k = 0; k < sizeof(keywords) / sizeof(keywords[0]); k++) {
        size_t length = strlen(keywords[k]);
        if (strncmp(text + index, keywords[k], length) != 0 || text[index + length] != ':') {
            continue;
        }
        const char *after = text + index + length + 1;
        while (sw_is_space((unsigned char)*after)) {
            after++;
        }
        if (starts(after, "-[") && strstr(after + 2, "] : ") != NULL) {
            return true;
        }
    }
    return false;
}

/// @brief An XCTest failure line the failure pattern didn't read, which
/// looks like a compiler error.
static bool match_stray(const char *line) {
    if (line[0] == '\0' || sw_is_space((unsigned char)line[0])) {
        return false;
    }
    size_t index = 1;
    while (line[index] != '\0' && line[index] != ':') {
        index++;
    }
    if (line[index] != ':') {
        return false;
    }
    index++;
    size_t count = digits(line + index);
    if (count == 0 || line[index + count] != ':') {
        return false;
    }
    index += count + 1;
    // The column, taken when it is there
    size_t column = digits(line + index);
    if (column > 0 && line[index + column] == ':' && stray_rest(line + index + column + 1)) {
        return true;
    }
    return stray_rest(line + index);
}

/// @brief The summary pattern after its optional "tool: " prefix.
static bool summary_rest(const char *text) {
    static const char *const keywords[] = {"fatal error", "error", "warning"};
    for (size_t k = 0; k < sizeof(keywords) / sizeof(keywords[0]); k++) {
        size_t length = strlen(keywords[k]);
        if (strncmp(text, keywords[k], length) != 0) {
            continue;
        }
        const char *after = text + length;
        // With a [code], then without
        const char *candidates[2] = {NULL, after};
        if (after[0] == '[') {
            size_t word = 0;
            while (is_word((unsigned char)after[1 + word])) {
                word++;
            }
            if (word > 0 && after[1 + word] == ']') {
                candidates[0] = after + 2 + word;
            }
        }
        for (int c = 0; c < 2; c++) {
            if (candidates[c] != NULL && starts(candidates[c], ": ") && (strstr(candidates[c] + 2, "fatalError") != NULL || strstr(candidates[c] + 2, "Fatal error: could not build") != NULL)) {
                return true;
            }
        }
    }
    return false;
}

/// @brief swift build's and xcodebuild's summary lines.
static bool match_summary(const char *line) {
    size_t run = 0;
    while (is_word((unsigned char)line[run]) || line[run] == '.' || line[run] == '+' || line[run] == '-') {
        run++;
    }
    if (run > 0 && line[run] == ':' && line[run + 1] == ' ' && summary_rest(line + run + 2)) {
        return true;
    }
    return summary_rest(line);
}

/// @brief XCTest's failure line: path, line, suite, test and message.
static bool match_failure(const char *line, span_t groups[5]) {
    if (line[0] == '\0' || sw_is_space((unsigned char)line[0])) {
        return false;
    }
    for (size_t colon = 1; line[colon] != '\0'; colon++) {
        if (line[colon] != ':') {
            continue;
        }
        const char *cursor = line + colon + 1;
        size_t count = digits(cursor);
        if (count == 0 || !starts(cursor + count, ": error: -[")) {
            continue;
        }
        const char *suite = cursor + count + strlen(": error: -[");
        size_t suite_length = 0;
        while (suite[suite_length] != '\0' && !sw_is_space((unsigned char)suite[suite_length])) {
            suite_length++;
        }
        if (suite_length == 0 || suite[suite_length] != ' ') {
            continue;
        }
        const char *test = suite + suite_length + 1;
        size_t run = 0;
        while (test[run] != '\0' && !sw_is_space((unsigned char)test[run])) {
            run++;
        }
        if (run < 2 || test[run - 1] != ']' || !starts(test + run, " : ")) {
            continue;
        }
        groups[0] = span_of(line, colon);
        groups[1] = span_of(cursor, count);
        groups[2] = span_of(suite, suite_length);
        groups[3] = span_of(test, run - 1);
        groups[4] = span_of(test + run + 3, strlen(test + run + 3));
        return true;
    }
    return false;
}

/// @brief Whether a byte may be in the result pattern's first group.
static bool result_first(char c) {
    return c != '\0' && !sw_is_space((unsigned char)c) && c != ']' && c != '\'';
}

/// @brief The result pattern from where its first group starts.
static bool result_from(const char *start, span_t groups[4]) {
    for (size_t end = 1; result_first(start[end - 1]); end++) {
        if (start[end] != ' ' && start[end] != '.') {
            continue;
        }
        const char *second = start + end + 1;
        size_t length = 0;
        while (result_first(second[length]) && second[length] != '.') {
            length++;
        }
        if (length == 0) {
            continue;
        }
        const char *cursor = second + length;
        if (*cursor == ']') {
            cursor++;
        }
        if (!starts(cursor, "' ")) {
            continue;
        }
        cursor += 2;
        static const char *const outcomes[] = {"passed", "failed", "skipped"};
        for (size_t o = 0; o < 3; o++) {
            size_t outcome_length = strlen(outcomes[o]);
            if (strncmp(cursor, outcomes[o], outcome_length) != 0 || !starts(cursor + outcome_length, " (")) {
                continue;
            }
            const char *seconds = cursor + outcome_length + 2;
            size_t count = digits_and_dots(seconds);
            if (count > 0 && starts(seconds + count, " seconds)")) {
                groups[0] = span_of(start, end);
                groups[1] = span_of(second, length);
                groups[2] = span_of(cursor, outcome_length);
                groups[3] = span_of(seconds, count);
                return true;
            }
        }
    }
    return false;
}

/// @brief XCTest's result line: suite, test, outcome and seconds.
static bool match_result(const char *line, span_t groups[4]) {
    if (!starts(line, "Test Case '")) {
        return false;
    }
    const char *start = line + strlen("Test Case '");
    if (starts(start, "-[") && result_from(start + 2, groups)) {
        return true;
    }
    return result_from(start, groups);
}

/// @brief Where a Swift Testing event's name starts, after "Test " when
/// it isn't "Test run with ".
static const char *test_event_name(const char *event) {
    if (!starts(event, "Test ") || starts(event, "Test run with ")) {
        return NULL;
    }
    return event + strlen("Test ");
}

/// @brief Swift Testing's issue line: name, path, line, column, message.
static bool match_issue(const char *event, span_t groups[5]) {
    const char *name = test_event_name(event);
    if (name == NULL) {
        return false;
    }
    static const char marker[] = " recorded an issue";
    for (size_t end = 1; name[end - 1] != '\0'; end++) {
        if (!starts(name + end, marker)) {
            continue;
        }
        const char *rest = name + end + strlen(marker);
        // With a place, then without
        if (starts(rest, " at ")) {
            const char *path = rest + 4;
            for (size_t length = 1; path[length - 1] != '\0' && !sw_is_space((unsigned char)path[length - 1]); length++) {
                if (path[length] != ':') {
                    continue;
                }
                const char *number = path + length + 1;
                size_t line_digits = digits(number);
                if (line_digits == 0 || number[line_digits] != ':') {
                    continue;
                }
                const char *column = number + line_digits + 1;
                size_t column_digits = digits(column);
                if (column_digits == 0 || !starts(column + column_digits, ": ")) {
                    continue;
                }
                groups[0] = span_of(name, end);
                groups[1] = span_of(path, length);
                groups[2] = span_of(number, line_digits);
                groups[3] = span_of(column, column_digits);
                groups[4] = span_of(column + column_digits + 2, strlen(column + column_digits + 2));
                return true;
            }
        }
        if (starts(rest, ": ")) {
            groups[0] = span_of(name, end);
            groups[1] = span_of(NULL, 0);
            groups[2] = span_of(NULL, 0);
            groups[3] = span_of(NULL, 0);
            groups[4] = span_of(rest + 2, strlen(rest + 2));
            return true;
        }
    }
    return false;
}

/// @brief Swift Testing's end of a test: name, outcome and seconds.
static bool match_ended(const char *event, span_t groups[3]) {
    const char *name = test_event_name(event);
    if (name == NULL) {
        return false;
    }
    for (size_t end = 1; name[end - 1] != '\0'; end++) {
        if (!starts(name + end, " passed after ") && !starts(name + end, " failed after ")) {
            continue;
        }
        const char *seconds = name + end + strlen(" passed after ");
        size_t count = digits_and_dots(seconds);
        if (count > 0 && starts(seconds + count, " seconds")) {
            groups[0] = span_of(name, end);
            groups[1] = span_of(name + end + 1, 6);
            groups[2] = span_of(seconds, count);
            return true;
        }
    }
    return false;
}

/// @brief Swift Testing's skipped test: name, and the reason when given.
static bool match_skipped(const char *event, span_t groups[2]) {
    const char *name = test_event_name(event);
    if (name == NULL) {
        return false;
    }
    for (size_t end = 1; name[end - 1] != '\0'; end++) {
        if (!starts(name + end, " skipped")) {
            continue;
        }
        const char *rest = name + end + strlen(" skipped");
        size_t rest_length = strlen(rest);
        if (starts(rest, ": ")) {
            const char *reason = rest + 2;
            if (*reason == '"') {
                reason++;
            }
            size_t length = strlen(reason);
            // The reason is as short as it can be, before "?\.?$
            if (length >= 2 && reason[length - 2] == '"' && reason[length - 1] == '.') {
                length -= 2;
            } else if (length >= 1 && (reason[length - 1] == '"' || reason[length - 1] == '.')) {
                length -= 1;
            }
            groups[0] = span_of(name, end);
            groups[1] = span_of(reason, length);
            return true;
        }
        if (rest_length == 0 || (rest_length == 1 && rest[0] == '.')) {
            groups[0] = span_of(name, end);
            groups[1] = span_of(NULL, 0);
            return true;
        }
    }
    return false;
}

// MARK: - Swift Testing's Lines

/// @brief A Swift Testing line's text after its symbol, if the line is
/// one: a non-ASCII character, a space, and the rest trimmed.
/// @return The text, the caller's, or NULL
static char *event_text(const char *line) {
    const unsigned char *bytes = (const unsigned char *)line;
    if (bytes[0] < 0x80) {
        return NULL;
    }
    size_t symbol = 1;
    if (bytes[0] >= 0xF0 && bytes[0] <= 0xF7) {
        symbol = 4;
    } else if (bytes[0] >= 0xE0) {
        symbol = 3;
    } else if (bytes[0] >= 0xC0) {
        symbol = 2;
    }
    for (size_t index = 1; index < symbol; index++) {
        if ((bytes[index] & 0xC0) != 0x80) {
            symbol = 1;
            break;
        }
    }
    if (line[symbol] != ' ') {
        return NULL;
    }
    return sw_trim(line + symbol, strlen(line + symbol), false);
}

/// @brief A detail line under an issue: a symbol line that isn't a
/// test's or a suite's event.
/// @return The detail, the caller's, or NULL
static char *detail_text(const char *line) {
    char *event = event_text(line);
    if (event != NULL && (starts(event, "Test ") || starts(event, "Suite "))) {
        free(event);
        return NULL;
    }
    return event;
}

/// @brief A test's name and display name as printed: " with N test
/// case(s)" after a parameterized one is dropped, and a quoted name is
/// its display name.
/// @param printed The name as printed
/// @param name Set to the name
/// @param display Set to the display name, or a NULL span
static void test_name(span_t printed, span_t *name, span_t *display) {
    size_t length = printed.length;
    for (size_t at = 0; at + 6 <= printed.length; at++) {
        if (strncmp(printed.start + at, " with ", 6) != 0) {
            continue;
        }
        size_t index = at + 6;
        size_t count = 0;
        while (index + count < printed.length && is_digit(printed.start[index + count])) {
            count++;
        }
        if (count == 0) {
            continue;
        }
        index += count;
        static const char words[] = " test case";
        size_t words_length = strlen(words);
        if (index + words_length > printed.length || strncmp(printed.start + index, words, words_length) != 0) {
            continue;
        }
        index += words_length;
        if (index < printed.length && printed.start[index] == 's') {
            index++;
        }
        if (index == printed.length) {
            length = at;
            break;
        }
    }
    if (length >= 2 && printed.start[0] == '"' && printed.start[length - 1] == '"') {
        *name = span_of(printed.start + 1, length - 2);
        *display = *name;
        return;
    }
    *name = span_of(printed.start, length);
    *display = span_of(NULL, 0);
}

// MARK: - Records

/// @brief Writes a span as a string member, leaving out one that didn't
/// take part.
static void field_span(aember_json_writer_t *writer, const char *key, span_t span) {
    if (span.start != NULL) {
        aember_json_key(writer, key);
        aember_json_string_bytes(writer, span.start, span.length);
    }
}

/// @brief Writes a span of digits as an integer member, leaving it out
/// when it didn't take part or doesn't fit.
static void field_integer_span(aember_json_writer_t *writer, const char *key, span_t span) {
    long long value = 0;
    if (span.start != NULL && sw_parse_int(span.start, span.length, &value)) {
        aember_json_field_integer(writer, key, value);
    }
}

/// @brief Writes {"op": "test", "result": test}.
static void write_test(aember_json_writer_t *writer, const test_result_t *result) {
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "op", "test");
    aember_json_key(writer, "result");
    aember_json_begin_object(writer);
    if (result->joined_name != NULL) {
        aember_json_field_string(writer, "name", result->joined_name);
    } else {
        field_span(writer, "name", result->name);
    }
    field_span(writer, "displayName", result->display_name);
    field_span(writer, "path", result->path);
    field_integer_span(writer, "line", result->line);
    field_integer_span(writer, "column", result->column);
    aember_json_field_string(writer, "outcome", result->outcome);
    field_span(writer, "message", result->message);
    double duration = 0;
    if (result->duration.start != NULL && sw_parse_double(result->duration.start, result->duration.length, &duration)) {
        aember_json_key(writer, "duration");
        aember_json_number_value(writer, duration);
    }
    aember_json_end_object(writer);
    aember_json_end_object(writer);
}

/// @brief A name of two groups joined with a slash.
static char *join_groups(span_t first, span_t second) {
    return aember_format("%.*s/%.*s", (int)first.length, first.start, (int)second.length, second.start);
}

/// @brief Reads XCTest's result and failure lines.
/// @return Whether the line was one
static bool parse_xctest(const char *line, aember_json_writer_t *records) {
    span_t groups[5];
    test_result_t result;
    memset(&result, 0, sizeof(result));
    if (match_failure(line, groups)) {
        result.joined_name = join_groups(groups[2], groups[3]);
        result.path = groups[0];
        result.line = groups[1];
        result.outcome = "failed";
        result.message = groups[4];
        write_test(records, &result);
        free(result.joined_name);
        return true;
    }
    if (!match_result(line, groups)) {
        return false;
    }
    result.joined_name = join_groups(groups[0], groups[1]);
    if (groups[2].length == 6 && strncmp(groups[2].start, "passed", 6) == 0) {
        result.outcome = "passed";
    } else if (groups[2].length == 6 && strncmp(groups[2].start, "failed", 6) == 0) {
        result.outcome = "failed";
    } else {
        result.outcome = "skipped";
    }
    result.duration = groups[3];
    write_test(records, &result);
    free(result.joined_name);
    return true;
}

/// @brief Reads Swift Testing's event lines.
/// @return Whether the line was one
static bool parse_swift_testing(swift_test_parser_t *parser, const char *line, aember_json_writer_t *records) {
    char *event = event_text(line);
    if (event == NULL) {
        return false;
    }
    span_t groups[5];
    test_result_t result;
    memset(&result, 0, sizeof(result));
    bool taken = true;
    if (match_issue(event, groups)) {
        test_name(groups[0], &result.name, &result.display_name);
        result.path = groups[1];
        result.line = groups[2];
        result.column = groups[3];
        result.outcome = "failed";
        result.message = groups[4];
        write_test(records, &result);
        free(parser->issue_test);
        parser->issue_test = aember_copy(result.name.start, result.name.length);
        parser->issue_details = 0;
    } else if (match_ended(event, groups)) {
        test_name(groups[0], &result.name, &result.display_name);
        result.outcome = strncmp(groups[1].start, "passed", 6) == 0 ? "passed" : "failed";
        result.duration = groups[2];
        write_test(records, &result);
    } else if (match_skipped(event, groups)) {
        test_name(groups[0], &result.name, &result.display_name);
        result.outcome = "skipped";
        result.message = groups[1];
        write_test(records, &result);
    } else {
        taken = false;
    }
    free(event);
    return taken;
}

bool swift_test_parser_read(swift_test_parser_t *parser, const char *line, size_t length, aember_json_writer_t *records) {
    char *text = aember_copy(line, length);
    if (text == NULL) {
        return false;
    }
    if (parser->issue_test != NULL) {
        char *detail = detail_text(text);
        if (detail != NULL) {
            if (parser->issue_details < MAX_ISSUE_DETAILS) {
                aember_json_begin_object(records);
                aember_json_field_string(records, "op", "appendToMessage");
                aember_json_field_string(records, "test", parser->issue_test);
                aember_json_field_string(records, "line", detail);
                aember_json_end_object(records);
                parser->issue_details++;
            }
            free(detail);
            free(text);
            return true;
        }
        free(parser->issue_test);
        parser->issue_test = NULL;
    }
    bool taken = parse_xctest(text, records) || parse_swift_testing(parser, text, records);
    // An XCTest failure line the patterns above didn't read looks like a
    // compiler error; it isn't one
    if (!taken) {
        taken = match_stray(text) || match_summary(text);
    }
    free(text);
    return taken;
}
