/**
    @file lockfile_text.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Reading pnpm's and Yarn's lockfiles.
    @details
    The port of the Swift pack's LockfileText.swift: the lines are read
    into a JSON writer a block at a time, by indentation, and the JSON
    parsed into a value the backends look things up in.
*/

#include "lockfile_text.h"

#include <stdlib.h>
#include <string.h>

/// @brief A piece of a text.
typedef struct slice {
    const char *start;
    size_t length;
} slice_t;

/// @brief One line that isn't blank or a comment.
typedef struct line {
    /// Its leading spaces
    size_t indent;
    /// The rest, trimmed
    slice_t text;
} line_t;

/// @brief Reads the lines from the top, one block at a time.
typedef struct parser {
    const line_t *lines;
    size_t count;
    size_t index;
    lockfile_style_t style;
    aember_json_writer_t *writer;
    /// Set out of memory
    bool failed;
} parser_t;

/// @brief Whether a character is a space or a tab.
static bool is_blank(char character) {
    return character == ' ' || character == '\t';
}

/// @brief A slice without the spaces and tabs around it.
static slice_t trimmed(const char *start, size_t length) {
    while (length > 0 && is_blank(*start)) {
        start++;
        length--;
    }
    while (length > 0 && is_blank(start[length - 1])) {
        length--;
    }
    return (slice_t){start, length};
}

/// @brief Whether a slice starts with a prefix.
static bool slice_has_prefix(slice_t text, const char *prefix) {
    size_t length = strlen(prefix);
    return text.length >= length && memcmp(text.start, prefix, length) == 0;
}

/// @brief Where a part first is in a slice.
/// @return Its offset, or -1
static long slice_find(slice_t text, const char *part) {
    size_t length = strlen(part);
    for (size_t index = 0; index + length <= text.length; index++) {
        if (memcmp(text.start + index, part, length) == 0) {
            return (long)index;
        }
    }
    return -1;
}

/// @brief Appends a scalar without its quotes to a buffer.
static void append_unquoted(aember_buffer_t *buffer, slice_t text) {
    char first = text.length >= 2 ? text.start[0] : '\0';
    if (text.length < 2 || first != text.start[text.length - 1] || (first != '\'' && first != '"')) {
        aember_buffer_append(buffer, text.start, text.length);
        return;
    }
    const char *inner = text.start + 1;
    size_t length = text.length - 2;
    if (first == '\'') {
        for (size_t index = 0; index < length; index++) {
            aember_buffer_append(buffer, inner + index, 1);
            if (inner[index] == '\'' && index + 1 < length && inner[index + 1] == '\'') {
                index++;
            }
        }
        return;
    }
    bool escaped = false;
    for (size_t index = 0; index < length; index++) {
        char character = inner[index];
        if (escaped) {
            char replaced = character == 'n' ? '\n' : (character == 't' ? '\t' : character);
            aember_buffer_append(buffer, &replaced, 1);
            escaped = false;
        } else if (character == '\\') {
            escaped = true;
        } else {
            aember_buffer_append(buffer, &character, 1);
        }
    }
}

/// @brief A scalar without its quotes, allocated.
static char *unquoted_slice(slice_t text) {
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    append_unquoted(&buffer, text);
    return aember_buffer_take(&buffer);
}

char *lockfile_unquoted(const char *text) {
    return unquoted_slice((slice_t){text, strlen(text)});
}

/// @brief Where the quote opening a text closes.
/// @param text Text starting with ' or "
/// @return The closing quote's offset, or -1
static long closing_quote(slice_t text) {
    if (text.length == 0) {
        return -1;
    }
    char quote = text.start[0];
    size_t index = 1;
    while (index < text.length) {
        char character = text.start[index];
        if (quote == '"' && character == '\\') {
            index += 2;
            continue;
        }
        if (character == quote) {
            // '' inside single quotes is a quote, not the end
            if (quote == '\'' && index + 1 < text.length && text.start[index + 1] == '\'') {
                index += 2;
                continue;
            }
            return (long)index;
        }
        index++;
    }
    return -1;
}

/// @brief The first space outside double quotes.
/// @return Its offset, or -1
static long first_unquoted_space(slice_t text) {
    bool quoted = false;
    for (size_t index = 0; index < text.length; index++) {
        if (text.start[index] == '"') {
            quoted = !quoted;
        } else if (text.start[index] == ' ' && !quoted) {
            return (long)index;
        }
    }
    return -1;
}

/// @brief Parts of a text split at a separator outside quotes, braces and
/// brackets.
typedef struct slices {
    slice_t *items;
    size_t count;
    bool failed;
} slices_t;

/// @brief Adds a part.
static void slices_add(slices_t *slices, slice_t slice) {
    slice_t *items = realloc(slices->items, (slices->count + 1) * sizeof(slice_t));
    if (items == NULL) {
        slices->failed = true;
        return;
    }
    slices->items = items;
    slices->items[slices->count++] = slice;
}

/// @brief Splits text at a separator outside quotes, braces and
/// brackets; the parts are untrimmed.
static void split_top_level(slice_t text, char separator, slices_t *parts) {
    parts->items = NULL;
    parts->count = 0;
    parts->failed = false;
    size_t start = 0;
    int depth = 0;
    char quote = '\0';
    for (size_t index = 0; index < text.length; index++) {
        char character = text.start[index];
        if (quote != '\0') {
            if (character == quote) {
                quote = '\0';
            }
        } else if (character == '\'' || character == '"') {
            quote = character;
        } else if (character == '{' || character == '[') {
            depth++;
        } else if (character == '}' || character == ']') {
            depth--;
        } else if (character == separator && depth == 0) {
            slices_add(parts, (slice_t){text.start + start, index - start});
            start = index + 1;
        }
    }
    slices_add(parts, (slice_t){text.start + start, text.length - start});
}

/// @brief The descriptors of a key, as slices of it, unquoted into list.
static bool descriptors_of(slice_t key, aember_strings_t *descriptors) {
    slices_t parts;
    split_top_level(key, ',', &parts);
    for (size_t index = 0; index < parts.count; index++) {
        char *descriptor = unquoted_slice(trimmed(parts.items[index].start, parts.items[index].length));
        if (descriptor == NULL) {
            descriptors->failed = true;
        } else if (descriptor[0] == '\0') {
            free(descriptor);
        } else {
            aember_strings_add_owned(descriptors, descriptor);
        }
    }
    bool failed = parts.failed;
    free(parts.items);
    return !failed && !descriptors->failed;
}

bool lockfile_descriptors(const char *key, aember_strings_t *descriptors) {
    return descriptors_of((slice_t){key, strlen(key)}, descriptors);
}

/// @brief Writes an unquoted scalar's text.
static bool write_unquoted(aember_json_writer_t *writer, slice_t text) {
    char *value = unquoted_slice(text);
    if (value == NULL) {
        return false;
    }
    aember_json_string_value(writer, value);
    free(value);
    return true;
}

/// @brief Writes a key, unquoted.
static bool write_key(aember_json_writer_t *writer, slice_t key) {
    char *value = unquoted_slice(key);
    if (value == NULL) {
        return false;
    }
    aember_json_key(writer, value);
    free(value);
    return true;
}

/// @brief Writes a YAML value on one line: a flow mapping or sequence, or
/// a scalar.
/// @return false out of memory
static bool write_scalar(aember_json_writer_t *writer, slice_t text) {
    bool flow_mapping = text.length >= 2 && text.start[0] == '{' && text.start[text.length - 1] == '}';
    bool flow_sequence = text.length >= 2 && text.start[0] == '[' && text.start[text.length - 1] == ']';
    if (!flow_mapping && !flow_sequence) {
        return write_unquoted(writer, text);
    }
    slices_t parts;
    split_top_level((slice_t){text.start + 1, text.length - 2}, ',', &parts);
    bool written = !parts.failed;
    if (flow_mapping) {
        aember_json_begin_object(writer);
    } else {
        aember_json_begin_array(writer);
    }
    for (size_t index = 0; written && index < parts.count; index++) {
        slice_t entry = trimmed(parts.items[index].start, parts.items[index].length);
        if (entry.length == 0) {
            continue;
        }
        if (flow_sequence) {
            written = write_scalar(writer, entry);
            continue;
        }
        long colon = slice_find(entry, ": ");
        size_t separator_length = 2;
        if (colon < 0) {
            colon = slice_find(entry, ":");
            separator_length = 1;
        }
        if (colon < 0) {
            written = write_key(writer, entry);
            aember_json_string_value(writer, "");
            continue;
        }
        slice_t key = trimmed(entry.start, (size_t)colon);
        slice_t value = trimmed(entry.start + colon + separator_length, entry.length - (size_t)colon - separator_length);
        written = write_key(writer, key) && write_scalar(writer, value);
    }
    if (flow_mapping) {
        aember_json_end_object(writer);
    } else {
        aember_json_end_array(writer);
    }
    free(parts.items);
    return written;
}

aember_json_t *lockfile_scalar(const char *text) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    bool written = write_scalar(&writer, (slice_t){text, strlen(text)});
    size_t length = 0;
    const char *json = written ? aember_json_writer_text(&writer, &length) : NULL;
    aember_json_t *value = json != NULL ? aember_json_parse(json, length) : NULL;
    aember_json_writer_free(&writer);
    return value;
}

/// @brief Whether a line is a sequence item.
static bool is_item(slice_t text) {
    return (text.length == 1 && text.start[0] == '-') || slice_has_prefix(text, "- ");
}

/// @brief A line's key and the value on its line.
/// @param parser The parser, for its style
/// @param text The line, trimmed
/// @param key Set to the key, unquoted when it is one quoted string; the
/// caller frees it
/// @param value Set to the value, empty when the line ends the key with
/// ":"
/// @return false when the line has no key, or out of memory
static bool split_line(parser_t *parser, slice_t text, char **key, slice_t *value) {
    *key = NULL;
    if (parser->style == LOCKFILE_YAML) {
        long end = text.length > 0 && (text.start[0] == '\'' || text.start[0] == '"') ? closing_quote(text) : -1;
        if (end >= 0) {
            slice_t rest = trimmed(text.start + end + 1, text.length - (size_t)end - 1);
            if (!slice_has_prefix(rest, ":")) {
                return false;
            }
            *key = unquoted_slice((slice_t){text.start, (size_t)end + 1});
            *value = trimmed(rest.start + 1, rest.length - 1);
        } else {
            long colon = slice_find(text, ": ");
            if (colon >= 0) {
                *key = aember_copy(text.start, (size_t)colon);
                *value = trimmed(text.start + colon + 2, text.length - (size_t)colon - 2);
            } else if (text.length > 0 && text.start[text.length - 1] == ':') {
                *key = aember_copy(text.start, text.length - 1);
                *value = (slice_t){text.start + text.length, 0};
            } else {
                return false;
            }
        }
    } else if (text.length > 0 && text.start[text.length - 1] == ':') {
        slice_t whole = {text.start, text.length - 1};
        aember_strings_t parts;
        aember_strings_init(&parts);
        descriptors_of(whole, &parts);
        // One quoted key reads unquoted; a list stays as written
        *key = parts.count == 1 ? aember_copy(parts.items[0], strlen(parts.items[0])) : aember_copy(whole.start, whole.length);
        aember_strings_free(&parts);
        *value = (slice_t){text.start + text.length, 0};
    } else {
        long space = first_unquoted_space(text);
        if (space < 0) {
            return false;
        }
        *key = unquoted_slice((slice_t){text.start, (size_t)space});
        *value = trimmed(text.start + space + 1, text.length - (size_t)space - 1);
    }
    if (*key == NULL) {
        parser->failed = true;
        return false;
    }
    return true;
}

static void parse_mapping(parser_t *parser, size_t indent);

/// @brief Reads the "- " items at an indentation.
static void parse_sequence(parser_t *parser, size_t indent) {
    aember_json_begin_array(parser->writer);
    while (parser->index < parser->count && parser->lines[parser->index].indent == indent && is_item(parser->lines[parser->index].text)) {
        slice_t text = parser->lines[parser->index].text;
        parser->index++;
        if (!write_scalar(parser->writer, trimmed(text.start + 1, text.length - 1))) {
            parser->failed = true;
        }
    }
    aember_json_end_array(parser->writer);
}

/// @brief Reads what is under a key with no value on its line: a deeper
/// mapping or sequence, else an empty string.
static void parse_nested(parser_t *parser, size_t indent) {
    if (parser->index >= parser->count) {
        aember_json_string_value(parser->writer, "");
        return;
    }
    const line_t *next = &parser->lines[parser->index];
    if (next->indent > indent) {
        if (is_item(next->text)) {
            parse_sequence(parser, next->indent);
        } else {
            parse_mapping(parser, next->indent);
        }
        return;
    }
    // YAML lets a sequence sit at its key's indentation
    if (parser->style == LOCKFILE_YAML && next->indent == indent && is_item(next->text)) {
        parse_sequence(parser, indent);
        return;
    }
    aember_json_string_value(parser->writer, "");
}

/// @brief Reads the mapping whose keys are at an indentation.
static void parse_mapping(parser_t *parser, size_t indent) {
    aember_json_begin_object(parser->writer);
    while (parser->index < parser->count && !parser->failed) {
        const line_t *line = &parser->lines[parser->index];
        if (line->indent < indent) {
            break;
        }
        parser->index++;
        // A line deeper than the block is under no key: skip it
        char *key = NULL;
        slice_t value;
        if (line->indent != indent || !split_line(parser, line->text, &key, &value)) {
            continue;
        }
        aember_json_key(parser->writer, key);
        free(key);
        if (value.length == 0) {
            parse_nested(parser, indent);
        } else if (parser->style == LOCKFILE_YAML) {
            if (!write_scalar(parser->writer, value)) {
                parser->failed = true;
            }
        } else if (!write_unquoted(parser->writer, value)) {
            parser->failed = true;
        }
    }
    aember_json_end_object(parser->writer);
}

/// @brief Whether a character ends a line.
static bool is_newline(char character) {
    return character == '\n' || character == '\r' || character == '\v' || character == '\f';
}

aember_json_t *lockfile_parse(const char *text, lockfile_style_t style) {
    line_t *lines = NULL;
    size_t count = 0;
    size_t capacity = 0;
    const char *cursor = text;
    bool failed = false;
    while (!failed) {
        const char *end = cursor;
        while (*end != '\0' && !is_newline(*end)) {
            end++;
        }
        const char *content = cursor;
        while (content < end && *content == ' ') {
            content++;
        }
        slice_t line = trimmed(content, (size_t)(end - content));
        bool comment = line.length > 0 && line.start[0] == '#';
        bool separator = line.length == 3 && memcmp(line.start, "---", 3) == 0;
        if (line.length > 0 && !comment && !separator) {
            if (count == capacity) {
                capacity = capacity == 0 ? 64 : capacity * 2;
                line_t *grown = realloc(lines, capacity * sizeof(line_t));
                if (grown == NULL) {
                    failed = true;
                    break;
                }
                lines = grown;
            }
            lines[count++] = (line_t){(size_t)(content - cursor), line};
        }
        if (*end == '\0') {
            break;
        }
        cursor = end + 1;
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    parser_t parser = {lines, count, 0, style, &writer, failed};
    if (count == 0) {
        aember_json_begin_object(&writer);
        aember_json_end_object(&writer);
    } else if (!failed) {
        parse_mapping(&parser, lines[0].indent);
    }
    size_t length = 0;
    const char *json = parser.failed ? NULL : aember_json_writer_text(&writer, &length);
    aember_json_t *value = json != NULL ? aember_json_parse(json, length) : NULL;
    aember_json_writer_free(&writer);
    free(lines);
    return value;
}
