/**
    @file tsc_output.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Reads tsc's diagnostics and `tsc --version`.
    @details
    The port of the Swift pack's TSCOutputParser.swift and
    TypeScriptPack.typeScriptMajorVersion. The pattern is matched by
    hand: the path can't hold "(", so it ends at the first one, and the
    rest must follow it exactly. Digits and whitespace are ASCII's.
*/

#include "tsc_output.h"

#include <limits.h>
#include <string.h>

/// @brief Whether a byte is ASCII whitespace.
static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

/// @brief Whether a byte is an ASCII digit.
static bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

/// @brief Reads digits as a number.
/// @param cursor Where they start; moved past them
/// @param end The line's end
/// @param value Set to the number, or -1 when it doesn't fit a long
/// @return false without a digit
static bool read_number(const char **cursor, const char *end, long *value) {
    const char *start = *cursor;
    long number = 0;
    bool fits = true;
    while (*cursor < end && is_digit(**cursor)) {
        int digit = **cursor - '0';
        if (number > (LONG_MAX - digit) / 10) {
            fits = false;
        } else {
            number = number * 10 + digit;
        }
        (*cursor)++;
    }
    *value = fits ? number : -1;
    return *cursor > start;
}

/// @brief Moves past a literal text.
/// @return false when the line doesn't continue with it
static bool skip_text(const char **cursor, const char *end, const char *text) {
    size_t length = strlen(text);
    if ((size_t)(end - *cursor) < length || memcmp(*cursor, text, length) != 0) {
        return false;
    }
    *cursor += length;
    return true;
}

bool tsc_read_line(const char *line, size_t length, tsc_diagnostic_t *diagnostic) {
    const char *end = line + length;
    if (length == 0 || is_space(line[0]) || line[0] == '(') {
        return false;
    }
    const char *open = memchr(line, '(', length);
    if (open == NULL) {
        return false;
    }
    const char *cursor = open + 1;
    long line_number = 0;
    long column = 0;
    if (!read_number(&cursor, end, &line_number) || !skip_text(&cursor, end, ",") || !read_number(&cursor, end, &column) || !skip_text(&cursor, end, "): ")) {
        return false;
    }
    bool warning = false;
    if (skip_text(&cursor, end, "warning ")) {
        warning = true;
    } else if (!skip_text(&cursor, end, "error ")) {
        return false;
    }
    const char *message = cursor;
    long code = 0;
    if (!skip_text(&cursor, end, "TS") || !read_number(&cursor, end, &code) || !skip_text(&cursor, end, ": ")) {
        return false;
    }
    // "." takes anything but a newline
    for (const char *c = cursor; c < end; c++) {
        if (*c == '\n' || *c == '\r') {
            return false;
        }
    }
    diagnostic->path = line;
    diagnostic->path_length = (size_t)(open - line);
    diagnostic->line = line_number;
    diagnostic->column = column;
    diagnostic->warning = warning;
    diagnostic->message = message;
    diagnostic->message_length = (size_t)(end - message);
    return true;
}

void tsc_write_record(aember_json_writer_t *writer, const tsc_diagnostic_t *diagnostic) {
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "op", "add");
    aember_json_key(writer, "diagnostic");
    aember_json_begin_object(writer);
    aember_json_key(writer, "path");
    aember_json_string_bytes(writer, diagnostic->path, diagnostic->path_length);
    if (diagnostic->line >= 0) {
        aember_json_field_integer(writer, "line", diagnostic->line);
    }
    if (diagnostic->column >= 0) {
        aember_json_field_integer(writer, "column", diagnostic->column);
    }
    aember_json_field_string(writer, "severity", diagnostic->warning ? "warning" : "error");
    aember_json_key(writer, "message");
    aember_json_string_bytes(writer, diagnostic->message, diagnostic->message_length);
    aember_json_key(writer, "notes");
    aember_json_begin_array(writer);
    aember_json_end_array(writer);
    aember_json_end_object(writer);
    aember_json_end_object(writer);
}

long typescript_major_version(const char *output) {
    const char *start = output;
    const char *end = output + strlen(output);
    while (start < end && is_space(*start)) {
        start++;
    }
    while (end > start && is_space(end[-1])) {
        end--;
    }
    const char *cursor = start;
    if (!skip_text(&cursor, end, "Version ")) {
        return -1;
    }
    long major = 0;
    if (!read_number(&cursor, end, &major) || cursor >= end || *cursor != '.') {
        return -1;
    }
    return major;
}
