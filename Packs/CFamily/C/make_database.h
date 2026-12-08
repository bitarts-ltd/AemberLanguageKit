/**
    @file make_database.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Reads make's database dump (`make -p -n`) into compile commands.
    @details
    The port of ../Sources/Make/: the parser (MakeDatabaseParser), the
    implicit rule resolver, the variable expander and the command filter.
    None of it reaches the host; cfamily_pack.c runs make and stats the
    files the resolver asks about.

    A recursive Makefile prints one database per sub-make, each when that
    make finishes, ending with the top-level one; each is parsed on its
    own, with the directory its make ran in (its CURDIR).
*/

#ifndef MAKE_DATABASE_H
#define MAKE_DATABASE_H

#include "aember_util.h"

#include <stdbool.h>
#include <stddef.h>

/// @brief A rule: its target, prerequisites and commands.
typedef struct make_rule {
    char *target;
    aember_strings_t dependencies;
    aember_strings_t commands;
} make_rule_t;

/// @brief Rules, in the order make printed them.
typedef struct make_rules {
    make_rule_t *items;
    size_t count;
    size_t capacity;
} make_rules_t;

/// @brief One make's database.
typedef struct make_database {
    /// Variables' names and values, in parallel; a later assignment
    /// replaces an earlier
    aember_strings_t names;
    aember_strings_t values;
    /// File rules with commands
    make_rules_t rules;
    /// Pattern rules (with a %) with commands, from the implicit rules
    make_rules_t pattern_rules;
    /// File rules make printed without commands
    make_rules_t targets_without_commands;
} make_database_t;

/// @brief The databases of one dump.
typedef struct make_databases {
    make_database_t *items;
    size_t count;
} make_databases_t;

/// @brief Parses a dump.
/// @param output make's standard output
/// @param databases Set to the databases; free with make_databases_free
/// @return false out of memory
bool make_parse_databases(const char *output, make_databases_t *databases);

/// @brief Frees the databases.
void make_databases_free(make_databases_t *databases);

/// @brief A variable's value, or NULL when it isn't set.
const char *make_variable(const make_database_t *database, const char *name);

/// @brief Frees a rule's contents.
void make_rule_free(make_rule_t *rule);

// MARK: - Implicit Rules

/// @brief The prerequisites the pattern rules matching a target would
/// need.
/// @param database The database
/// @param target A target without commands
/// @param candidates Gets them, after what it holds
/// @return false out of memory
bool make_prerequisite_candidates(const make_database_t *database, const make_rule_t *target, aember_strings_t *candidates);

/// @brief Applies the first pattern rule that matches a target and whose
/// prerequisites exist.
/// @param database The database
/// @param target A target without commands
/// @param exists Whether a file exists or make knows it
/// @param context Passed to exists
/// @param resolved Set to the rule with the pattern rule's commands
/// @return Whether a pattern rule applied; false too out of memory
bool make_resolve(const make_database_t *database, const make_rule_t *target, bool (*exists)(const char *path, void *context), void *context, make_rule_t *resolved);

/// @brief Matches a file name to a target pattern.
/// @param file The file name
/// @param pattern The pattern, with a %
/// @param directory Set to the directory part the match keeps aside
/// ("src/" when the pattern has no slash), the caller's to free
/// @param stem Set to what % matched, the caller's to free
/// @return Whether it matches
bool make_match(const char *file, const char *pattern, char **directory, char **stem);

// MARK: - Commands

/// @brief Expands a command's variables, $(NAME) and ${NAME}, until
/// nothing changes (at most 100 passes), then the automatic ones ($@, $<,
/// $^, $?, $*). Functions such as $(patsubst ...) are left.
/// @return The command, or NULL out of memory
char *make_expand(const make_database_t *database, const char *command, const char *target, const aember_strings_t *dependencies);

/// @brief Whether an expanded command compiles a file (rather than
/// links or archives).
bool make_is_compilation_command(const char *command);

/// @brief The source file a compilation command compiles and the file it
/// writes.
/// @param command The command
/// @param file Set to its source file, the caller's to free
/// @param output Set to its output file or NULL, the caller's to free
/// @return Whether it names a source file
bool make_compile_command(const char *command, char **file, char **output);

#endif
