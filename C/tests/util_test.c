/**
    @file util_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for aember_util.c's text, lists, paths and environment
    files.
    @details
    What goes through a host (files, tools, processes) is tested by the
    packs that use it, in a host.
*/

#include "aember_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(condition) check((condition), #condition, __LINE__)

static void check(bool condition, const char *text, int line) {
    if (!condition) {
        fprintf(stderr, "util_test.c:%d: failed: %s\n", line, text);
        failures++;
    }
}

static bool same(const char *a, const char *b) {
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}

static void test_buffer(void) {
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    char *empty = aember_buffer_take(&buffer);
    CHECK(same(empty, ""));
    free(empty);
    aember_buffer_append_string(&buffer, "one");
    aember_buffer_append(&buffer, " two", 4);
    for (int i = 0; i < 100; i++) {
        aember_buffer_appendf(&buffer, " %d", i);
    }
    CHECK(aember_has_prefix(buffer.data, "one two 0 1 2"));
    CHECK(aember_has_suffix(buffer.data, " 98 99"));
    CHECK(strlen(buffer.data) == buffer.length);
    char *text = aember_buffer_take(&buffer);
    CHECK(buffer.data == NULL && buffer.length == 0);
    free(text);
    aember_buffer_free(&buffer);

    char *formatted = aember_format("%s-%d", "a", 7);
    CHECK(same(formatted, "a-7"));
    free(formatted);
    char *copy = aember_copy("abcdef", 3);
    CHECK(same(copy, "abc"));
    free(copy);
    CHECK(aember_has_prefix("abc", "") && !aember_has_prefix("ab", "abc"));
    CHECK(aember_has_suffix("main.c", ".c") && !aember_has_suffix("c", ".c"));
}

static void test_strings(void) {
    aember_strings_t list;
    aember_strings_init(&list);
    CHECK(aember_strings_list(&list)[0] == NULL);
    for (int i = 0; i < 20; i++) {
        aember_strings_add_owned(&list, aember_format("item%d", i));
    }
    CHECK(list.count == 20 && aember_strings_list(&list)[20] == NULL);
    CHECK(aember_strings_contains(&list, "item19") && !aember_strings_contains(&list, "item20"));
    aember_strings_free(&list);

    CHECK(aember_split_words("  gcc\t-c  main.c -o main.o ", &list));
    CHECK(list.count == 5 && same(list.items[0], "gcc") && same(list.items[2], "main.c") && same(list.items[4], "main.o"));
    aember_strings_free(&list);
    CHECK(aember_split_words("", &list) && list.count == 0);
    aember_strings_free(&list);
}

static void test_paths(void) {
    char *path = aember_path_join("/project/", "src/main.c");
    CHECK(same(path, "/project/src/main.c"));
    free(path);
    path = aember_path_join("/project", "/abs/file");
    CHECK(same(path, "/abs/file"));
    free(path);
    path = aember_path_join("/", "x");
    CHECK(same(path, "/x"));
    free(path);
    path = aember_path_join(NULL, "x");
    CHECK(same(path, "x"));
    free(path);
}

static void test_environment(void) {
    aember_strings_t environment;
    aember_strings_init(&environment);
    CHECK(aember_parse_environment("# comment\n\nCC=clang\r\n  CFLAGS=\"-O2 -g\"\nQUOTED='x'\nNOEQUALS\nCC=gcc\nODD=\"\n", &environment));
    CHECK(environment.count == 4);
    CHECK(same(environment.items[0], "CC=gcc"));
    CHECK(same(environment.items[1], "CFLAGS=-O2 -g"));
    CHECK(same(environment.items[2], "QUOTED=x"));
    CHECK(same(environment.items[3], "ODD=\""));
    CHECK(aember_environment_set(&environment, "LC_ALL", "C") && same(environment.items[4], "LC_ALL=C"));
    CHECK(aember_environment_set(&environment, "QUOTED", "y") && same(environment.items[2], "QUOTED=y") && environment.count == 5);
    aember_strings_free(&environment);

    CHECK(aember_is_environment_name("Debug") && aember_is_environment_name("asan-1.2_x"));
    CHECK(!aember_is_environment_name("") && !aember_is_environment_name(".hidden") && !aember_is_environment_name("a/b") && !aember_is_environment_name("a b"));
}

int main(void) {
    test_buffer();
    test_strings();
    test_paths();
    test_environment();
    if (failures > 0) {
        fprintf(stderr, "util_test: %d failed\n", failures);
        return 1;
    }
    printf("util_test: passed\n");
    return 0;
}
