/**
    @file aember_json.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    Reading and writing JSON in a language pack.
    @details
    A pack's calls take JSON and reply with it (aember_pack.h). This helper
    is all a pack needs for that: a parser that gives a tree of values to
    look things up in, and a writer that builds a reply, which
    aember_json_reply() sends. A pack compiles aember_json.c in with its
    own sources; it depends on nothing but the C library, and its numbers
    don't depend on the locale.

    Reading tolerates what isn't there: every accessor takes NULL and a
    value of the wrong type, and gives NULL or the fallback, so a lookup
    chain needs one check at its end:

        const char *path = aember_json_get_string(aember_json_get(input, "report"), "path");

    Writing appends to a buffer that grows. A writer that runs out of
    memory, or is given a key outside an object, fails, and
    aember_json_writer_text() then gives NULL; there is nothing to check
    before that.
*/

#ifndef AEMBER_JSON_H
#define AEMBER_JSON_H

#include "aember_pack.h"

#ifdef __cplusplus
extern "C" {
#endif

/// The deepest nesting the parser and the writer take
#define AEMBER_JSON_MAX_DEPTH 128

// MARK: - Reading

/// @brief What a value is.
typedef enum aember_json_type {
    /// null, or no value at all
    AEMBER_JSON_NULL = 0,
    AEMBER_JSON_BOOL,
    AEMBER_JSON_NUMBER,
    AEMBER_JSON_STRING,
    AEMBER_JSON_ARRAY,
    AEMBER_JSON_OBJECT
} aember_json_type_t;

/// @brief A parsed value; opaque.
typedef struct aember_json aember_json_t;

/// @brief Parses JSON.
/// @param text The text
/// @param length Its length in bytes
/// @return The value, which aember_json_free() frees, or NULL when the
/// text isn't one JSON value, nests too deeply, or memory runs out
aember_json_t *aember_json_parse(const char *text, size_t length);

/// @brief Parses a call's input.
/// @param call The call
/// @return The value, or NULL as aember_json_parse()
aember_json_t *aember_json_parse_input(const aember_call_t *call);

/// @brief Frees a parsed value and everything in it.
/// @param value What aember_json_parse() returned; NULL does nothing
void aember_json_free(aember_json_t *value);

/// @brief What a value is.
/// @param value The value
/// @return Its type; AEMBER_JSON_NULL for NULL
aember_json_type_t aember_json_type(const aember_json_t *value);

/// @brief Whether a value is missing or null.
/// @param value The value
/// @return true for NULL and null
bool aember_json_is_null(const aember_json_t *value);

/// @brief An object's value for a key.
/// @param object The object
/// @param key The key
/// @return The value, or NULL when it isn't an object or has no such key
const aember_json_t *aember_json_get(const aember_json_t *object, const char *key);

/// @brief How many items an array, or members an object, has.
/// @param value The array or object
/// @return The count; 0 for anything else
size_t aember_json_count(const aember_json_t *value);

/// @brief An array's item, or an object's value, by index.
/// @param value The array or object
/// @param index The index, in the order written
/// @return The value, or NULL past the end
const aember_json_t *aember_json_at(const aember_json_t *value, size_t index);

/// @brief An object's key, by index.
/// @param object The object
/// @param index The index, in the order written
/// @return The key, or NULL past the end
const char *aember_json_key_at(const aember_json_t *object, size_t index);

/// @brief A string's text.
/// @param value The value
/// @return The text, NUL-terminated, or NULL when it isn't a string; a
/// string may hold NULs, which aember_json_string_length() counts
const char *aember_json_string(const aember_json_t *value);

/// @brief A string's length in bytes.
/// @param value The value
/// @return The length; 0 when it isn't a string
size_t aember_json_string_length(const aember_json_t *value);

/// @brief A boolean's value.
/// @param value The value
/// @param fallback What to give when it isn't a boolean
/// @return The value
bool aember_json_bool(const aember_json_t *value, bool fallback);

/// @brief A number's value.
/// @param value The value
/// @param fallback What to give when it isn't a number
/// @return The value
double aember_json_number(const aember_json_t *value, double fallback);

/// @brief A number's value as an integer.
/// @param value The value
/// @param fallback What to give when it isn't a number, or isn't whole, or
/// doesn't fit
/// @return The value
int64_t aember_json_integer(const aember_json_t *value, int64_t fallback);

/// @brief An object's string for a key.
/// @param object The object
/// @param key The key
/// @return The text, or NULL as aember_json_string()
const char *aember_json_get_string(const aember_json_t *object, const char *key);

/// @brief Whether two values are equal: the same types, and the same
/// members, whatever their order in an object.
/// @param a One value
/// @param b The other
/// @return true when equal; two NULLs are
bool aember_json_equal(const aember_json_t *a, const aember_json_t *b);

// MARK: - Writing

/// @brief Builds JSON text. Its fields are the helper's.
typedef struct aember_json_writer {
    char *buffer;
    size_t length;
    size_t capacity;
    /// How deep the writer is, and per level whether a value was written
    /// there and whether it is an object
    uint32_t depth;
    uint8_t written[AEMBER_JSON_MAX_DEPTH];
    uint8_t is_object[AEMBER_JSON_MAX_DEPTH];
    /// Whether a key was written and its value is next
    bool after_key;
    /// Whether the writer failed
    bool failed;
} aember_json_writer_t;

/// @brief Starts a writer with nothing written.
/// @param writer The writer
void aember_json_writer_init(aember_json_writer_t *writer);

/// @brief Frees what a writer wrote.
/// @param writer The writer, which may be used again after init
void aember_json_writer_free(aember_json_writer_t *writer);

/// @brief The text written.
/// @param writer The writer
/// @param length Set to its length; may be NULL
/// @return The text, NUL-terminated and the writer's, or NULL when the
/// writer failed or an array or object is still open
const char *aember_json_writer_text(const aember_json_writer_t *writer, size_t *length);

void aember_json_begin_object(aember_json_writer_t *writer);
void aember_json_end_object(aember_json_writer_t *writer);
void aember_json_begin_array(aember_json_writer_t *writer);
void aember_json_end_array(aember_json_writer_t *writer);

/// @brief Writes an object's key; its value comes next.
/// @param writer The writer
/// @param key The key
void aember_json_key(aember_json_writer_t *writer, const char *key);

/// @brief Writes a string; invalid UTF-8 becomes U+FFFD.
/// @param writer The writer
/// @param text The text; NULL writes null
void aember_json_string_value(aember_json_writer_t *writer, const char *text);

/// @brief Writes a string of a length, which may hold NULs.
/// @param writer The writer
/// @param text The bytes; NULL writes null
/// @param length Their length
void aember_json_string_bytes(aember_json_writer_t *writer, const char *text, size_t length);

void aember_json_integer_value(aember_json_writer_t *writer, int64_t value);

/// @brief Writes a number; one that isn't finite writes null.
/// @param writer The writer
/// @param value The number
void aember_json_number_value(aember_json_writer_t *writer, double value);

void aember_json_bool_value(aember_json_writer_t *writer, bool value);
void aember_json_null_value(aember_json_writer_t *writer);

/// @brief Writes a parsed value again (a build system's state).
/// @param writer The writer
/// @param value The value; NULL writes null
void aember_json_value(aember_json_writer_t *writer, const aember_json_t *value);

/// @brief Writes a key and a string; a NULL text writes nothing at all,
/// so an optional member is left out.
/// @param writer The writer
/// @param key The key
/// @param text The text, or NULL
void aember_json_field_string(aember_json_writer_t *writer, const char *key, const char *text);

void aember_json_field_integer(aember_json_writer_t *writer, const char *key, int64_t value);
void aember_json_field_bool(aember_json_writer_t *writer, const char *key, bool value);

/// @brief Writes a key and an array of strings.
/// @param writer The writer
/// @param key The key
/// @param strings The strings, NULL-ended; NULL writes []
void aember_json_field_strings(aember_json_writer_t *writer, const char *key, const char *const *strings);

// MARK: - Replying

/// @brief Replies to a call with what a writer wrote, and frees it.
/// @details
/// A writer that failed, or is unfinished, replies an error instead and
/// gives AEMBER_FAILED.
/// @param call The call
/// @param writer The writer
/// @param status What the call comes to
/// @return status, or AEMBER_FAILED
aember_status_t aember_json_reply(aember_call_t *call, aember_json_writer_t *writer, aember_status_t status);

/// @brief Replies null to a call.
/// @param call The call
/// @return AEMBER_OK
aember_status_t aember_reply_null(aember_call_t *call);

/// @brief Replies an error to a call: {"error": code, "message": message}.
/// @param call The call
/// @param status What the call comes to: not AEMBER_OK
/// @param code The error's code
/// @param message For the user; NULL for none
/// @return status
aember_status_t aember_reply_error(aember_call_t *call, aember_status_t status, const char *code, const char *message);

#ifdef __cplusplus
}
#endif

#endif
