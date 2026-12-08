/**
    @file json_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    Tests of the JSON helper: parsing, lookups, writing and round trips.
*/

#define _POSIX_C_SOURCE 200809L

#include "aember_json.h"

#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks;
static int failures;

#define CHECK(condition) check((condition), #condition, __LINE__)

static void check(bool condition, const char *text, int line) {
    checks++;
    if (!condition) {
        failures++;
        fprintf(stderr, "json_test.c:%d: check failed: %s\n", line, text);
    }
}

/// @brief Parses a string literal.
static aember_json_t *parse(const char *text) {
    return aember_json_parse(text, strlen(text));
}

/// @brief Whether text parses.
static bool parses(const char *text) {
    aember_json_t *value = parse(text);
    aember_json_free(value);
    return value != NULL;
}

/// @brief Writes a value and gives the text, the caller's to free.
static char *rewrite(const char *text) {
    aember_json_t *value = parse(text);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_value(&writer, value);
    aember_json_free(value);
    const char *written = aember_json_writer_text(&writer, NULL);
    char *copy = written != NULL ? strdup(written) : NULL;
    aember_json_writer_free(&writer);
    return copy;
}

static void test_parsing(void) {
    aember_json_t *value = parse(" {\"a\": [1, -2.5, 3e2, true, false, null], \"b\": {\"c\": \"d\"}, \"a\": 7} ");
    CHECK(aember_json_type(value) == AEMBER_JSON_OBJECT);
    CHECK(aember_json_count(value) == 3);
    // The last of a repeated key wins
    CHECK(aember_json_integer(aember_json_get(value, "a"), 0) == 7);
    const aember_json_t *array = aember_json_at(value, 0);
    CHECK(aember_json_count(array) == 6);
    CHECK(aember_json_integer(aember_json_at(array, 0), 0) == 1);
    CHECK(aember_json_number(aember_json_at(array, 1), 0) == -2.5);
    CHECK(aember_json_integer(aember_json_at(array, 1), 99) == 99);
    CHECK(aember_json_number(aember_json_at(array, 2), 0) == 300);
    CHECK(aember_json_bool(aember_json_at(array, 3), false));
    CHECK(!aember_json_bool(aember_json_at(array, 4), true));
    CHECK(aember_json_is_null(aember_json_at(array, 5)) && aember_json_at(array, 5) != NULL);
    CHECK(aember_json_at(array, 6) == NULL);
    CHECK(strcmp(aember_json_get_string(aember_json_get(value, "b"), "c"), "d") == 0);
    CHECK(strcmp(aember_json_key_at(value, 1), "b") == 0);
    // Lookups through what isn't there
    CHECK(aember_json_get_string(aember_json_get(aember_json_get(value, "x"), "y"), "z") == NULL);
    CHECK(aember_json_get(array, "a") == NULL);
    CHECK(aember_json_string(array) == NULL);
    aember_json_free(value);

    value = parse("\"tab\\t quote\\\" slash\\/ \\u00e9 \\ud83d\\ude00 \\ud800 nul\\u0000end\"");
    const char *text = aember_json_string(value);
    CHECK(text != NULL && strncmp(text, "tab\t quote\" slash/ \xC3\xA9 \xF0\x9F\x98\x80 \xEF\xBF\xBD nul", 31) == 0);
    CHECK(aember_json_string_length(value) == 38);
    aember_json_free(value);

    value = parse("[0, -0, 9223372036854775807, -9223372036854775808, 12345678901234567890, 1.5e-3, 0.000001, 1e400, 0e400]");
    CHECK(aember_json_integer(aember_json_at(value, 2), 0) == INT64_MAX);
    CHECK(aember_json_integer(aember_json_at(value, 3), 0) == INT64_MIN);
    CHECK(aember_json_integer(aember_json_at(value, 4), -1) == -1);
    CHECK(aember_json_number(aember_json_at(value, 4), 0) > 1.2e19);
    CHECK(aember_json_number(aember_json_at(value, 5), 0) > 0.00149 && aember_json_number(aember_json_at(value, 5), 0) < 0.00151);
    CHECK(aember_json_number(aember_json_at(value, 6), 0) > 0.00000099 && aember_json_number(aember_json_at(value, 6), 0) < 0.00000101);
    CHECK(aember_json_number(aember_json_at(value, 8), 1) == 0);
    aember_json_free(value);

    CHECK(parses("[]") && parses("{}") && parses("0") && parses("\"\"") && parses(" null "));
    CHECK(!parses(""));
    CHECK(!parses("[1,]"));
    CHECK(!parses("{\"a\":1,}"));
    CHECK(!parses("{a:1}"));
    CHECK(!parses("01"));
    CHECK(!parses("1."));
    CHECK(!parses("-"));
    CHECK(!parses("1e"));
    CHECK(!parses("[1] 2"));
    CHECK(!parses("\"unterminated"));
    CHECK(!parses("\"bad \\x escape\""));
    CHECK(!parses("\"\\u12\""));
    CHECK(!parses("\"raw\nnewline\""));
    CHECK(!parses("tru"));
    CHECK(!parses("nul"));
    CHECK(aember_json_parse(NULL, 0) == NULL);

    // Nesting past the limit is refused, at the limit taken
    char deep[AEMBER_JSON_MAX_DEPTH * 2 + 3];
    for (int depth = 0; depth < 2; depth++) {
        size_t count = AEMBER_JSON_MAX_DEPTH + (size_t)depth;
        memset(deep, '[', count);
        memset(deep + count, ']', count);
        deep[count * 2] = '\0';
        CHECK(parses(deep) == (depth == 0));
    }

    aember_json_t *a = parse("{\"x\": [1, {\"y\": null}], \"z\": \"s\"}");
    aember_json_t *b = parse("{\"z\": \"s\", \"x\": [1.0, {\"y\": null}]}");
    aember_json_t *c = parse("{\"z\": \"s\", \"x\": [1, {\"y\": false}]}");
    CHECK(aember_json_equal(a, b));
    CHECK(!aember_json_equal(a, c));
    CHECK(aember_json_equal(NULL, NULL));
    aember_json_free(a);
    aember_json_free(b);
    aember_json_free(c);
}

static void test_writing(void) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "name", "line\nbreak \"quoted\" \x01 \xC3\xA9 \xFF bad");
    aember_json_field_string(&writer, "missing", NULL);
    aember_json_field_integer(&writer, "count", -42);
    aember_json_field_bool(&writer, "yes", true);
    aember_json_key(&writer, "number");
    aember_json_number_value(&writer, 0.5);
    aember_json_key(&writer, "infinite");
    aember_json_number_value(&writer, 1e308 * 10);
    static const char *const list[] = {"a", "b", NULL};
    aember_json_field_strings(&writer, "list", list);
    aember_json_field_strings(&writer, "empty", NULL);
    aember_json_key(&writer, "nested");
    aember_json_begin_array(&writer);
    aember_json_begin_array(&writer);
    aember_json_end_array(&writer);
    aember_json_null_value(&writer);
    aember_json_string_bytes(&writer, "a\0b", 3);
    aember_json_end_array(&writer);
    aember_json_end_object(&writer);
    size_t length = 0;
    const char *text = aember_json_writer_text(&writer, &length);
    const char *expected = "{\"name\":\"line\\nbreak \\\"quoted\\\" \\u0001 \xC3\xA9 \xEF\xBF\xBD bad\",\"count\":-42,\"yes\":true,\"number\":0.5,\"infinite\":null,\"list\":[\"a\",\"b\"],\"empty\":[],\"nested\":[[],null,\"a\\u0000b\"]}";
    CHECK(text != NULL && strcmp(text, expected) == 0);
    if (text != NULL && strcmp(text, expected) != 0) {
        fprintf(stderr, "  wrote %s\n", text);
    }
    CHECK(length == strlen(expected));
    // What was written parses back
    aember_json_t *value = aember_json_parse(text, length);
    CHECK(value != NULL && aember_json_string_length(aember_json_at(aember_json_get(value, "nested"), 2)) == 3);
    aember_json_free(value);
    aember_json_writer_free(&writer);

    // Misuse fails the writer
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_string_value(&writer, "no key");
    aember_json_end_object(&writer);
    CHECK(aember_json_writer_text(&writer, NULL) == NULL);
    aember_json_writer_free(&writer);
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    CHECK(aember_json_writer_text(&writer, NULL) == NULL);
    aember_json_end_object(&writer);
    CHECK(aember_json_writer_text(&writer, NULL) == NULL);
    aember_json_writer_free(&writer);
    aember_json_writer_init(&writer);
    aember_json_null_value(&writer);
    aember_json_null_value(&writer);
    CHECK(aember_json_writer_text(&writer, NULL) == NULL);
    aember_json_writer_free(&writer);
    aember_json_writer_init(&writer);
    aember_json_key(&writer, "outside");
    CHECK(aember_json_writer_text(&writer, NULL) == NULL);
    aember_json_writer_free(&writer);
    aember_json_writer_init(&writer);
    CHECK(aember_json_writer_text(&writer, NULL) == NULL);
    aember_json_writer_free(&writer);

    char *round = rewrite("{\"a\":[1,2.25,-3,true,null,{\"b\":\"\\u00e9\"}],\"c\":{}}");
    CHECK(round != NULL && strcmp(round, "{\"a\":[1,2.25,-3,true,null,{\"b\":\"\xC3\xA9\"}],\"c\":{}}") == 0);
    free(round);
}

/// @brief Numbers don't follow a locale's decimal comma.
static void test_locale(void) {
    static const char *const locales[] = {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", NULL};
    bool set = false;
    for (size_t index = 0; locales[index] != NULL && !set; index++) {
        set = setlocale(LC_NUMERIC, locales[index]) != NULL;
    }
    aember_json_t *value = parse("1.5");
    CHECK(aember_json_number(value, 0) == 1.5);
    aember_json_free(value);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_number_value(&writer, 2.5);
    CHECK(strcmp(aember_json_writer_text(&writer, NULL), "2.5") == 0);
    aember_json_writer_free(&writer);
    setlocale(LC_NUMERIC, "C");
}

/// @brief What replies reach a host.
static char last_reply[256];

static void reply(aember_call_t *call, const char *json, size_t length) {
    (void)call;
    snprintf(last_reply, sizeof(last_reply), "%.*s", (int)length, json);
}

static void test_replies(void) {
    aember_host_t host = {.reply = reply};
    aember_call_t call = {.host = &host, .input = "{\"x\":1}", .input_length = 7};
    aember_json_t *input = aember_json_parse_input(&call);
    CHECK(aember_json_integer(aember_json_get(input, "x"), 0) == 1);
    aember_json_free(input);
    CHECK(aember_reply_null(&call) == AEMBER_OK && strcmp(last_reply, "null") == 0);
    CHECK(aember_reply_error(&call, AEMBER_NOT_FOUND, "missing", "Not \"there\"") == AEMBER_NOT_FOUND);
    CHECK(strcmp(last_reply, "{\"error\":\"missing\",\"message\":\"Not \\\"there\\\"\"}") == 0);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    CHECK(aember_json_reply(&call, &writer, AEMBER_OK) == AEMBER_FAILED);
    CHECK(strstr(last_reply, "\"error\":\"failed\"") != NULL);
    aember_json_writer_init(&writer);
    aember_json_bool_value(&writer, false);
    CHECK(aember_json_reply(&call, &writer, AEMBER_OK) == AEMBER_OK && strcmp(last_reply, "false") == 0);
}

int main(void) {
    test_parsing();
    test_writing();
    test_locale();
    test_replies();
    printf("json_test: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
