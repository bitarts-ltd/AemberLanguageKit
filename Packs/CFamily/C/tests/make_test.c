/**
    @file make_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for make_database.c: the database parser, the implicit
    rule resolver, the variable expander and the command filter.
    @details
    The cases of the Swift pack's Make tests (MakeDatabaseParserTests,
    MakeImplicitRuleResolverTests, MakeVariableExpanderTests and
    MakeCommandFilterTests), with the same inputs and expectations.
    Running make itself is cfamily_pack.c's, so the Swift tests that run
    a fake make are covered here only for parsing what it prints.
*/

#include "make_database.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks = 0;
static int failures = 0;

#define CHECK(condition) check((condition), #condition, __FILE__, __LINE__)

static void check(bool condition, const char *text, const char *file, int line) {
    checks++;
    if (!condition) {
        fprintf(stderr, "%s:%d: check failed: %s\n", file, line, text);
        failures++;
    }
}

/// @brief Whether two strings are equal, neither NULL.
static bool same(const char *a, const char *b) {
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}

/// @brief Whether a list holds exactly the NULL-ended expected strings.
static bool strings_are(const aember_strings_t *list, const char *const *expected) {
    size_t count = 0;
    while (expected[count] != NULL) {
        count++;
    }
    if (list->count != count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (strcmp(list->items[i], expected[i]) != 0) {
            return false;
        }
    }
    return true;
}

/// @brief Whether rules' targets are exactly the NULL-ended expected ones.
static bool targets_are(const make_rules_t *rules, const char *const *expected) {
    size_t count = 0;
    while (expected[count] != NULL) {
        count++;
    }
    if (rules->count != count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (strcmp(rules->items[i].target, expected[i]) != 0) {
            return false;
        }
    }
    return true;
}

/// @brief A database with nothing in it, as Swift's MakeDatabase.empty.
static const make_database_t empty_database;

/// @brief Parses output and gives its first database, or an empty one,
/// as Swift's parseOutput.
static const make_database_t *parse_first(const char *output, make_databases_t *databases) {
    bool parsed = make_parse_databases(output, databases);
    CHECK(parsed);
    return parsed && databases->count > 0 ? &databases->items[0] : &empty_database;
}

// MARK: - Parser

/// Trimmed GNU Make 3.81 database for a Makefile with an explicit compile
/// rule (a.o), a link rule (app), a phony target (all), an object built by
/// the built-in %.o: %.c rule (b.o), and a canceled pattern rule (%.out)
static const char fixture_output[] = "# GNU Make 3.81\n# Copyright (C) 2006  Free Software Foundation, Inc.\n\n# Make data base, printed on Mon Oct 26 08:55:56 2026\n\n# Variables\n\n# automatic\n<D = $(patsubst %/,%,$(dir $<))\n# makefile (from `Makefile', line 1)\nCC = clang\n# default\nOUTPUT_OPTION = -o $@\n# default\nCOMPILE.c = $(CC) $(CFLAGS) $(CPPFLAGS) $(TARGET_ARCH) -c\n# makefile (from `Makefile', line 2)\nCFLAGS := -O2 -Wall\n# makefile (from `Makefile', line 3)\nOBJS = a.o b.o\n# environment\n_ = /usr/bin/make\n# variable set hash-table stats:\n# Load=167/1024=16%, Rehash=0, Collisions=7/200=4%\n\n# Directories\n\n# . (device 16777230, inode 123): 4 files, no impossibilities.\n\n# Implicit Rules\n\n%.out:\n\n%.o: %.c\n#  commands to execute (built-in):\n\t$(COMPILE.c) $(OUTPUT_OPTION) $<\n\n# 93 implicit rules, 5 (5.4%) terminal.\n\n# Files\n\n# Not a target:\n.web.p:\n#  Implicit rule search has not been done.\n#  commands to execute (built-in):\n\t$(TANGLE) $<\n\na.o: a.c a.h\n#  Implicit rule search has not been done.\n#  File does not exist.\n# variable set hash-table stats:\n# Load=0/32=0%, Rehash=0, Collisions=0/0=0%\n#  commands to execute (from `Makefile', line 8):\n\t$(CC) $(CFLAGS) -c $< -o $@\n\t\n\nall: app\n#  Phony target (prerequisite of .PHONY).\n#  Implicit rule search has not been done.\n\napp: $(OBJS)\n#  Implicit rule search has not been done.\n#  commands to execute (from `Makefile', line 6):\n\t$(CC) -o $@ $^\n\nb.o: b.c\n#  Implicit rule search has been done.\n#  Implicit/static pattern stem: `b'\n# automatic\n# @ := b.o\n# automatic\n# < := b.c\n#  commands to execute (built-in):\n\t$(COMPILE.c) $(OUTPUT_OPTION) $<\n\n# Not a target:\n.PHONY: all\n#  Implicit rule search has not been done.\n\n# Finished Make data base on Mon Oct 26 08:55:56 2026\n\nignored: after.c\n\tclang -c after.c";

/// @brief Variables from the variables section are collected.
static void test_parses_variables(void) {
    make_databases_t databases;
    const make_database_t *database = parse_first(fixture_output, &databases);
    CHECK(same(make_variable(database, "CC"), "clang"));
    CHECK(same(make_variable(database, "CFLAGS"), "-O2 -Wall"));
    CHECK(same(make_variable(database, "OBJS"), "a.o b.o"));
    CHECK(same(make_variable(database, "OUTPUT_OPTION"), "-o $@"));
    CHECK(same(make_variable(database, "COMPILE.c"), "$(CC) $(CFLAGS) $(CPPFLAGS) $(TARGET_ARCH) -c"));
    CHECK(same(make_variable(database, "_"), "/usr/bin/make"));
    make_databases_free(&databases);
}

/// @brief File entries with commands become rules; suffix rules,
/// implicit rules, and anything after the end marker are not.
static void test_parses_rules_with_commands(void) {
    make_databases_t databases;
    const make_rules_t *rules = &parse_first(fixture_output, &databases)->rules;
    CHECK(targets_are(rules, (const char *[]){"a.o", "app", "b.o", NULL}));
    if (rules->count == 3) {
        const make_rule_t *compile = &rules->items[0];
        CHECK(strings_are(&compile->dependencies, (const char *[]){"a.c", "a.h", NULL}));
        CHECK(strings_are(&compile->commands, (const char *[]){"$(CC) $(CFLAGS) -c $< -o $@", NULL}));
        const make_rule_t *link = &rules->items[1];
        CHECK(strings_are(&link->dependencies, (const char *[]){"$(OBJS)", NULL}));
        CHECK(strings_are(&link->commands, (const char *[]){"$(CC) -o $@ $^", NULL}));
        const make_rule_t *implicit = &rules->items[2];
        CHECK(strings_are(&implicit->commands, (const char *[]){"$(COMPILE.c) $(OUTPUT_OPTION) $<", NULL}));
    }
    make_databases_free(&databases);
}

/// @brief Pattern rules with commands come from the implicit rules
/// section; ones without commands only cancel rules and are dropped.
static void test_parses_pattern_rules(void) {
    make_databases_t databases;
    const make_database_t *database = parse_first(fixture_output, &databases);
    CHECK(database->pattern_rules.count == 1);
    if (database->pattern_rules.count > 0) {
        const make_rule_t *rule = &database->pattern_rules.items[0];
        CHECK(same(rule->target, "%.o"));
        CHECK(strings_are(&rule->dependencies, (const char *[]){"%.c", NULL}));
        CHECK(strings_are(&rule->commands, (const char *[]){"$(COMPILE.c) $(OUTPUT_OPTION) $<", NULL}));
    }
    make_databases_free(&databases);
}

/// @brief File entries without commands are kept apart from rules.
static void test_parses_targets_without_commands(void) {
    make_databases_t databases;
    const make_database_t *database = parse_first(fixture_output, &databases);
    CHECK(database->targets_without_commands.count == 1);
    if (database->targets_without_commands.count > 0) {
        const make_rule_t *all = &database->targets_without_commands.items[0];
        CHECK(same(all->target, "all"));
        CHECK(strings_are(&all->dependencies, (const char *[]){"app", NULL}));
        CHECK(all->commands.count == 0);
    }
    make_databases_free(&databases);
}

/// @brief A command-less entry does not swallow the section header or
/// end marker after it.
static void test_stops_at_headers_after_entries_without_commands(void) {
    const char *output = "# Implicit Rules\n%.o: %.c\n#  commands to execute (built-in):\n\tcc -c $<\n%.s:\n# Files\nb.o: b.h\n# Finished Make data base\nafter.o: after.c\n\tcc -c after.c";
    make_databases_t databases;
    const make_database_t *database = parse_first(output, &databases);
    CHECK(targets_are(&database->pattern_rules, (const char *[]){"%.o", NULL}));
    CHECK(targets_are(&database->targets_without_commands, (const char *[]){"b.o", NULL}));
    CHECK(database->rules.count == 0);
    make_databases_free(&databases);
}

/// @brief Double-colon rules keep their prerequisites.
static void test_parses_double_colon_rules(void) {
    const char *output = "# Implicit Rules\n%:: RCS/%,v\n#  commands to execute (built-in):\n\t$(CHECKOUT,v)";
    make_databases_t databases;
    const make_database_t *database = parse_first(output, &databases);
    CHECK(database->pattern_rules.count > 0);
    if (database->pattern_rules.count > 0) {
        const make_rule_t *rule = &database->pattern_rules.items[0];
        CHECK(same(rule->target, "%"));
        CHECK(strings_are(&rule->dependencies, (const char *[]){"RCS/%,v", NULL}));
    }
    make_databases_free(&databases);
}

/// @brief A rule with several command lines keeps them in order.
static void test_parses_multi_line_commands(void) {
    const char *output = "# Variables\n# Files\ngen.c: gen.y\n#  commands to execute (from 'Makefile', line 3):\n\tbison gen.y\n\tmv gen.tab.c gen.c\n";
    make_databases_t databases;
    const make_rules_t *rules = &parse_first(output, &databases)->rules;
    CHECK(rules->count == 1);
    if (rules->count > 0) {
        const make_rule_t *rule = &rules->items[0];
        CHECK(strings_are(&rule->dependencies, (const char *[]){"gen.y", NULL}));
        CHECK(strings_are(&rule->commands, (const char *[]){"bison gen.y", "mv gen.tab.c gen.c", NULL}));
    }
    make_databases_free(&databases);
}

/// @brief A recursive make's output holds one database per make, each
/// with its own rules and the directory its make ran in; what the makes
/// print between them is not part of any.
static void test_parses_each_database(void) {
    const char *output = "# Make data base, printed on Tue Nov  3 23:07:26 2026\n# Variables\nCURDIR := /work/lib\nCFLAGS = -I../inc\n# Files\nlib.o: lib.c\n#  commands to execute (from `Makefile', line 4):\n\tcc $(CFLAGS) -c $< -o $@\n# Finished Make data base on Tue Nov  3 23:07:26 2026\n\nmake -C app\nstray.o: stray.c\n\tcc -c stray.c\n\n# Make data base, printed on Tue Nov  3 23:07:26 2026\n# Variables\nCURDIR := /work\n# Files\nlib:\n#  commands to execute (from `Makefile', line 9):\n\t$(MAKE) -C $@\n# Finished Make data base on Tue Nov  3 23:07:26 2026";
    make_databases_t databases;
    CHECK(make_parse_databases(output, &databases));
    CHECK(databases.count == 2);
    if (databases.count == 2) {
        const make_database_t *lib = &databases.items[0];
        const make_database_t *top = &databases.items[1];
        CHECK(same(make_variable(lib, "CURDIR"), "/work/lib"));
        CHECK(same(make_variable(lib, "CFLAGS"), "-I../inc"));
        CHECK(targets_are(&lib->rules, (const char *[]){"lib.o", NULL}));
        CHECK(same(make_variable(top, "CURDIR"), "/work"));
        CHECK(make_variable(top, "CFLAGS") == NULL);
        CHECK(targets_are(&top->rules, (const char *[]){"lib", NULL}));
    }
    make_databases_free(&databases);
    const make_database_t *first = parse_first(output, &databases);
    CHECK(same(make_variable(first, "CURDIR"), "/work/lib"));
    make_databases_free(&databases);
}

/// @brief A database that doesn't set CURDIR names no directory.
static void test_database_without_curdir(void) {
    make_databases_t databases;
    const make_database_t *database = parse_first(fixture_output, &databases);
    CHECK(make_variable(database, "CURDIR") == NULL);
    make_databases_free(&databases);
}

/// @brief Output without the expected sections yields nothing.
static void test_empty_or_unstructured_output(void) {
    const char *outputs[] = {"", "make: *** No targets.  Stop.\n", "a.o: a.c\n"};
    for (size_t i = 0; i < sizeof outputs / sizeof outputs[0]; i++) {
        make_databases_t databases;
        const make_database_t *database = parse_first(outputs[i], &databases);
        CHECK(database->names.count == 0);
        CHECK(database->rules.count == 0);
        CHECK(database->pattern_rules.count == 0);
        CHECK(database->targets_without_commands.count == 0);
        make_databases_free(&databases);
    }
}

/// @brief What the fake make of runsMakeWithDatabaseFlags and
/// toleratesExitStatusTwo prints parses to X = 1 alone.
static void test_parses_fake_make_output(void) {
    make_databases_t databases;
    const make_database_t *database = parse_first("# Variables\nX = 1\n# Files\n", &databases);
    CHECK(strings_are(&database->names, (const char *[]){"X", NULL}));
    CHECK(strings_are(&database->values, (const char *[]){"1", NULL}));
    make_databases_free(&databases);
}

/// @brief What the fake make of readsLargeDatabase prints, 4000
/// variables, parses fully.
static void test_parses_large_database(void) {
    aember_buffer_t output;
    aember_buffer_init(&output);
    aember_buffer_append_string(&output, "# Variables\n");
    for (int i = 0; i < 4000; i++) {
        aember_buffer_appendf(&output, "VARIABLE_NUMBER_%04d = some reasonably long value\n", i);
    }
    aember_buffer_append_string(&output, "# Files\n");
    char *text = aember_buffer_take(&output);
    CHECK(text != NULL);
    if (text != NULL) {
        make_databases_t databases;
        const make_database_t *database = parse_first(text, &databases);
        CHECK(database->names.count == 4000);
        CHECK(same(make_variable(database, "VARIABLE_NUMBER_3999"), "some reasonably long value"));
        make_databases_free(&databases);
        free(text);
    }
}

// MARK: - Implicit Rules

/// @brief A rule from a target, NULL-ended prerequisites and one command,
/// or none when command is NULL.
static make_rule_t rule_of(const char *target, const char *const *dependencies, const char *command) {
    make_rule_t rule;
    rule.target = aember_copy(target, strlen(target));
    aember_strings_init(&rule.dependencies);
    aember_strings_init(&rule.commands);
    for (size_t i = 0; dependencies[i] != NULL; i++) {
        aember_strings_add(&rule.dependencies, dependencies[i]);
    }
    if (command != NULL) {
        aember_strings_add(&rule.commands, command);
    }
    return rule;
}

/// @brief A database with only pattern rules, as Swift's
/// MakeImplicitRuleResolver(patternRules:).
static make_database_t database_of(make_rule_t *rules, size_t count) {
    make_database_t database;
    memset(&database, 0, sizeof database);
    aember_strings_init(&database.names);
    aember_strings_init(&database.values);
    database.pattern_rules.items = malloc(count * sizeof(make_rule_t));
    memcpy(database.pattern_rules.items, rules, count * sizeof(make_rule_t));
    database.pattern_rules.count = count;
    database.pattern_rules.capacity = count;
    return database;
}

/// @brief Frees a database made by database_of.
static void database_of_free(make_database_t *database) {
    for (size_t i = 0; i < database->pattern_rules.count; i++) {
        make_rule_free(&database->pattern_rules.items[i]);
    }
    free(database->pattern_rules.items);
    aember_strings_free(&database->names);
    aember_strings_free(&database->values);
}

/// @brief Whether a path is in the NULL-ended list given as context.
static bool exists_in(const char *path, void *context) {
    const char *const *files = context;
    for (size_t i = 0; files[i] != NULL; i++) {
        if (strcmp(files[i], path) == 0) {
            return true;
        }
    }
    return false;
}

/// @brief Matching splits off the directory only for patterns without a
/// slash.
static void test_matches(void) {
    static const char *const cases[][4] = {{"a.o", "%.o", "", "a"}, {"src/a.o", "%.o", "src/", "a"}, {"src/sub/liba.o", "lib%.o", "src/sub/", "a"}, {"obj/x/a.o", "obj/%.o", "", "x/a"}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char *directory = NULL;
        char *stem = NULL;
        CHECK(make_match(cases[i][0], cases[i][1], &directory, &stem));
        CHECK(same(directory, cases[i][2]));
        CHECK(same(stem, cases[i][3]));
        free(directory);
        free(stem);
    }
}

/// @brief Names that differ in prefix or suffix, would leave an empty
/// stem, or patterns without % do not match.
static void test_does_not_match(void) {
    static const char *const cases[][2] = {{"a.c", "%.o"}, {"src/a.o", "obj/%.o"}, {"a.o", "lib%.o"}, {".o", "%.o"}, {"lib.o", "lib%.o"}, {"a.o", "a.o"}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char *directory = NULL;
        char *stem = NULL;
        CHECK(!make_match(cases[i][0], cases[i][1], &directory, &stem));
        CHECK(directory == NULL && stem == NULL);
        free(directory);
        free(stem);
    }
}

/// @brief The directory goes in front of instantiated prerequisites;
/// literal prerequisites are unchanged. The C port's instantiation is
/// private, so a match of src/ and a (src/a.o against %.o) instantiates
/// through the candidates.
static void test_instantiates_prerequisites(void) {
    make_rule_t rules[] = {rule_of("%.o", (const char *[]){"lib%.c", "config.h", NULL}, "c")};
    make_database_t database = database_of(rules, 1);
    make_rule_t target = rule_of("src/a.o", (const char *[]){NULL}, NULL);
    aember_strings_t candidates;
    aember_strings_init(&candidates);
    CHECK(make_prerequisite_candidates(&database, &target, &candidates));
    CHECK(strings_are(&candidates, (const char *[]){"src/liba.c", "config.h", NULL}));
    aember_strings_free(&candidates);
    make_rule_free(&target);
    database_of_free(&database);
}

/// @brief The first matching rule with existing prerequisites wins, and
/// the target's own prerequisites follow the implicit ones.
static void test_resolves_first_applicable_rule(void) {
    make_rule_t rules[] = {rule_of("obj/%.o", (const char *[]){"src/%.c", NULL}, "obj"), rule_of("%.o", (const char *[]){"%.cpp", NULL}, "cpp"), rule_of("%.o", (const char *[]){"%.c", NULL}, "c"), rule_of("%.o", (const char *[]){"%.m", NULL}, "m")};
    make_database_t database = database_of(rules, 4);
    make_rule_t target = rule_of("src/t.o", (const char *[]){"t.h", "src/t.c", NULL}, NULL);
    const char *files[] = {"src/t.c", "src/t.m", NULL};
    make_rule_t resolved;
    bool found = make_resolve(&database, &target, exists_in, files, &resolved);
    CHECK(found);
    if (found) {
        CHECK(same(resolved.target, "src/t.o"));
        CHECK(strings_are(&resolved.commands, (const char *[]){"c", NULL}));
        CHECK(strings_are(&resolved.dependencies, (const char *[]){"src/t.c", "t.h", NULL}));
        make_rule_free(&resolved);
    }
    make_rule_free(&target);
    database_of_free(&database);
}

/// @brief A target's own prerequisites are kept as they are, repeats
/// included; only the implicit ones are left out of them, as Swift's
/// filter against the pattern rule's prerequisites does.
static void test_resolve_keeps_own_prerequisites(void) {
    make_rule_t rules[] = {rule_of("%.o", (const char *[]){"%.c", NULL}, "c")};
    make_database_t database = database_of(rules, 1);
    make_rule_t target = rule_of("t.o", (const char *[]){"t.h", "t.c", "t.h", NULL}, NULL);
    const char *files[] = {"t.c", NULL};
    make_rule_t resolved;
    bool found = make_resolve(&database, &target, exists_in, files, &resolved);
    CHECK(found);
    if (found) {
        CHECK(strings_are(&resolved.dependencies, (const char *[]){"t.c", "t.h", "t.h", NULL}));
        make_rule_free(&resolved);
    }
    make_rule_free(&target);
    database_of_free(&database);
}

/// @brief Without existing prerequisites no rule applies.
static void test_missing_prerequisites_resolve_nothing(void) {
    make_rule_t rules[] = {rule_of("%.o", (const char *[]){"%.c", "config.h", NULL}, "c")};
    make_database_t database = database_of(rules, 1);
    make_rule_t target = rule_of("a.o", (const char *[]){NULL}, NULL);
    const char *files[] = {"a.c", NULL};
    make_rule_t resolved;
    bool found = make_resolve(&database, &target, exists_in, files, &resolved);
    CHECK(!found);
    if (found) {
        make_rule_free(&resolved);
    }
    make_rule_free(&target);
    database_of_free(&database);
}

/// @brief The candidates are every matching rule's prerequisites, so one
/// stat answers resolve's questions.
static void test_lists_every_matching_rules_prerequisites(void) {
    make_rule_t rules[] = {rule_of("obj/%.o", (const char *[]){"src/%.c", NULL}, "obj"), rule_of("%.o", (const char *[]){"%.cpp", NULL}, "cpp"), rule_of("%.o", (const char *[]){"%.c", "config.h", NULL}, "c")};
    make_database_t database = database_of(rules, 3);
    make_rule_t object = rule_of("src/t.o", (const char *[]){NULL}, NULL);
    make_rule_t header = rule_of("t.h", (const char *[]){NULL}, NULL);
    aember_strings_t candidates;
    aember_strings_init(&candidates);
    CHECK(make_prerequisite_candidates(&database, &object, &candidates));
    CHECK(strings_are(&candidates, (const char *[]){"src/t.cpp", "src/t.c", "config.h", NULL}));
    aember_strings_free(&candidates);
    CHECK(make_prerequisite_candidates(&database, &header, &candidates));
    CHECK(candidates.count == 0);
    aember_strings_free(&candidates);
    make_rule_free(&object);
    make_rule_free(&header);
    database_of_free(&database);
}

// MARK: - Variable Expander

/// @brief Expands a command for target dir/out.o built from a.c and a.h,
/// with NULL-ended name and value pairs; the caller frees the result.
static char *expand(const char *command, const char *const *variables) {
    make_database_t database;
    memset(&database, 0, sizeof database);
    aember_strings_init(&database.names);
    aember_strings_init(&database.values);
    for (size_t i = 0; variables[i] != NULL; i += 2) {
        aember_strings_add(&database.names, variables[i]);
        aember_strings_add(&database.values, variables[i + 1]);
    }
    aember_strings_t dependencies;
    aember_strings_init(&dependencies);
    aember_strings_add(&dependencies, "a.c");
    aember_strings_add(&dependencies, "a.h");
    char *result = make_expand(&database, command, "dir/out.o", &dependencies);
    aember_strings_free(&dependencies);
    aember_strings_free(&database.names);
    aember_strings_free(&database.values);
    return result;
}

/// @brief Whether a command expands to what is expected.
static bool expands_to(const char *command, const char *const *variables, const char *expected) {
    char *result = expand(command, variables);
    bool matches = same(result, expected);
    if (!matches) {
        fprintf(stderr, "expanded \"%s\" to \"%s\", expected \"%s\"\n", command, result != NULL ? result : "(null)", expected);
    }
    free(result);
    return matches;
}

static const char *const no_variables[] = {NULL};

/// @brief Automatic variables expand from the target and dependencies.
static void test_automatic_variables(void) {
    static const char *const cases[][2] = {{"$@", "dir/out.o"}, {"$<", "a.c"}, {"$^", "a.c a.h"}, {"$?", "a.c a.h"}, {"$*", "dir/out"}, {"cc -c $< -o $@", "cc -c a.c -o dir/out.o"}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        CHECK(expands_to(cases[i][0], no_variables, cases[i][1]));
    }
}

/// @brief $< is left alone when there are no dependencies, and $^
/// becomes empty.
static void test_automatic_variables_without_dependencies(void) {
    make_database_t database;
    memset(&database, 0, sizeof database);
    aember_strings_init(&database.names);
    aember_strings_init(&database.values);
    aember_strings_t dependencies;
    aember_strings_init(&dependencies);
    char *result = make_expand(&database, "x $< y $^ z", "t", &dependencies);
    CHECK(same(result, "x $< y  z"));
    free(result);
}

/// @brief Both reference syntaxes expand, including nested values and
/// names containing dots.
static void test_user_variables(void) {
    const char *variables[] = {"CC", "clang", "CFLAGS", "-O2 $(WARN)", "WARN", "-Wall", "COMPILE.c", "$(CC) $(CFLAGS) -c", "OUTPUT_OPTION", "-o $@", NULL};
    CHECK(expands_to("$(CC) ${CFLAGS}", variables, "clang -O2 -Wall"));
    CHECK(expands_to("$(COMPILE.c) $(OUTPUT_OPTION) $<", variables, "clang -O2 -Wall -c -o dir/out.o a.c"));
}

/// @brief Undefined variables expand to nothing, as in make.
static void test_undefined_variables_are_empty(void) {
    CHECK(expands_to("cc $(CPPFLAGS) ${TARGET_ARCH} -c", no_variables, "cc   -c"));
}

/// @brief Function calls and plain text are left untouched.
static void test_leaves_non_references_alone(void) {
    CHECK(expands_to("$(patsubst %.c,%.o,a.c) $$HOME 100%", no_variables, "$(patsubst %.c,%.o,a.c) $$HOME 100%"));
}

/// @brief Circular definitions terminate.
static void test_circular_definitions_terminate(void) {
    const char *variables[] = {"A", "$(B)", "B", "$(A)", "SELF", "x $(SELF)", NULL};
    char *circular = expand("$(A)", variables);
    CHECK(same(circular, "$(A)") || same(circular, "$(B)"));
    free(circular);
    char *self = expand("$(SELF)", variables);
    CHECK(self != NULL && aember_has_prefix(self, "x x x"));
    free(self);
}

// MARK: - Command Filter

/// @brief Compiler invocations with -c are compilation commands.
static void test_recognizes_compilation(void) {
    static const char *const commands[] = {"gcc -c main.c -o main.o", "clang -O2 -Wall -c src/a.c -o build/a.o", "/usr/bin/clang++ -std=c++20 -c x.cpp", "cc -O2   -c -o b.o b.c", "arm-none-eabi-gcc -mcpu=cortex-m4 -c startup.c", "swiftc -c a.swift b.swift", "gcc -DMODE=bar -c a.c -o a.o", "gcc -I/usr/include/sugar -c a.c", "clang -c\tmain.c"};
    for (size_t i = 0; i < sizeof commands / sizeof commands[0]; i++) {
        CHECK(make_is_compilation_command(commands[i]));
    }
}

/// @brief Links, archives, and non-compiler commands are rejected.
static void test_rejects_non_compilation(void) {
    static const char *const commands[] = {"gcc -o app main.o util.o", "clang main.o -lm -o app", "ar rcs libfoo.a a.o b.o", "/usr/bin/ar rcs libfoo.a a.o", "ranlib libfoo.a", "cd lib && ar -c rcs libgcc.a x.o", "/usr/bin/ar -c r libclang.a x.o", "gcc -c a.c; ranlib libgcc.a", "echo compiling -c things", "mv -f lex.yy.c scanner.c", ""};
    for (size_t i = 0; i < sizeof commands / sizeof commands[0]; i++) {
        CHECK(!make_is_compilation_command(commands[i]));
    }
}

/// @brief The source is the first source-file argument that is not the
/// -o value; the output is the -o value. Swift's CompileCommand also
/// carries the directory, command and arguments it was given; the C port
/// gives only the file and output.
static void test_extracts_source_and_output(void) {
    static const char *const cases[][3] = {{"gcc -c main.c -o main.o", "main.c", "main.o"}, {"cc -O2 -c -o b.o b.c", "b.c", "b.o"}, {"clang++ -c src/x.cpp", "src/x.cpp", NULL}, {"clang -c weird.C -o weird.o", "weird.C", "weird.o"}, {"c++ -c k.c++ -o k.o", "k.c++", "k.o"}, {"clang -fobjc-arc -c View.m -o View.o", "View.m", "View.o"}, {"clang -c a.mm", "a.mm", NULL}, {"swiftc -c a.swift b.swift", "a.swift", NULL}, {"gcc -o out.c -c real.c", "real.c", "out.c"}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        char *file = NULL;
        char *output = NULL;
        CHECK(make_compile_command(cases[i][0], &file, &output));
        CHECK(same(file, cases[i][1]));
        CHECK(cases[i][2] != NULL ? same(output, cases[i][2]) : output == NULL);
        free(file);
        free(output);
    }
}

/// @brief Commands without a source file yield nothing.
static void test_no_source_file(void) {
    static const char *const commands[] = {"gcc -c -o x.o", "gcc -c header.h", "gcc -c -DFILE=a.c"};
    for (size_t i = 0; i < sizeof commands / sizeof commands[0]; i++) {
        char *file = NULL;
        char *output = NULL;
        CHECK(!make_compile_command(commands[i], &file, &output));
        CHECK(file == NULL);
        free(file);
        free(output);
    }
}

int main(void) {
    test_parses_variables();
    test_parses_rules_with_commands();
    test_parses_pattern_rules();
    test_parses_targets_without_commands();
    test_stops_at_headers_after_entries_without_commands();
    test_parses_double_colon_rules();
    test_parses_multi_line_commands();
    test_parses_each_database();
    test_database_without_curdir();
    test_empty_or_unstructured_output();
    test_parses_fake_make_output();
    test_parses_large_database();
    test_matches();
    test_does_not_match();
    test_instantiates_prerequisites();
    test_resolves_first_applicable_rule();
    test_resolve_keeps_own_prerequisites();
    test_missing_prerequisites_resolve_nothing();
    test_lists_every_matching_rules_prerequisites();
    test_automatic_variables();
    test_automatic_variables_without_dependencies();
    test_user_variables();
    test_undefined_variables_are_empty();
    test_leaves_non_references_alone();
    test_circular_definitions_terminate();
    test_recognizes_compilation();
    test_rejects_non_compilation();
    test_extracts_source_and_output();
    test_no_source_file();
    if (failures > 0) {
        fprintf(stderr, "make_test: %d checks, %d failed\n", checks, failures);
        return 1;
    }
    printf("make_test: %d checks, 0 failed\n", checks);
    return 0;
}
