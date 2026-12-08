/**
    @file test_support.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief What the Rust pack's tests share: checks, fixtures and JSON.
    @details
    A CHECK macro that prints the file and line of each failure and counts
    it, reading the Swift pack's saved output from ../Tests/Fixtures (or
    the folder given as a test's first argument), and reading what a JSON
    writer wrote back as a tree.
*/

#ifndef TEST_SUPPORT_H
#define TEST_SUPPORT_H

#include "aember_json.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef FIXTURES
#define FIXTURES "../Tests/Fixtures"
#endif

/// How many checks ran, and how many failed
static int checks = 0;
static int failures = 0;

/// The folder the fixtures are read from
static const char *fixtures_folder = FIXTURES;

#define CHECK(condition) check((condition), #condition, __FILE__, __LINE__)

/// @brief Counts a check, printing it when it failed.
static inline void check(bool condition, const char *text, const char *file, int line) {
    checks++;
    if (!condition) {
        fprintf(stderr, "%s:%d: check failed: %s\n", file, line, text);
        failures++;
    }
}

/// @brief Takes the fixtures' folder from the arguments, when given.
static inline void use_arguments(int argc, char **argv) {
    if (argc > 1) {
        fixtures_folder = argv[1];
    }
}

/// @brief Prints the count and gives the exit status.
static inline int finish(const char *name) {
    printf("%s: %d checks, %d failed\n", name, checks, failures);
    return failures == 0 ? 0 : 1;
}

/// @brief Whether two strings are equal, neither NULL.
static inline bool same(const char *a, const char *b) {
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}

/// @brief Reads a fixture.
/// @param name Its file name
/// @param length Set to its length, when not NULL
/// @return Its text, NUL-terminated, to free; aborts when missing
static inline char *read_fixture(const char *name, size_t *length) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/%s", fixtures_folder, name);
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "Can't read %s; pass the Fixtures folder as the first argument.\n", path);
        exit(2);
    }
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    char *text = malloc((size_t)size + 1);
    size_t read = text != NULL ? fread(text, 1, (size_t)size, file) : 0;
    fclose(file);
    if (text == NULL || read != (size_t)size) {
        exit(2);
    }
    text[size] = '\0';
    if (length != NULL) {
        *length = (size_t)size;
    }
    return text;
}

/// @brief Parses a fixture as JSON.
static inline aember_json_t *fixture_json(const char *name) {
    size_t length = 0;
    char *text = read_fixture(name, &length);
    aember_json_t *value = aember_json_parse(text, length);
    free(text);
    return value;
}

/// @brief Parses what a writer wrote, and frees the writer.
/// @return The value, or NULL when the writer failed
static inline aember_json_t *written(aember_json_writer_t *writer) {
    size_t length = 0;
    const char *text = aember_json_writer_text(writer, &length);
    aember_json_t *value = text != NULL ? aember_json_parse(text, length) : NULL;
    aember_json_writer_free(writer);
    return value;
}

/// @brief Parses JSON text written in a test.
static inline aember_json_t *json(const char *text) {
    return aember_json_parse(text, strlen(text));
}

/// @brief Whether a JSON array is exactly the NULL-ended strings.
static inline bool strings_are(const aember_json_t *array, const char *const *expected) {
    size_t count = 0;
    while (expected[count] != NULL) {
        count++;
    }
    if (aember_json_type(array) != AEMBER_JSON_ARRAY || aember_json_count(array) != count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!same(aember_json_string(aember_json_at(array, i)), expected[i])) {
            return false;
        }
    }
    return true;
}

/// @brief Whether each object of an array has the NULL-ended strings at a
/// key, in order; an expected NULL is written "(null)" and means absent.
static inline bool fields_are(const aember_json_t *array, const char *key, const char *const *expected) {
    size_t count = 0;
    while (expected[count] != NULL) {
        count++;
    }
    if (aember_json_count(array) != count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        const char *value = aember_json_get_string(aember_json_at(array, i), key);
        if (strcmp(expected[i], "(null)") == 0 ? value != NULL : !same(value, expected[i])) {
            return false;
        }
    }
    return true;
}

/// @brief The first object of an array whose string at a key is a value.
static inline const aember_json_t *find_by(const aember_json_t *array, const char *key, const char *value) {
    for (size_t i = 0; i < aember_json_count(array); i++) {
        if (same(aember_json_get_string(aember_json_at(array, i), key), value)) {
            return aember_json_at(array, i);
        }
    }
    return NULL;
}

/// @brief A path's last component.
static inline const char *last_path_component(const char *path) {
    const char *slash = path != NULL ? strrchr(path, '/') : NULL;
    return slash != NULL ? slash + 1 : path;
}

#endif
