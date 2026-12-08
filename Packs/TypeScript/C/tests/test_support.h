/**
    @file test_support.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief What the TypeScript pack's tests share: checks, fixtures, JSON
    and graph queries.
    @details
    A CHECK macro that prints the file and line of each failure and counts
    it, reading the Swift pack's saved output from ../Tests/Fixtures (or
    the folder given as a test's first argument), reading what a JSON
    writer wrote back as a tree, and the graph queries the Swift tests
    used (a package by id, its children, the indirect packages, what
    requires a package), on a graph's JSON.
*/

#ifndef TEST_SUPPORT_H
#define TEST_SUPPORT_H

#include "aember_json.h"
#include "aember_util.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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
/// @return Its text, NUL-terminated, to free; exits when missing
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

/// @brief Whether a JSON array is exactly the NULL-ended strings; an
/// expected "(null)" means null there.
static inline bool strings_are(const aember_json_t *array, const char *const *expected) {
    size_t count = 0;
    while (expected[count] != NULL) {
        count++;
    }
    if (aember_json_type(array) != AEMBER_JSON_ARRAY || aember_json_count(array) != count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        const aember_json_t *item = aember_json_at(array, i);
        if (strcmp(expected[i], "(null)") == 0 ? !aember_json_is_null(item) : !same(aember_json_string(item), expected[i])) {
            return false;
        }
    }
    return true;
}

/// @brief Whether each object of an array has the NULL-ended strings at a
/// key, in order; an expected "(null)" means absent or null.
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

/// @brief Whether a JSON array holds a string.
static inline bool contains_string(const aember_json_t *array, const char *value) {
    for (size_t i = 0; i < aember_json_count(array); i++) {
        if (same(aember_json_string(aember_json_at(array, i)), value)) {
            return true;
        }
    }
    return false;
}

// MARK: - Graphs

/// @brief A package of a graph, by id.
static inline const aember_json_t *graph_package(const aember_json_t *graph, const char *id) {
    return find_by(aember_json_get(graph, "packages"), "id", id);
}

/// @brief A member of a graph, by path.
static inline const aember_json_t *graph_member(const aember_json_t *graph, const char *path) {
    return find_by(aember_json_get(graph, "members"), "path", path);
}

/// @brief A dependency of a graph or member, by name.
static inline const aember_json_t *dependency_named(const aember_json_t *owner, const char *name) {
    return find_by(aember_json_get(owner, "dependencies"), "name", name);
}

/// @brief A package's source: its type, and its value or NULL.
static inline bool source_is(const aember_json_t *package, const char *type, const char *value) {
    const aember_json_t *source = aember_json_get(package, "source");
    const char *found = aember_json_get_string(source, "value");
    return same(aember_json_get_string(source, "type"), type) && (value == NULL ? found == NULL : same(found, value));
}

/// @brief A dependency's rule: its type and value.
static inline bool rule_is(const aember_json_t *dependency, const char *type, const char *value) {
    const aember_json_t *rule = aember_json_get(dependency, "rule");
    return same(aember_json_get_string(rule, "type"), type) && same(aember_json_get_string(rule, "value"), value);
}

/// @brief Whether a string is in a NULL-ended list.
static inline bool listed(const char *const *list, size_t count, const char *value) {
    for (size_t i = 0; i < count; i++) {
        if (same(list[i], value)) {
            return true;
        }
    }
    return false;
}

/// @brief The ids of a package's dependencies that are in the graph, as
/// a field of names or ids.
/// @param graph The graph
/// @param id The package
/// @param key "id" or "name"
/// @param result Gets them
static inline void children_of(const aember_json_t *graph, const char *id, const char *key, aember_strings_t *result) {
    const aember_json_t *dependencies = aember_json_get(graph_package(graph, id), "dependencies");
    for (size_t i = 0; i < aember_json_count(dependencies); i++) {
        const aember_json_t *child = graph_package(graph, aember_json_string(aember_json_at(dependencies, i)));
        if (child != NULL) {
            aember_strings_add(result, aember_json_get_string(child, key));
        }
    }
}

/// @brief Whether a NULL-ended list of strings is exactly another.
static inline bool strings_equal_list(const char *const *list, const char *const *expected) {
    size_t i = 0;
    for (; list[i] != NULL && expected[i] != NULL; i++) {
        if (!same(list[i], expected[i])) {
            return false;
        }
    }
    return list[i] == NULL && expected[i] == NULL;
}

/// @brief Whether a list of strings is exactly the NULL-ended strings.
static inline bool list_is(const aember_strings_t *list, const char *const *expected) {
    size_t count = 0;
    while (expected[count] != NULL) {
        count++;
    }
    if (list->count != count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!same(list->items[i], expected[i])) {
            return false;
        }
    }
    return true;
}

/// @brief Whether a package's children are exactly the NULL-ended
/// strings, by a field.
static inline bool children_are(const aember_json_t *graph, const char *id, const char *key, const char *const *expected) {
    aember_strings_t result;
    aember_strings_init(&result);
    children_of(graph, id, key, &result);
    bool equal = list_is(&result, expected);
    aember_strings_free(&result);
    return equal;
}

/// @brief Adds the resolved ids of dependencies to a list.
static inline void add_resolved(const aember_json_t *dependencies, aember_strings_t *ids) {
    for (size_t i = 0; i < aember_json_count(dependencies); i++) {
        const char *id = aember_json_get_string(aember_json_at(dependencies, i), "resolvedID");
        if (id != NULL) {
            aember_strings_add(ids, id);
        }
    }
}

/// @brief Orders packages by name, ignoring case, then by version.
static inline int compare_packages(const void *a, const void *b) {
    const aember_json_t *left = *(const aember_json_t *const *)a;
    const aember_json_t *right = *(const aember_json_t *const *)b;
    const char *left_name = aember_json_get_string(left, "name");
    const char *right_name = aember_json_get_string(right, "name");
    int order = strcasecmp(left_name != NULL ? left_name : "", right_name != NULL ? right_name : "");
    if (order != 0) {
        return order;
    }
    const char *left_version = aember_json_get_string(left, "version");
    const char *right_version = aember_json_get_string(right, "version");
    return strcmp(left_version != NULL ? left_version : "", right_version != NULL ? right_version : "");
}

/// @brief The indirect packages' values at a key: packages no direct
/// dependency of the root or a member, nor a member, is; sorted by name,
/// then version.
static inline void indirect_packages(const aember_json_t *graph, const char *key, aember_strings_t *result) {
    aember_strings_t direct;
    aember_strings_init(&direct);
    add_resolved(aember_json_get(graph, "dependencies"), &direct);
    const aember_json_t *members = aember_json_get(graph, "members");
    for (size_t i = 0; i < aember_json_count(members); i++) {
        add_resolved(aember_json_get(aember_json_at(members, i), "dependencies"), &direct);
        const char *id = aember_json_get_string(aember_json_at(members, i), "packageID");
        if (id != NULL) {
            aember_strings_add(&direct, id);
        }
    }
    const aember_json_t *packages = aember_json_get(graph, "packages");
    size_t count = aember_json_count(packages);
    const aember_json_t **sorted = calloc(count + 1, sizeof(aember_json_t *));
    size_t kept = 0;
    for (size_t i = 0; i < count; i++) {
        if (!aember_strings_contains(&direct, aember_json_get_string(aember_json_at(packages, i), "id"))) {
            sorted[kept++] = aember_json_at(packages, i);
        }
    }
    qsort(sorted, kept, sizeof(aember_json_t *), compare_packages);
    for (size_t i = 0; i < kept; i++) {
        const char *value = aember_json_get_string(sorted[i], key);
        aember_strings_add(result, value != NULL ? value : "");
    }
    free(sorted);
    aember_strings_free(&direct);
}

/// @brief Whether the indirect packages' values at a key are exactly the
/// NULL-ended strings.
static inline bool indirect_are(const aember_json_t *graph, const char *key, const char *const *expected) {
    aember_strings_t result;
    aember_strings_init(&result);
    indirect_packages(graph, key, &result);
    bool equal = list_is(&result, expected);
    aember_strings_free(&result);
    return equal;
}

/// @brief The names of what requires a package: the root when a direct
/// dependency, then the members and packages that depend on it, sorted.
static inline void required_by(const aember_json_t *graph, const char *id, aember_strings_t *names) {
    aember_strings_t direct;
    aember_strings_init(&direct);
    add_resolved(aember_json_get(graph, "dependencies"), &direct);
    if (aember_strings_contains(&direct, id)) {
        aember_strings_add(names, aember_json_get_string(graph, "rootName"));
    }
    aember_strings_t others;
    aember_strings_init(&others);
    aember_strings_t member_ids;
    aember_strings_init(&member_ids);
    const aember_json_t *members = aember_json_get(graph, "members");
    for (size_t i = 0; i < aember_json_count(members); i++) {
        const aember_json_t *member = aember_json_at(members, i);
        if (find_by(aember_json_get(member, "dependencies"), "resolvedID", id) != NULL) {
            aember_strings_add(&others, aember_json_get_string(member, "name"));
        }
        const char *package_id = aember_json_get_string(member, "packageID");
        if (package_id != NULL) {
            aember_strings_add(&member_ids, package_id);
        }
    }
    if (aember_json_bool(aember_json_get(graph, "hasEdges"), false)) {
        const aember_json_t *packages = aember_json_get(graph, "packages");
        for (size_t i = 0; i < aember_json_count(packages); i++) {
            const aember_json_t *package = aember_json_at(packages, i);
            if (contains_string(aember_json_get(package, "dependencies"), id) && !aember_strings_contains(&member_ids, aember_json_get_string(package, "id"))) {
                aember_strings_add(&others, aember_json_get_string(package, "name"));
            }
        }
    }
    // Sorted, ignoring case, without repeats
    for (size_t i = 1; i < others.count; i++) {
        for (size_t j = i; j > 0 && strcasecmp(others.items[j - 1], others.items[j]) > 0; j--) {
            char *swap = others.items[j - 1];
            others.items[j - 1] = others.items[j];
            others.items[j] = swap;
        }
    }
    for (size_t i = 0; i < others.count; i++) {
        if (!aember_strings_contains(names, others.items[i])) {
            aember_strings_add(names, others.items[i]);
        }
    }
    aember_strings_free(&member_ids);
    aember_strings_free(&others);
    aember_strings_free(&direct);
}

#endif
