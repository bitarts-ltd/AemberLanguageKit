/**
    @file make_database.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Reads make's database dump into compile commands; see
    make_database.h.
*/

#include "make_database.h"

#include <stdlib.h>
#include <string.h>

static const char end_marker[] = "# Finished Make data base";

typedef enum section {
    SECTION_VARIABLES,
    SECTION_IMPLICIT_RULES,
    SECTION_FILES,
    SECTION_OTHER,
    SECTION_NONE
} section_t;

// MARK: - Lines

/// @brief The dump's lines, split at \n and \r, as Swift's newlines.
typedef struct lines {
    char **items;
    size_t count;
} lines_t;

static bool split_lines(const char *text, lines_t *lines) {
    size_t count = 1;
    for (const char *c = text; *c != '\0'; c++) {
        if (*c == '\n' || *c == '\r') {
            count++;
        }
    }
    lines->items = calloc(count, sizeof(char *));
    lines->count = 0;
    if (lines->items == NULL) {
        return false;
    }
    const char *start = text;
    for (;;) {
        const char *end = start;
        while (*end != '\0' && *end != '\n' && *end != '\r') {
            end++;
        }
        char *line = aember_copy(start, (size_t)(end - start));
        if (line == NULL) {
            return false;
        }
        lines->items[lines->count++] = line;
        if (*end == '\0') {
            return true;
        }
        start = end + 1;
    }
}

static void free_lines(lines_t *lines) {
    for (size_t i = 0; i < lines->count; i++) {
        free(lines->items[i]);
    }
    free(lines->items);
}

static bool is_space(char c) {
    return c == ' ' || c == '\t';
}

/// @brief Whether a line is only spaces and tabs.
static bool is_blank(const char *line) {
    while (is_space(*line)) {
        line++;
    }
    return *line == '\0';
}

/// @brief A copy of a span without its spaces and tabs at either end.
static char *trimmed_copy(const char *start, const char *end) {
    while (start < end && is_space(*start)) {
        start++;
    }
    while (end > start && is_space(end[-1])) {
        end--;
    }
    return aember_copy(start, (size_t)(end - start));
}

/// @brief The section a header line starts, or SECTION_NONE.
static section_t section_for_header(const char *line) {
    char *header = trimmed_copy(line, line + strlen(line));
    section_t section = SECTION_NONE;
    if (header == NULL) {
        return section;
    }
    if (strcmp(header, "# Variables") == 0) {
        section = SECTION_VARIABLES;
    } else if (strcmp(header, "# Implicit Rules") == 0) {
        section = SECTION_IMPLICIT_RULES;
    } else if (strcmp(header, "# Files") == 0) {
        section = SECTION_FILES;
    } else if (strcmp(header, "# Pattern-specific Variable Values") == 0 || strcmp(header, "# Directories") == 0 || strcmp(header, "# VPATH Search Paths") == 0) {
        section = SECTION_OTHER;
    }
    free(header);
    return section;
}

// MARK: - Rules

void make_rule_free(make_rule_t *rule) {
    free(rule->target);
    aember_strings_free(&rule->dependencies);
    aember_strings_free(&rule->commands);
    rule->target = NULL;
}

static void rules_free(make_rules_t *rules) {
    for (size_t i = 0; i < rules->count; i++) {
        make_rule_free(&rules->items[i]);
    }
    free(rules->items);
    rules->items = NULL;
    rules->count = 0;
    rules->capacity = 0;
}

/// @brief Moves a rule into a list.
/// @return false out of memory, the rule freed
static bool rules_add(make_rules_t *rules, make_rule_t *rule) {
    if (rules->count == rules->capacity) {
        size_t capacity = rules->capacity < 16 ? 16 : rules->capacity * 2;
        make_rule_t *items = realloc(rules->items, capacity * sizeof(make_rule_t));
        if (items == NULL) {
            make_rule_free(rule);
            return false;
        }
        rules->items = items;
        rules->capacity = capacity;
    }
    rules->items[rules->count++] = *rule;
    return true;
}

static bool is_name_start(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
}

static bool is_name_character(char c) {
    return is_name_start(c) || (c >= '0' && c <= '9') || c == '.' || c == '-';
}

/// @brief Reads NAME [:?]= VALUE, as
/// ^([A-Za-z_][A-Za-z0-9_.-]*)\s*[:?]?=\s*(.*)$.
/// @return Whether the line is an assignment; name and value set
static bool parse_assignment(const char *line, char **name, char **value) {
    if (!is_name_start(*line)) {
        return false;
    }
    const char *end = line + 1;
    while (is_name_character(*end)) {
        end++;
    }
    const char *cursor = end;
    while (is_space(*cursor)) {
        cursor++;
    }
    if (*cursor == ':' || *cursor == '?') {
        cursor++;
    }
    if (*cursor != '=') {
        return false;
    }
    cursor++;
    while (is_space(*cursor)) {
        cursor++;
    }
    *name = aember_copy(line, (size_t)(end - line));
    *value = aember_copy(cursor, strlen(cursor));
    return true;
}

static bool database_set(make_database_t *database, char *name, char *value) {
    if (name == NULL || value == NULL) {
        free(name);
        free(value);
        return false;
    }
    for (size_t i = 0; i < database->names.count; i++) {
        if (strcmp(database->names.items[i], name) == 0) {
            free(name);
            free(database->values.items[i]);
            database->values.items[i] = value;
            return true;
        }
    }
    bool added = aember_strings_add_owned(&database->names, name);
    return aember_strings_add_owned(&database->values, value) && added;
}

/// @brief Reads a rule and the command lines after it.
/// @param lines The lines
/// @param index The rule's line; moved past what was read
/// @param rule Set to the rule
/// @return 1 for a rule, 0 for none (index unmoved), -1 out of memory
static int parse_rule(const lines_t *lines, size_t *index, make_rule_t *rule) {
    const char *line = lines->items[*index];
    const char *colon = strchr(line, ':');
    if (colon == NULL) {
        return 0;
    }
    if (line[0] == '.' && line[1] != '.') {
        return 0;
    }
    memset(rule, 0, sizeof(*rule));
    aember_strings_init(&rule->dependencies);
    aember_strings_init(&rule->commands);
    rule->target = trimmed_copy(line, colon);
    const char *rest = colon + 1;
    if (*rest == ':') {
        rest++;
    }
    if (rule->target == NULL || !aember_split_words(rest, &rule->dependencies)) {
        make_rule_free(rule);
        return -1;
    }
    (*index)++;
    while (*index < lines->count) {
        const char *command = lines->items[*index];
        if (aember_has_prefix(command, end_marker) || section_for_header(command) != SECTION_NONE) {
            break;
        }
        if (command[0] == '#' || is_blank(command)) {
            (*index)++;
            continue;
        }
        if (command[0] == '\t') {
            if (!aember_strings_add(&rule->commands, command + 1)) {
                make_rule_free(rule);
                return -1;
            }
            (*index)++;
            continue;
        }
        break;
    }
    return 1;
}

// MARK: - Databases

static void database_init(make_database_t *database) {
    memset(database, 0, sizeof(*database));
    aember_strings_init(&database->names);
    aember_strings_init(&database->values);
}

static void database_free(make_database_t *database) {
    aember_strings_free(&database->names);
    aember_strings_free(&database->values);
    rules_free(&database->rules);
    rules_free(&database->pattern_rules);
    rules_free(&database->targets_without_commands);
}

/// @brief Moves the database being read into the list.
static bool finish_database(make_databases_t *databases, make_database_t *current, bool *in_database) {
    if (!*in_database) {
        return true;
    }
    make_database_t *items = realloc(databases->items, (databases->count + 1) * sizeof(make_database_t));
    if (items == NULL) {
        return false;
    }
    databases->items = items;
    databases->items[databases->count++] = *current;
    database_init(current);
    *in_database = false;
    return true;
}

bool make_parse_databases(const char *output, make_databases_t *databases) {
    databases->items = NULL;
    databases->count = 0;
    lines_t lines;
    bool ok = split_lines(output, &lines);
    make_database_t current;
    database_init(&current);
    bool in_database = false;
    section_t section = SECTION_OTHER;
    size_t i = 0;
    while (ok && i < lines.count) {
        const char *line = lines.items[i];
        if (aember_has_prefix(line, end_marker)) {
            ok = finish_database(databases, &current, &in_database);
            section = SECTION_OTHER;
            i++;
            continue;
        }
        section_t header = section_for_header(line);
        if (header != SECTION_NONE) {
            in_database = true;
            section = header;
            i++;
            continue;
        }
        if (line[0] == '#' || is_blank(line)) {
            i++;
            continue;
        }
        switch (section) {
        case SECTION_VARIABLES: {
            char *name = NULL;
            char *value = NULL;
            if (parse_assignment(line, &name, &value)) {
                ok = database_set(&current, name, value);
            }
            i++;
            break;
        }
        case SECTION_IMPLICIT_RULES:
        case SECTION_FILES: {
            size_t start = i;
            make_rule_t rule;
            int found = parse_rule(&lines, &i, &rule);
            if (found < 0) {
                ok = false;
            } else if (found > 0) {
                if (section == SECTION_IMPLICIT_RULES) {
                    if (strchr(rule.target, '%') != NULL && rule.commands.count > 0) {
                        ok = rules_add(&current.pattern_rules, &rule);
                    } else {
                        make_rule_free(&rule);
                    }
                } else if (rule.commands.count == 0) {
                    ok = rules_add(&current.targets_without_commands, &rule);
                } else {
                    ok = rules_add(&current.rules, &rule);
                }
            }
            if (i == start) {
                i++;
            }
            break;
        }
        case SECTION_OTHER:
        case SECTION_NONE:
            i++;
            break;
        }
    }
    if (ok) {
        ok = finish_database(databases, &current, &in_database);
    }
    database_free(&current);
    if (lines.items != NULL) {
        free_lines(&lines);
    }
    if (!ok) {
        make_databases_free(databases);
    }
    return ok;
}

void make_databases_free(make_databases_t *databases) {
    for (size_t i = 0; i < databases->count; i++) {
        database_free(&databases->items[i]);
    }
    free(databases->items);
    databases->items = NULL;
    databases->count = 0;
}

const char *make_variable(const make_database_t *database, const char *name) {
    for (size_t i = 0; i < database->names.count; i++) {
        if (strcmp(database->names.items[i], name) == 0) {
            return database->values.items[i];
        }
    }
    return NULL;
}

// MARK: - Implicit Rules

bool make_match(const char *file, const char *pattern, char **directory, char **stem) {
    *directory = NULL;
    *stem = NULL;
    const char *percent = strchr(pattern, '%');
    if (percent == NULL) {
        return false;
    }
    size_t prefix_length = (size_t)(percent - pattern);
    const char *suffix = percent + 1;
    size_t suffix_length = strlen(suffix);
    const char *name = file;
    size_t directory_length = 0;
    const char *slash = strrchr(file, '/');
    if (strchr(pattern, '/') == NULL && slash != NULL) {
        directory_length = (size_t)(slash - file) + 1;
        name = slash + 1;
    }
    size_t name_length = strlen(name);
    if (name_length <= prefix_length + suffix_length || strncmp(name, pattern, prefix_length) != 0 || strcmp(name + name_length - suffix_length, suffix) != 0) {
        return false;
    }
    *directory = aember_copy(file, directory_length);
    *stem = aember_copy(name + prefix_length, name_length - prefix_length - suffix_length);
    if (*directory == NULL || *stem == NULL) {
        free(*directory);
        free(*stem);
        *directory = NULL;
        *stem = NULL;
        return false;
    }
    return true;
}

/// @brief A pattern rule's prerequisite for a match: the match's
/// directory and the prerequisite with its first % the stem, or the
/// prerequisite as it is without a %.
static char *instantiate(const char *prerequisite, const char *directory, const char *stem) {
    const char *percent = strchr(prerequisite, '%');
    if (percent == NULL) {
        return aember_copy(prerequisite, strlen(prerequisite));
    }
    return aember_format("%s%.*s%s%s", directory, (int)(percent - prerequisite), prerequisite, stem, percent + 1);
}

/// @brief The prerequisites of a pattern rule for a target, when it
/// matches.
/// @return 1 matched, 0 didn't, -1 out of memory
static int instantiate_all(const make_rule_t *pattern_rule, const char *target, aember_strings_t *prerequisites) {
    char *directory = NULL;
    char *stem = NULL;
    if (!make_match(target, pattern_rule->target, &directory, &stem)) {
        return 0;
    }
    for (size_t i = 0; i < pattern_rule->dependencies.count; i++) {
        aember_strings_add_owned(prerequisites, instantiate(pattern_rule->dependencies.items[i], directory, stem));
    }
    free(directory);
    free(stem);
    return prerequisites->failed ? -1 : 1;
}

bool make_prerequisite_candidates(const make_database_t *database, const make_rule_t *target, aember_strings_t *candidates) {
    for (size_t i = 0; i < database->pattern_rules.count; i++) {
        if (instantiate_all(&database->pattern_rules.items[i], target->target, candidates) < 0) {
            return false;
        }
    }
    return true;
}

bool make_resolve(const make_database_t *database, const make_rule_t *target, bool (*exists)(const char *path, void *context), void *context, make_rule_t *resolved) {
    for (size_t i = 0; i < database->pattern_rules.count; i++) {
        const make_rule_t *pattern_rule = &database->pattern_rules.items[i];
        aember_strings_t prerequisites;
        aember_strings_init(&prerequisites);
        int matched = instantiate_all(pattern_rule, target->target, &prerequisites);
        if (matched < 0) {
            aember_strings_free(&prerequisites);
            return false;
        }
        bool all_exist = matched > 0;
        for (size_t j = 0; all_exist && j < prerequisites.count; j++) {
            all_exist = exists(prerequisites.items[j], context);
        }
        if (!all_exist) {
            aember_strings_free(&prerequisites);
            continue;
        }
        // The target's own prerequisites follow, without the implicit
        // ones; repeats among its own are kept
        size_t implicit_count = prerequisites.count;
        for (size_t j = 0; j < target->dependencies.count; j++) {
            bool implicit = false;
            for (size_t k = 0; k < implicit_count && !implicit; k++) {
                implicit = strcmp(prerequisites.items[k], target->dependencies.items[j]) == 0;
            }
            if (!implicit) {
                aember_strings_add(&prerequisites, target->dependencies.items[j]);
            }
        }
        memset(resolved, 0, sizeof(*resolved));
        resolved->target = aember_copy(target->target, strlen(target->target));
        resolved->dependencies = prerequisites;
        aember_strings_init(&resolved->commands);
        for (size_t j = 0; j < pattern_rule->commands.count; j++) {
            aember_strings_add(&resolved->commands, pattern_rule->commands.items[j]);
        }
        if (resolved->target == NULL || resolved->dependencies.failed || resolved->commands.failed) {
            make_rule_free(resolved);
            return false;
        }
        return true;
    }
    return false;
}

// MARK: - Expanding

/// @brief One pass over references of one bracket kind.
/// @return The text, or NULL out of memory
static char *expand_references(const make_database_t *database, const char *text, char open, char close) {
    aember_buffer_t result;
    aember_buffer_init(&result);
    const char *cursor = text;
    while (*cursor != '\0') {
        if (cursor[0] == '$' && cursor[1] == open && is_name_start(cursor[2])) {
            const char *name = cursor + 2;
            const char *end = name + 1;
            while (is_name_character(*end)) {
                end++;
            }
            if (*end == close) {
                char *copy = aember_copy(name, (size_t)(end - name));
                if (copy == NULL) {
                    aember_buffer_free(&result);
                    return NULL;
                }
                const char *value = make_variable(database, copy);
                free(copy);
                aember_buffer_append_string(&result, value != NULL ? value : "");
                cursor = end + 1;
                continue;
            }
        }
        aember_buffer_append(&result, cursor, 1);
        cursor++;
    }
    return aember_buffer_take(&result);
}

/// @brief Replaces every occurrence of a needle, left to right.
/// @return The text, or NULL out of memory; text is freed
static char *replace_all(char *text, const char *needle, const char *replacement) {
    if (text == NULL) {
        return NULL;
    }
    if (strstr(text, needle) == NULL) {
        return text;
    }
    aember_buffer_t result;
    aember_buffer_init(&result);
    size_t needle_length = strlen(needle);
    const char *cursor = text;
    const char *found;
    while ((found = strstr(cursor, needle)) != NULL) {
        aember_buffer_append(&result, cursor, (size_t)(found - cursor));
        aember_buffer_append_string(&result, replacement);
        cursor = found + needle_length;
    }
    aember_buffer_append_string(&result, cursor);
    free(text);
    return aember_buffer_take(&result);
}

/// @brief A path without its last component's extension.
static char *deleting_extension(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *name = slash != NULL ? slash + 1 : path;
    const char *dot = strrchr(name, '.');
    size_t length = dot != NULL && dot > name ? (size_t)(dot - path) : strlen(path);
    return aember_copy(path, length);
}

char *make_expand(const make_database_t *database, const char *command, const char *target, const aember_strings_t *dependencies) {
    char *result = aember_copy(command, strlen(command));
    for (int pass = 0; result != NULL && pass < 100; pass++) {
        char *parens = expand_references(database, result, '(', ')');
        char *braces = parens != NULL ? expand_references(database, parens, '{', '}') : NULL;
        free(parens);
        bool unchanged = braces != NULL && strcmp(braces, result) == 0;
        free(result);
        result = braces;
        if (unchanged) {
            break;
        }
    }
    char *all = NULL;
    char *stem = deleting_extension(target);
    aember_buffer_t joined;
    aember_buffer_init(&joined);
    for (size_t i = 0; i < dependencies->count; i++) {
        if (i > 0) {
            aember_buffer_append(&joined, " ", 1);
        }
        aember_buffer_append_string(&joined, dependencies->items[i]);
    }
    all = aember_buffer_take(&joined);
    if (all == NULL || stem == NULL) {
        free(all);
        free(stem);
        free(result);
        return NULL;
    }
    result = replace_all(result, "$@", target);
    if (dependencies->count > 0) {
        result = replace_all(result, "$<", dependencies->items[0]);
    }
    result = replace_all(result, "$^", all);
    result = replace_all(result, "$?", all);
    result = replace_all(result, "$*", stem);
    free(all);
    free(stem);
    return result;
}

// MARK: - Commands

static const char *const compiler_names[] = {"gcc", "g++", "clang", "clang++", "cc", "c++", "arm-none-eabi-gcc", "arm-none-eabi-g++", "aarch64-linux-gnu-gcc", "aarch64-linux-gnu-g++", "swiftc", NULL};

static const char *const source_extensions[] = {"c", "cpp", "cc", "cxx", "c++", "m", "mm", "swift", NULL};

/// @brief Whether a character is what a regular expression's \s takes.
static bool is_regex_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

/// @brief Whether the command runs ar or ranlib, as
/// (^|[\s;&|/])(ar|ranlib)\s.
static bool runs_archiver(const char *command) {
    static const char *const archivers[] = {"ar", "ranlib", NULL};
    for (size_t i = 0; archivers[i] != NULL; i++) {
        size_t length = strlen(archivers[i]);
        for (const char *found = strstr(command, archivers[i]); found != NULL; found = strstr(found + 1, archivers[i])) {
            bool starts = found == command || is_regex_space(found[-1]) || found[-1] == ';' || found[-1] == '&' || found[-1] == '|' || found[-1] == '/';
            if (starts && is_regex_space(found[length])) {
                return true;
            }
        }
    }
    return false;
}

bool make_is_compilation_command(const char *command) {
    bool has_compiler = false;
    for (size_t i = 0; compiler_names[i] != NULL && !has_compiler; i++) {
        has_compiler = strstr(command, compiler_names[i]) != NULL;
    }
    if (!has_compiler) {
        return false;
    }
    bool compiles = strstr(command, " -c ") != NULL;
    if (!compiles && strstr(command, " -c\t") == NULL) {
        return false;
    }
    if (strstr(command, " -o ") != NULL && !compiles) {
        return false;
    }
    return !runs_archiver(command);
}

/// @brief A path's extension, lowercased, as NSString's pathExtension.
static void path_extension(const char *path, char *extension, size_t size) {
    extension[0] = '\0';
    const char *slash = strrchr(path, '/');
    const char *name = slash != NULL ? slash + 1 : path;
    const char *dot = strrchr(name, '.');
    if (dot == NULL || dot == name || strlen(dot + 1) >= size) {
        return;
    }
    size_t i = 0;
    for (const char *c = dot + 1; *c != '\0'; c++) {
        extension[i++] = (*c >= 'A' && *c <= 'Z') ? (char)(*c - 'A' + 'a') : *c;
    }
    extension[i] = '\0';
}

static bool is_source_extension(const char *extension) {
    for (size_t i = 0; source_extensions[i] != NULL; i++) {
        if (strcmp(extension, source_extensions[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool make_compile_command(const char *command, char **file, char **output) {
    *file = NULL;
    *output = NULL;
    aember_strings_t tokens;
    aember_strings_init(&tokens);
    if (!aember_split_words(command, &tokens)) {
        aember_strings_free(&tokens);
        return false;
    }
    for (size_t i = 0; i < tokens.count; i++) {
        const char *token = tokens.items[i];
        if (strcmp(token, "-o") == 0) {
            i++;
            continue;
        }
        char extension[16];
        path_extension(token, extension, sizeof extension);
        if (token[0] != '-' && is_source_extension(extension)) {
            *file = aember_copy(token, strlen(token));
            break;
        }
    }
    aember_strings_free(&tokens);
    if (*file == NULL) {
        return false;
    }
    for (const char *found = strstr(command, "-o"); found != NULL; found = strstr(found + 1, "-o")) {
        const char *cursor = found + 2;
        if (!is_regex_space(*cursor)) {
            continue;
        }
        while (is_regex_space(*cursor)) {
            cursor++;
        }
        const char *end = cursor;
        while (*end != '\0' && !is_regex_space(*end)) {
            end++;
        }
        if (end > cursor) {
            *output = aember_copy(cursor, (size_t)(end - cursor));
            break;
        }
    }
    return true;
}
