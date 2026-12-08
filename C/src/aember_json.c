/**
    @file aember_json.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    Reading and writing JSON in a language pack.
    @details
    A recursive descent parser into a tree of values, and a writer into a
    growing buffer. Numbers are read and written without the C library's
    locale-dependent functions, so a host that set a locale with a decimal
    comma still reads 1.5.
*/

#include "aember_json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/// @brief A parsed value
struct aember_json {
    aember_json_type_t type;
    bool boolean;
    /// Whether the number was written whole and fits integer
    bool is_integer;
    int64_t integer;
    double number;
    /// A string's bytes, NUL-terminated
    char *string;
    size_t length;
    /// An array's items or an object's values, and an object's keys
    size_t count;
    size_t capacity;
    aember_json_t **items;
    char **keys;
};

/// @brief Where the parser is
typedef struct parser {
    const char *text;
    size_t length;
    size_t position;
    uint32_t depth;
} parser_t;

static aember_json_t *parse_value(parser_t *parser);
static aember_json_t *parse_object(parser_t *parser);
static aember_json_t *parse_array(parser_t *parser);
static aember_json_t *parse_string_value(parser_t *parser);
static aember_json_t *parse_number(parser_t *parser);
static bool parse_string(parser_t *parser, char **out, size_t *out_length);
static bool parse_hex4(parser_t *parser, uint32_t *value);
static bool parse_literal(parser_t *parser, const char *literal);
static void skip_space(parser_t *parser);
static aember_json_t *new_value(aember_json_type_t type);
static bool append_item(aember_json_t *container, char *key, aember_json_t *item);
static size_t encode_utf8(uint32_t code_point, char *out);
static size_t valid_utf8_length(const unsigned char *bytes, size_t length);
static bool writer_reserve(aember_json_writer_t *writer, size_t more);
static void writer_append(aember_json_writer_t *writer, const char *bytes, size_t length);
static bool writer_before_value(aember_json_writer_t *writer);
static void writer_push(aember_json_writer_t *writer, bool is_object, char open);
static void writer_pop(aember_json_writer_t *writer, bool is_object, char close);
static void writer_escaped(aember_json_writer_t *writer, const char *text, size_t length);
static double power_of_ten(int exponent);

// MARK: - Parsing

aember_json_t *aember_json_parse(const char *text, size_t length) {
    if (text == NULL) {
        return NULL;
    }
    parser_t parser = {.text = text, .length = length, .position = 0, .depth = 0};
    aember_json_t *value = parse_value(&parser);
    if (value == NULL) {
        return NULL;
    }
    skip_space(&parser);
    if (parser.position != parser.length) {
        aember_json_free(value);
        return NULL;
    }
    return value;
}

aember_json_t *aember_json_parse_input(const aember_call_t *call) {
    if (call == NULL) {
        return NULL;
    }
    return aember_json_parse(call->input, call->input_length);
}

void aember_json_free(aember_json_t *value) {
    if (value == NULL) {
        return;
    }
    for (size_t index = 0; index < value->count; index++) {
        aember_json_free(value->items[index]);
        if (value->keys != NULL) {
            free(value->keys[index]);
        }
    }
    free(value->items);
    free(value->keys);
    free(value->string);
    free(value);
}

/// @brief Skips whitespace.
/// @param parser The parser
static void skip_space(parser_t *parser) {
    while (parser->position < parser->length) {
        char c = parser->text[parser->position];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            break;
        }
        parser->position++;
    }
}

/// @brief Parses any value, after whitespace.
/// @param parser The parser
/// @return The value, or NULL
static aember_json_t *parse_value(parser_t *parser) {
    skip_space(parser);
    if (parser->position >= parser->length) {
        return NULL;
    }
    char c = parser->text[parser->position];
    switch (c) {
        case '{':
            return parse_object(parser);
        case '[':
            return parse_array(parser);
        case '"':
            return parse_string_value(parser);
        case 't':
            if (parse_literal(parser, "true")) {
                aember_json_t *value = new_value(AEMBER_JSON_BOOL);
                if (value != NULL) {
                    value->boolean = true;
                }
                return value;
            }
            return NULL;
        case 'f':
            if (parse_literal(parser, "false")) {
                return new_value(AEMBER_JSON_BOOL);
            }
            return NULL;
        case 'n':
            if (parse_literal(parser, "null")) {
                return new_value(AEMBER_JSON_NULL);
            }
            return NULL;
        default:
            if (c == '-' || (c >= '0' && c <= '9')) {
                return parse_number(parser);
            }
            return NULL;
    }
}

/// @brief Parses a literal word.
/// @param parser The parser
/// @param literal The word
/// @return Whether it was there; the parser is past it if so
static bool parse_literal(parser_t *parser, const char *literal) {
    size_t length = strlen(literal);
    if (parser->length - parser->position < length || memcmp(parser->text + parser->position, literal, length) != 0) {
        return false;
    }
    parser->position += length;
    return true;
}

/// @brief Makes an empty value.
/// @param type Its type
/// @return The value, or NULL when memory runs out
static aember_json_t *new_value(aember_json_type_t type) {
    aember_json_t *value = calloc(1, sizeof(aember_json_t));
    if (value != NULL) {
        value->type = type;
    }
    return value;
}

/// @brief Adds an item to an array, or a member to an object.
/// @param container The array or object
/// @param key The member's key, taken; NULL for an array
/// @param item The item, taken
/// @return false when memory runs out; the key and item are freed then
static bool append_item(aember_json_t *container, char *key, aember_json_t *item) {
    if (container->count == container->capacity) {
        size_t capacity = container->capacity == 0 ? 4 : container->capacity * 2;
        aember_json_t **items = realloc(container->items, capacity * sizeof(aember_json_t *));
        if (items == NULL) {
            free(key);
            aember_json_free(item);
            return false;
        }
        container->items = items;
        if (container->type == AEMBER_JSON_OBJECT) {
            char **keys = realloc(container->keys, capacity * sizeof(char *));
            if (keys == NULL) {
                free(key);
                aember_json_free(item);
                return false;
            }
            container->keys = keys;
        }
        container->capacity = capacity;
    }
    container->items[container->count] = item;
    if (container->type == AEMBER_JSON_OBJECT) {
        container->keys[container->count] = key;
    }
    container->count++;
    return true;
}

/// @brief Parses an object, at its "{".
/// @param parser The parser
/// @return The object, or NULL
static aember_json_t *parse_object(parser_t *parser) {
    if (parser->depth >= AEMBER_JSON_MAX_DEPTH) {
        return NULL;
    }
    parser->depth++;
    parser->position++;
    aember_json_t *object = new_value(AEMBER_JSON_OBJECT);
    if (object == NULL) {
        return NULL;
    }
    skip_space(parser);
    if (parser->position < parser->length && parser->text[parser->position] == '}') {
        parser->position++;
        parser->depth--;
        return object;
    }
    while (true) {
        skip_space(parser);
        if (parser->position >= parser->length || parser->text[parser->position] != '"') {
            aember_json_free(object);
            return NULL;
        }
        char *key = NULL;
        size_t key_length = 0;
        if (!parse_string(parser, &key, &key_length)) {
            aember_json_free(object);
            return NULL;
        }
        skip_space(parser);
        if (parser->position >= parser->length || parser->text[parser->position] != ':') {
            free(key);
            aember_json_free(object);
            return NULL;
        }
        parser->position++;
        aember_json_t *value = parse_value(parser);
        if (value == NULL) {
            free(key);
            aember_json_free(object);
            return NULL;
        }
        if (!append_item(object, key, value)) {
            aember_json_free(object);
            return NULL;
        }
        skip_space(parser);
        if (parser->position >= parser->length) {
            aember_json_free(object);
            return NULL;
        }
        char c = parser->text[parser->position++];
        if (c == '}') {
            break;
        }
        if (c != ',') {
            aember_json_free(object);
            return NULL;
        }
    }
    parser->depth--;
    return object;
}

/// @brief Parses an array, at its "[".
/// @param parser The parser
/// @return The array, or NULL
static aember_json_t *parse_array(parser_t *parser) {
    if (parser->depth >= AEMBER_JSON_MAX_DEPTH) {
        return NULL;
    }
    parser->depth++;
    parser->position++;
    aember_json_t *array = new_value(AEMBER_JSON_ARRAY);
    if (array == NULL) {
        return NULL;
    }
    skip_space(parser);
    if (parser->position < parser->length && parser->text[parser->position] == ']') {
        parser->position++;
        parser->depth--;
        return array;
    }
    while (true) {
        aember_json_t *value = parse_value(parser);
        if (value == NULL) {
            aember_json_free(array);
            return NULL;
        }
        if (!append_item(array, NULL, value)) {
            aember_json_free(array);
            return NULL;
        }
        skip_space(parser);
        if (parser->position >= parser->length) {
            aember_json_free(array);
            return NULL;
        }
        char c = parser->text[parser->position++];
        if (c == ']') {
            break;
        }
        if (c != ',') {
            aember_json_free(array);
            return NULL;
        }
    }
    parser->depth--;
    return array;
}

/// @brief Parses a string value, at its quote.
/// @param parser The parser
/// @return The string, or NULL
static aember_json_t *parse_string_value(parser_t *parser) {
    char *text = NULL;
    size_t length = 0;
    if (!parse_string(parser, &text, &length)) {
        return NULL;
    }
    aember_json_t *value = new_value(AEMBER_JSON_STRING);
    if (value == NULL) {
        free(text);
        return NULL;
    }
    value->string = text;
    value->length = length;
    return value;
}

/// @brief Parses four hex digits of a \u escape.
/// @param parser The parser, at the first digit
/// @param value Set to their value
/// @return Whether there were four
static bool parse_hex4(parser_t *parser, uint32_t *value) {
    if (parser->length - parser->position < 4) {
        return false;
    }
    uint32_t result = 0;
    for (int index = 0; index < 4; index++) {
        char c = parser->text[parser->position++];
        result <<= 4;
        if (c >= '0' && c <= '9') {
            result |= (uint32_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            result |= (uint32_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            result |= (uint32_t)(c - 'A' + 10);
        } else {
            return false;
        }
    }
    *value = result;
    return true;
}

/// @brief Encodes a code point as UTF-8.
/// @param code_point The code point; a surrogate or one past U+10FFFF
/// encodes U+FFFD
/// @param out Four bytes or more
/// @return How many bytes were written
static size_t encode_utf8(uint32_t code_point, char *out) {
    if ((code_point >= 0xD800 && code_point <= 0xDFFF) || code_point > 0x10FFFF) {
        code_point = 0xFFFD;
    }
    if (code_point < 0x80) {
        out[0] = (char)code_point;
        return 1;
    }
    if (code_point < 0x800) {
        out[0] = (char)(0xC0 | (code_point >> 6));
        out[1] = (char)(0x80 | (code_point & 0x3F));
        return 2;
    }
    if (code_point < 0x10000) {
        out[0] = (char)(0xE0 | (code_point >> 12));
        out[1] = (char)(0x80 | ((code_point >> 6) & 0x3F));
        out[2] = (char)(0x80 | (code_point & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (code_point >> 18));
    out[1] = (char)(0x80 | ((code_point >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((code_point >> 6) & 0x3F));
    out[3] = (char)(0x80 | (code_point & 0x3F));
    return 4;
}

/// @brief Parses a string, at its quote.
/// @details
/// Escapes are decoded; a lone surrogate becomes U+FFFD. The decoded
/// string is never longer than the text, so one allocation holds it.
/// @param parser The parser
/// @param out Set to the string, NUL-terminated, the caller's to free
/// @param out_length Set to its length
/// @return Whether it was a string
static bool parse_string(parser_t *parser, char **out, size_t *out_length) {
    parser->position++;
    size_t start = parser->position;
    size_t end = start;
    // Find the closing quote first, to size the result
    while (end < parser->length && parser->text[end] != '"') {
        if (parser->text[end] == '\\') {
            end++;
        }
        end++;
    }
    if (end >= parser->length) {
        return false;
    }
    char *result = malloc(end - start + 1);
    if (result == NULL) {
        return false;
    }
    size_t length = 0;
    while (parser->position < end) {
        unsigned char c = (unsigned char)parser->text[parser->position++];
        if (c < 0x20) {
            free(result);
            return false;
        }
        if (c != '\\') {
            result[length++] = (char)c;
            continue;
        }
        char escape = parser->text[parser->position++];
        switch (escape) {
            case '"':
                result[length++] = '"';
                break;
            case '\\':
                result[length++] = '\\';
                break;
            case '/':
                result[length++] = '/';
                break;
            case 'b':
                result[length++] = '\b';
                break;
            case 'f':
                result[length++] = '\f';
                break;
            case 'n':
                result[length++] = '\n';
                break;
            case 'r':
                result[length++] = '\r';
                break;
            case 't':
                result[length++] = '\t';
                break;
            case 'u': {
                uint32_t code_point = 0;
                if (!parse_hex4(parser, &code_point)) {
                    free(result);
                    return false;
                }
                // A high surrogate followed by a low one is one code point
                if (code_point >= 0xD800 && code_point <= 0xDBFF && end - parser->position >= 6 && parser->text[parser->position] == '\\' && parser->text[parser->position + 1] == 'u') {
                    size_t saved = parser->position;
                    parser->position += 2;
                    uint32_t low = 0;
                    if (parse_hex4(parser, &low) && low >= 0xDC00 && low <= 0xDFFF) {
                        code_point = 0x10000 + ((code_point - 0xD800) << 10) + (low - 0xDC00);
                    } else {
                        parser->position = saved;
                    }
                }
                // Six escaped bytes make at most four
                length += encode_utf8(code_point, result + length);
                break;
            }
            default:
                free(result);
                return false;
        }
    }
    parser->position = end + 1;
    result[length] = '\0';
    *out = result;
    *out_length = length;
    return true;
}

/// @brief 10 to a power, by squaring, without the C library's pow().
/// @param exponent The power
/// @return The value; 0 or infinity past what a double holds
static double power_of_ten(int exponent) {
    bool negative = exponent < 0;
    unsigned int remaining = (unsigned int)(negative ? -exponent : exponent);
    double result = 1.0;
    double base = 10.0;
    while (remaining > 0) {
        if (remaining & 1) {
            result *= base;
        }
        base *= base;
        remaining >>= 1;
    }
    return negative ? 1.0 / result : result;
}

/// @brief Parses a number, at its first character.
/// @param parser The parser
/// @return The number, or NULL when it isn't JSON's form of one
static aember_json_t *parse_number(parser_t *parser) {
    const char *text = parser->text;
    size_t position = parser->position;
    bool negative = false;
    if (text[position] == '-') {
        negative = true;
        position++;
    }
    if (position >= parser->length || text[position] < '0' || text[position] > '9') {
        return NULL;
    }
    // The significant digits, up to 19 of them, and the power of ten
    // they are scaled by
    uint64_t mantissa = 0;
    int digits = 0;
    int exponent = 0;
    bool whole = true;
    if (text[position] == '0') {
        position++;
    } else {
        while (position < parser->length && text[position] >= '0' && text[position] <= '9') {
            if (digits < 19) {
                mantissa = mantissa * 10 + (uint64_t)(text[position] - '0');
                digits++;
            } else {
                exponent++;
                whole = false;
            }
            position++;
        }
    }
    if (position < parser->length && text[position] == '.') {
        position++;
        if (position >= parser->length || text[position] < '0' || text[position] > '9') {
            return NULL;
        }
        whole = false;
        while (position < parser->length && text[position] >= '0' && text[position] <= '9') {
            if (digits < 19) {
                mantissa = mantissa * 10 + (uint64_t)(text[position] - '0');
                digits += mantissa == 0 ? 0 : 1;
                exponent--;
            }
            position++;
        }
    }
    if (position < parser->length && (text[position] == 'e' || text[position] == 'E')) {
        position++;
        bool negative_exponent = false;
        if (position < parser->length && (text[position] == '+' || text[position] == '-')) {
            negative_exponent = text[position] == '-';
            position++;
        }
        if (position >= parser->length || text[position] < '0' || text[position] > '9') {
            return NULL;
        }
        whole = false;
        int written = 0;
        while (position < parser->length && text[position] >= '0' && text[position] <= '9') {
            if (written < 10000) {
                written = written * 10 + (text[position] - '0');
            }
            position++;
        }
        exponent += negative_exponent ? -written : written;
    }
    parser->position = position;
    aember_json_t *value = new_value(AEMBER_JSON_NUMBER);
    if (value == NULL) {
        return NULL;
    }
    // Scale in two steps so a small mantissa with a large negative power
    // doesn't underflow on the way
    double number = (double)mantissa;
    if (mantissa == 0) {
        number = 0.0;
    } else if (exponent < -300) {
        number *= power_of_ten(-300);
        number *= power_of_ten(exponent + 300);
    } else {
        number = exponent < 0 ? number / power_of_ten(-exponent) : number * power_of_ten(exponent);
    }
    value->number = negative ? -number : number;
    if (whole && (mantissa <= (uint64_t)INT64_MAX || (negative && mantissa == (uint64_t)INT64_MAX + 1))) {
        value->is_integer = true;
        value->integer = negative ? (int64_t)(0 - mantissa) : (int64_t)mantissa;
    }
    return value;
}

// MARK: - Accessors

aember_json_type_t aember_json_type(const aember_json_t *value) {
    return value == NULL ? AEMBER_JSON_NULL : value->type;
}

bool aember_json_is_null(const aember_json_t *value) {
    return value == NULL || value->type == AEMBER_JSON_NULL;
}

const aember_json_t *aember_json_get(const aember_json_t *object, const char *key) {
    if (object == NULL || object->type != AEMBER_JSON_OBJECT || key == NULL) {
        return NULL;
    }
    // The last of a repeated key wins, as most parsers have it
    for (size_t index = object->count; index > 0; index--) {
        if (strcmp(object->keys[index - 1], key) == 0) {
            return object->items[index - 1];
        }
    }
    return NULL;
}

size_t aember_json_count(const aember_json_t *value) {
    if (value == NULL || (value->type != AEMBER_JSON_ARRAY && value->type != AEMBER_JSON_OBJECT)) {
        return 0;
    }
    return value->count;
}

const aember_json_t *aember_json_at(const aember_json_t *value, size_t index) {
    if (index >= aember_json_count(value)) {
        return NULL;
    }
    return value->items[index];
}

const char *aember_json_key_at(const aember_json_t *object, size_t index) {
    if (object == NULL || object->type != AEMBER_JSON_OBJECT || index >= object->count) {
        return NULL;
    }
    return object->keys[index];
}

const char *aember_json_string(const aember_json_t *value) {
    if (value == NULL || value->type != AEMBER_JSON_STRING) {
        return NULL;
    }
    return value->string;
}

size_t aember_json_string_length(const aember_json_t *value) {
    if (value == NULL || value->type != AEMBER_JSON_STRING) {
        return 0;
    }
    return value->length;
}

bool aember_json_bool(const aember_json_t *value, bool fallback) {
    if (value == NULL || value->type != AEMBER_JSON_BOOL) {
        return fallback;
    }
    return value->boolean;
}

double aember_json_number(const aember_json_t *value, double fallback) {
    if (value == NULL || value->type != AEMBER_JSON_NUMBER) {
        return fallback;
    }
    return value->number;
}

int64_t aember_json_integer(const aember_json_t *value, int64_t fallback) {
    if (value == NULL || value->type != AEMBER_JSON_NUMBER || !value->is_integer) {
        return fallback;
    }
    return value->integer;
}

const char *aember_json_get_string(const aember_json_t *object, const char *key) {
    return aember_json_string(aember_json_get(object, key));
}

bool aember_json_equal(const aember_json_t *a, const aember_json_t *b) {
    if (aember_json_type(a) != aember_json_type(b)) {
        return false;
    }
    switch (aember_json_type(a)) {
        case AEMBER_JSON_NULL:
            return true;
        case AEMBER_JSON_BOOL:
            return a->boolean == b->boolean;
        case AEMBER_JSON_NUMBER:
            if (a->is_integer && b->is_integer) {
                return a->integer == b->integer;
            }
            return a->number == b->number;
        case AEMBER_JSON_STRING:
            return a->length == b->length && memcmp(a->string, b->string, a->length) == 0;
        case AEMBER_JSON_ARRAY:
            if (a->count != b->count) {
                return false;
            }
            for (size_t index = 0; index < a->count; index++) {
                if (!aember_json_equal(a->items[index], b->items[index])) {
                    return false;
                }
            }
            return true;
        case AEMBER_JSON_OBJECT:
            if (a->count != b->count) {
                return false;
            }
            for (size_t index = 0; index < a->count; index++) {
                if (!aember_json_equal(a->items[index], aember_json_get(b, a->keys[index]))) {
                    return false;
                }
            }
            return true;
    }
    return false;
}

// MARK: - Writing

void aember_json_writer_init(aember_json_writer_t *writer) {
    memset(writer, 0, sizeof(*writer));
}

void aember_json_writer_free(aember_json_writer_t *writer) {
    free(writer->buffer);
    memset(writer, 0, sizeof(*writer));
}

const char *aember_json_writer_text(const aember_json_writer_t *writer, size_t *length) {
    if (writer->failed || writer->depth != 0 || writer->after_key || writer->buffer == NULL) {
        return NULL;
    }
    if (length != NULL) {
        *length = writer->length;
    }
    return writer->buffer;
}

/// @brief Makes room for more bytes and a NUL.
/// @param writer The writer
/// @param more The bytes to come
/// @return false when memory runs out; the writer has failed then
static bool writer_reserve(aember_json_writer_t *writer, size_t more) {
    if (writer->failed) {
        return false;
    }
    if (writer->length + more + 1 <= writer->capacity) {
        return true;
    }
    size_t capacity = writer->capacity == 0 ? 256 : writer->capacity;
    while (capacity < writer->length + more + 1) {
        capacity *= 2;
    }
    char *buffer = realloc(writer->buffer, capacity);
    if (buffer == NULL) {
        writer->failed = true;
        return false;
    }
    writer->buffer = buffer;
    writer->capacity = capacity;
    return true;
}

/// @brief Appends bytes, keeping the buffer NUL-terminated.
/// @param writer The writer
/// @param bytes The bytes
/// @param length Their length
static void writer_append(aember_json_writer_t *writer, const char *bytes, size_t length) {
    if (!writer_reserve(writer, length)) {
        return;
    }
    memcpy(writer->buffer + writer->length, bytes, length);
    writer->length += length;
    writer->buffer[writer->length] = '\0';
}

/// @brief Writes the comma before a value, and checks one may come here.
/// @param writer The writer
/// @return false when the writer failed, or a value can't come here: in
/// an object without its key, or a second value at the top
static bool writer_before_value(aember_json_writer_t *writer) {
    if (writer->failed) {
        return false;
    }
    if (writer->depth == 0) {
        if (writer->length > 0) {
            writer->failed = true;
            return false;
        }
        return true;
    }
    uint32_t level = writer->depth - 1;
    if (writer->is_object[level]) {
        if (!writer->after_key) {
            writer->failed = true;
            return false;
        }
        writer->after_key = false;
        return true;
    }
    if (writer->written[level]) {
        writer_append(writer, ",", 1);
    }
    writer->written[level] = 1;
    return !writer->failed;
}

/// @brief Opens an array or object.
/// @param writer The writer
/// @param is_object Whether it is an object
/// @param open Its opening character
static void writer_push(aember_json_writer_t *writer, bool is_object, char open) {
    if (!writer_before_value(writer)) {
        return;
    }
    if (writer->depth >= AEMBER_JSON_MAX_DEPTH) {
        writer->failed = true;
        return;
    }
    writer_append(writer, &open, 1);
    writer->written[writer->depth] = 0;
    writer->is_object[writer->depth] = is_object ? 1 : 0;
    writer->depth++;
}

/// @brief Closes an array or object.
/// @param writer The writer
/// @param is_object Whether an object is to be closed
/// @param close Its closing character
static void writer_pop(aember_json_writer_t *writer, bool is_object, char close) {
    if (writer->failed) {
        return;
    }
    if (writer->depth == 0 || writer->is_object[writer->depth - 1] != (is_object ? 1 : 0) || writer->after_key) {
        writer->failed = true;
        return;
    }
    writer->depth--;
    writer_append(writer, &close, 1);
}

void aember_json_begin_object(aember_json_writer_t *writer) {
    writer_push(writer, true, '{');
}

void aember_json_end_object(aember_json_writer_t *writer) {
    writer_pop(writer, true, '}');
}

void aember_json_begin_array(aember_json_writer_t *writer) {
    writer_push(writer, false, '[');
}

void aember_json_end_array(aember_json_writer_t *writer) {
    writer_pop(writer, false, ']');
}

void aember_json_key(aember_json_writer_t *writer, const char *key) {
    if (writer->failed) {
        return;
    }
    if (writer->depth == 0 || !writer->is_object[writer->depth - 1] || writer->after_key || key == NULL) {
        writer->failed = true;
        return;
    }
    uint32_t level = writer->depth - 1;
    if (writer->written[level]) {
        writer_append(writer, ",", 1);
    }
    writer->written[level] = 1;
    writer_escaped(writer, key, strlen(key));
    writer_append(writer, ":", 1);
    writer->after_key = true;
}

/// @brief The length of the valid UTF-8 sequence at the start of bytes.
/// @param bytes The bytes
/// @param length How many there are
/// @return The sequence's length, or 0 when it isn't valid
static size_t valid_utf8_length(const unsigned char *bytes, size_t length) {
    unsigned char lead = bytes[0];
    size_t needed = 0;
    uint32_t minimum = 0;
    uint32_t code_point = 0;
    if (lead < 0x80) {
        return 1;
    } else if ((lead & 0xE0) == 0xC0) {
        needed = 2;
        minimum = 0x80;
        code_point = lead & 0x1F;
    } else if ((lead & 0xF0) == 0xE0) {
        needed = 3;
        minimum = 0x800;
        code_point = lead & 0x0F;
    } else if ((lead & 0xF8) == 0xF0) {
        needed = 4;
        minimum = 0x10000;
        code_point = lead & 0x07;
    } else {
        return 0;
    }
    if (length < needed) {
        return 0;
    }
    for (size_t index = 1; index < needed; index++) {
        if ((bytes[index] & 0xC0) != 0x80) {
            return 0;
        }
        code_point = (code_point << 6) | (bytes[index] & 0x3F);
    }
    // Overlong forms, surrogates and code points past Unicode's aren't
    // valid
    if (code_point < minimum || code_point > 0x10FFFF || (code_point >= 0xD800 && code_point <= 0xDFFF)) {
        return 0;
    }
    return needed;
}

/// @brief Writes a quoted, escaped string.
/// @param writer The writer
/// @param text The bytes
/// @param length Their length
static void writer_escaped(aember_json_writer_t *writer, const char *text, size_t length) {
    static const char hex[] = "0123456789abcdef";
    writer_append(writer, "\"", 1);
    const unsigned char *bytes = (const unsigned char *)text;
    size_t run_start = 0;
    size_t index = 0;
    while (index < length && !writer->failed) {
        unsigned char c = bytes[index];
        if (c >= 0x20 && c != '"' && c != '\\' && c < 0x80) {
            index++;
            continue;
        }
        if (c >= 0x80) {
            size_t sequence = valid_utf8_length(bytes + index, length - index);
            if (sequence > 0) {
                index += sequence;
                continue;
            }
        }
        writer_append(writer, text + run_start, index - run_start);
        switch (c) {
            case '"':
                writer_append(writer, "\\\"", 2);
                break;
            case '\\':
                writer_append(writer, "\\\\", 2);
                break;
            case '\n':
                writer_append(writer, "\\n", 2);
                break;
            case '\r':
                writer_append(writer, "\\r", 2);
                break;
            case '\t':
                writer_append(writer, "\\t", 2);
                break;
            default:
                if (c < 0x20) {
                    char escape[6] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 0xF]};
                    writer_append(writer, escape, sizeof(escape));
                } else {
                    // A byte that isn't valid UTF-8
                    writer_append(writer, "\xEF\xBF\xBD", 3);
                }
                break;
        }
        index++;
        run_start = index;
    }
    writer_append(writer, text + run_start, index - run_start);
    writer_append(writer, "\"", 1);
}

void aember_json_string_value(aember_json_writer_t *writer, const char *text) {
    aember_json_string_bytes(writer, text, text == NULL ? 0 : strlen(text));
}

void aember_json_string_bytes(aember_json_writer_t *writer, const char *text, size_t length) {
    if (text == NULL) {
        aember_json_null_value(writer);
        return;
    }
    if (!writer_before_value(writer)) {
        return;
    }
    writer_escaped(writer, text, length);
}

void aember_json_integer_value(aember_json_writer_t *writer, int64_t value) {
    if (!writer_before_value(writer)) {
        return;
    }
    char digits[24];
    int length = snprintf(digits, sizeof(digits), "%lld", (long long)value);
    writer_append(writer, digits, (size_t)length);
}

void aember_json_number_value(aember_json_writer_t *writer, double value) {
    // Not finite: NaN fails the first test, infinities the second
    if (value != value || value - value != 0.0) {
        aember_json_null_value(writer);
        return;
    }
    if (!writer_before_value(writer)) {
        return;
    }
    char digits[40];
    int length = snprintf(digits, sizeof(digits), "%.17g", value);
    // A locale with a decimal comma writes one
    for (int index = 0; index < length; index++) {
        if (digits[index] == ',') {
            digits[index] = '.';
        }
    }
    writer_append(writer, digits, (size_t)length);
}

void aember_json_bool_value(aember_json_writer_t *writer, bool value) {
    if (!writer_before_value(writer)) {
        return;
    }
    if (value) {
        writer_append(writer, "true", 4);
    } else {
        writer_append(writer, "false", 5);
    }
}

void aember_json_null_value(aember_json_writer_t *writer) {
    if (!writer_before_value(writer)) {
        return;
    }
    writer_append(writer, "null", 4);
}

void aember_json_value(aember_json_writer_t *writer, const aember_json_t *value) {
    switch (aember_json_type(value)) {
        case AEMBER_JSON_NULL:
            aember_json_null_value(writer);
            break;
        case AEMBER_JSON_BOOL:
            aember_json_bool_value(writer, value->boolean);
            break;
        case AEMBER_JSON_NUMBER:
            if (value->is_integer) {
                aember_json_integer_value(writer, value->integer);
            } else {
                aember_json_number_value(writer, value->number);
            }
            break;
        case AEMBER_JSON_STRING:
            aember_json_string_bytes(writer, value->string, value->length);
            break;
        case AEMBER_JSON_ARRAY:
            aember_json_begin_array(writer);
            for (size_t index = 0; index < value->count; index++) {
                aember_json_value(writer, value->items[index]);
            }
            aember_json_end_array(writer);
            break;
        case AEMBER_JSON_OBJECT:
            aember_json_begin_object(writer);
            for (size_t index = 0; index < value->count; index++) {
                aember_json_key(writer, value->keys[index]);
                aember_json_value(writer, value->items[index]);
            }
            aember_json_end_object(writer);
            break;
    }
}

void aember_json_field_string(aember_json_writer_t *writer, const char *key, const char *text) {
    if (text == NULL) {
        return;
    }
    aember_json_key(writer, key);
    aember_json_string_value(writer, text);
}

void aember_json_field_integer(aember_json_writer_t *writer, const char *key, int64_t value) {
    aember_json_key(writer, key);
    aember_json_integer_value(writer, value);
}

void aember_json_field_bool(aember_json_writer_t *writer, const char *key, bool value) {
    aember_json_key(writer, key);
    aember_json_bool_value(writer, value);
}

void aember_json_field_strings(aember_json_writer_t *writer, const char *key, const char *const *strings) {
    aember_json_key(writer, key);
    aember_json_begin_array(writer);
    for (size_t index = 0; strings != NULL && strings[index] != NULL; index++) {
        aember_json_string_value(writer, strings[index]);
    }
    aember_json_end_array(writer);
}

// MARK: - Replying

aember_status_t aember_json_reply(aember_call_t *call, aember_json_writer_t *writer, aember_status_t status) {
    size_t length = 0;
    const char *text = aember_json_writer_text(writer, &length);
    if (text == NULL) {
        aember_json_writer_free(writer);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "The language pack couldn't write its answer.");
    }
    call->host->reply(call, text, length);
    aember_json_writer_free(writer);
    return status;
}

aember_status_t aember_reply_null(aember_call_t *call) {
    call->host->reply(call, "null", 4);
    return AEMBER_OK;
}

aember_status_t aember_reply_error(aember_call_t *call, aember_status_t status, const char *code, const char *message) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "error", code);
    aember_json_field_string(&writer, "message", message);
    aember_json_end_object(&writer);
    size_t length = 0;
    const char *text = aember_json_writer_text(&writer, &length);
    if (text != NULL) {
        call->host->reply(call, text, length);
    } else {
        static const char fallback[] = "{\"error\":\"failed\"}";
        call->host->reply(call, fallback, sizeof(fallback) - 1);
    }
    aember_json_writer_free(&writer);
    return status;
}
