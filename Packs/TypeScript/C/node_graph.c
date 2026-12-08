/**
    @file node_graph.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief What npm, pnpm and Yarn share: the dependency graph they build,
    package.json's sections, which tool a package.json belongs to, a
    workspace's members, and the commands and errors of a change.
    @details
    The port of PackageWorkspaces.swift, NPMBackend's package.json
    reading and declaration line, NodePackageManager and
    NodePackageCommands, with the graph written as aember_pack.h's JSON.
    A workspace's folders are listed through the host a level at a time;
    folder names are matched with POSIX fnmatch().
*/

#include "node_graph.h"
#include "lockfile_text.h"

#include <fnmatch.h>
#include <stdlib.h>
#include <string.h>

/// The sections of package.json holding dependencies, and their kinds
static const char *const sections[] = {"dependencies", "devDependencies", "optionalDependencies", NULL};
static const char *const section_kinds[] = {"normal", "dev", "optional", NULL};

// MARK: - The Graph

void node_graph_init(node_graph_t *graph) {
    memset(graph, 0, sizeof(*graph));
}

bool node_set(char **field, const char *value) {
    char *copy = value != NULL ? aember_copy(value, strlen(value)) : NULL;
    if (value != NULL && copy == NULL) {
        return false;
    }
    free(*field);
    *field = copy;
    return true;
}

node_dependency_t *node_dependencies_add(node_dependencies_t *list, const char *name, const char *rule_type, const char *rule_value, const char *kind, const char *resolved_id) {
    node_dependency_t *items = realloc(list->items, (list->count + 1) * sizeof(node_dependency_t));
    if (items == NULL) {
        list->failed = true;
        return NULL;
    }
    list->items = items;
    node_dependency_t *dependency = &list->items[list->count];
    memset(dependency, 0, sizeof(*dependency));
    dependency->rule_type = rule_type;
    dependency->kind = kind;
    if (!node_set(&dependency->name, name) || !node_set(&dependency->rule_value, rule_value) || !node_set(&dependency->resolved_id, resolved_id)) {
        free(dependency->name);
        free(dependency->rule_value);
        free(dependency->resolved_id);
        list->failed = true;
        return NULL;
    }
    list->count++;
    return dependency;
}

void node_dependencies_free(node_dependencies_t *list) {
    for (size_t index = 0; index < list->count; index++) {
        free(list->items[index].name);
        free(list->items[index].rule_value);
        free(list->items[index].resolved_id);
    }
    free(list->items);
    memset(list, 0, sizeof(*list));
}

node_package_t *node_packages_add(node_packages_t *list, const char *id, const char *name) {
    node_package_t *items = realloc(list->items, (list->count + 1) * sizeof(node_package_t));
    if (items == NULL) {
        list->failed = true;
        return NULL;
    }
    list->items = items;
    node_package_t *package = &list->items[list->count];
    memset(package, 0, sizeof(*package));
    aember_strings_init(&package->dependencies);
    package->source_type = "unknown";
    if (!node_set(&package->id, id) || !node_set(&package->name, name)) {
        free(package->id);
        free(package->name);
        list->failed = true;
        return NULL;
    }
    list->count++;
    return package;
}

long node_packages_find(const node_packages_t *list, const char *id) {
    for (size_t index = 0; index < list->count; index++) {
        if (strcmp(list->items[index].id, id) == 0) {
            return (long)index;
        }
    }
    return -1;
}

/// @brief Frees a member's strings and dependencies.
static void member_free(node_member_t *member) {
    free(member->name);
    free(member->path);
    free(member->manifest);
    free(member->package_id);
    node_dependencies_free(&member->dependencies);
}

bool node_graph_add_member(node_graph_t *graph, node_member_t *member) {
    node_member_t *members = realloc(graph->members, (graph->member_count + 1) * sizeof(node_member_t));
    if (members == NULL) {
        member_free(member);
        graph->failed = true;
        return false;
    }
    graph->members = members;
    graph->members[graph->member_count++] = *member;
    return true;
}

void node_graph_free(node_graph_t *graph) {
    free(graph->root_name);
    node_dependencies_free(&graph->dependencies);
    for (size_t index = 0; index < graph->packages.count; index++) {
        node_package_t *package = &graph->packages.items[index];
        free(package->id);
        free(package->name);
        free(package->version);
        free(package->revision);
        free(package->source_value);
        free(package->checkout);
        aember_strings_free(&package->dependencies);
    }
    free(graph->packages.items);
    for (size_t index = 0; index < graph->member_count; index++) {
        member_free(&graph->members[index]);
    }
    free(graph->members);
    node_graph_init(graph);
}

/// @brief Writes direct dependencies as an array.
static void write_dependencies(aember_json_writer_t *writer, const node_dependencies_t *list) {
    aember_json_begin_array(writer);
    for (size_t index = 0; index < list->count; index++) {
        const node_dependency_t *dependency = &list->items[index];
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "name", dependency->name);
        aember_json_key(writer, "rule");
        if (dependency->rule_type != NULL) {
            aember_json_begin_object(writer);
            aember_json_field_string(writer, "type", dependency->rule_type);
            aember_json_field_string(writer, "value", dependency->rule_value != NULL ? dependency->rule_value : "");
            aember_json_end_object(writer);
        } else {
            aember_json_null_value(writer);
        }
        aember_json_field_string(writer, "kind", dependency->kind);
        aember_json_field_string(writer, "resolvedID", dependency->resolved_id);
        aember_json_end_object(writer);
    }
    aember_json_end_array(writer);
}

void node_graph_write(aember_json_writer_t *writer, const node_graph_t *graph) {
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "rootName", graph->root_name != NULL ? graph->root_name : "");
    aember_json_key(writer, "dependencies");
    write_dependencies(writer, &graph->dependencies);
    aember_json_key(writer, "packages");
    aember_json_begin_array(writer);
    for (size_t index = 0; index < graph->packages.count; index++) {
        const node_package_t *package = &graph->packages.items[index];
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "id", package->id);
        aember_json_field_string(writer, "name", package->name);
        aember_json_field_string(writer, "version", package->version);
        aember_json_field_string(writer, "revision", package->revision);
        aember_json_key(writer, "source");
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "type", package->source_type);
        aember_json_field_string(writer, "value", package->source_value);
        aember_json_end_object(writer);
        aember_json_field_string(writer, "checkout", package->checkout);
        aember_json_field_strings(writer, "dependencies", aember_strings_list(&package->dependencies));
        aember_json_end_object(writer);
    }
    aember_json_end_array(writer);
    aember_json_field_bool(writer, "isResolved", graph->is_resolved);
    aember_json_field_bool(writer, "hasEdges", graph->has_edges);
    aember_json_field_bool(writer, "isWorkspaceOnly", false);
    aember_json_field_strings(writer, "targets", NULL);
    aember_json_key(writer, "members");
    aember_json_begin_array(writer);
    for (size_t index = 0; index < graph->member_count; index++) {
        const node_member_t *member = &graph->members[index];
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "name", member->name);
        aember_json_field_string(writer, "path", member->path);
        aember_json_field_string(writer, "manifest", member->manifest);
        aember_json_key(writer, "dependencies");
        write_dependencies(writer, &member->dependencies);
        aember_json_field_string(writer, "packageID", member->package_id);
        aember_json_field_bool(writer, "hasName", member->has_name);
        aember_json_end_object(writer);
    }
    aember_json_end_array(writer);
    aember_json_end_object(writer);
}

aember_status_t node_graph_reply(aember_call_t *call, const node_graph_t *graph) {
    bool failed = graph->failed || graph->dependencies.failed || graph->packages.failed;
    for (size_t index = 0; index < graph->packages.count; index++) {
        failed = failed || graph->packages.items[index].dependencies.failed;
    }
    if (failed) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    node_graph_write(&writer, graph);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

// MARK: - package.json

/// @brief strcmp for qsort over strings.
static int compare_strings(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

bool node_sorted_keys(const aember_json_t *object, aember_strings_t *keys) {
    size_t start = keys->count;
    for (size_t index = 0; index < aember_json_count(object); index++) {
        aember_strings_add(keys, aember_json_key_at(object, index));
    }
    if (keys->failed) {
        return false;
    }
    size_t count = keys->count - start;
    if (count < 2) {
        return true;
    }
    qsort(keys->items + start, count, sizeof(char *), compare_strings);
    size_t kept = start + 1;
    for (size_t index = start + 1; index < keys->count; index++) {
        if (strcmp(keys->items[index], keys->items[kept - 1]) == 0) {
            free(keys->items[index]);
        } else {
            keys->items[kept++] = keys->items[index];
        }
    }
    keys->count = kept;
    keys->items[kept] = NULL;
    return true;
}

const char *node_path_of_requirement(const char *requirement) {
    static const char *const prefixes[] = {"file:", "link:", "portal:", NULL};
    for (size_t index = 0; prefixes[index] != NULL; index++) {
        if (aember_has_prefix(requirement, prefixes[index])) {
            return requirement + strlen(prefixes[index]);
        }
    }
    if (aember_has_prefix(requirement, "./") || aember_has_prefix(requirement, "../") || aember_has_prefix(requirement, "/")) {
        return requirement;
    }
    return NULL;
}

bool node_dependencies_of(const aember_json_t *manifest, node_dependencies_t *list) {
    aember_strings_t seen;
    aember_strings_init(&seen);
    for (size_t section = 0; sections[section] != NULL; section++) {
        const aember_json_t *entries = aember_json_get(manifest, sections[section]);
        if (aember_json_type(entries) != AEMBER_JSON_OBJECT) {
            continue;
        }
        aember_strings_t names;
        aember_strings_init(&names);
        node_sorted_keys(entries, &names);
        for (size_t index = 0; index < names.count; index++) {
            const char *name = names.items[index];
            if (aember_strings_contains(&seen, name)) {
                continue;
            }
            aember_strings_add(&seen, name);
            const char *requirement = aember_json_get_string(entries, name);
            if (requirement == NULL) {
                requirement = "*";
            }
            const char *path = node_path_of_requirement(requirement);
            node_dependencies_add(list, name, path != NULL ? "path" : "requirement", path != NULL ? path : requirement, section_kinds[section], NULL);
        }
        if (names.failed) {
            list->failed = true;
        }
        aember_strings_free(&names);
    }
    if (seen.failed) {
        list->failed = true;
    }
    aember_strings_free(&seen);
    return !list->failed;
}

bool node_requirements(const aember_json_t *manifest, aember_strings_t *names, aember_strings_t *requirements) {
    for (size_t section = 0; sections[section] != NULL; section++) {
        const aember_json_t *entries = aember_json_get(manifest, sections[section]);
        if (aember_json_type(entries) != AEMBER_JSON_OBJECT) {
            continue;
        }
        aember_strings_t keys;
        aember_strings_init(&keys);
        node_sorted_keys(entries, &keys);
        for (size_t index = 0; index < keys.count; index++) {
            if (aember_strings_contains(names, keys.items[index])) {
                continue;
            }
            const char *requirement = aember_json_get_string(entries, keys.items[index]);
            aember_strings_add(names, keys.items[index]);
            aember_strings_add(requirements, requirement != NULL ? requirement : "*");
        }
        if (keys.failed) {
            names->failed = true;
        }
        aember_strings_free(&keys);
    }
    return !names->failed && !requirements->failed;
}

char *node_last_component(const char *path) {
    size_t length = strlen(path);
    while (length > 1 && path[length - 1] == '/') {
        length--;
    }
    size_t start = length;
    while (start > 0 && path[start - 1] != '/') {
        start--;
    }
    if (start == length && length > 0) {
        return aember_copy("/", 1);
    }
    return aember_copy(path + start, length - start);
}

char *node_folder_of(const char *path) {
    const char *slash = strrchr(path, '/');
    if (slash == NULL) {
        return aember_copy(".", 1);
    }
    if (slash == path) {
        return aember_copy("/", 1);
    }
    return aember_copy(path, (size_t)(slash - path));
}

char *node_standardized(const char *path) {
    aember_strings_t parts;
    aember_strings_init(&parts);
    const char *cursor = path;
    while (*cursor != '\0') {
        while (*cursor == '/') {
            cursor++;
        }
        const char *end = cursor;
        while (*end != '\0' && *end != '/') {
            end++;
        }
        size_t length = (size_t)(end - cursor);
        if (length == 1 && cursor[0] == '.') {
            // Nothing
        } else if (length == 2 && cursor[0] == '.' && cursor[1] == '.') {
            if (parts.count > 0) {
                free(parts.items[--parts.count]);
                parts.items[parts.count] = NULL;
            }
        } else if (length > 0) {
            aember_strings_add_owned(&parts, aember_copy(cursor, length));
        }
        cursor = end;
    }
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    for (size_t index = 0; index < parts.count; index++) {
        if (index > 0 || path[0] == '/') {
            aember_buffer_append_string(&buffer, "/");
        }
        aember_buffer_append_string(&buffer, parts.items[index]);
    }
    if (parts.count == 0) {
        aember_buffer_append_string(&buffer, path[0] == '/' ? "/" : ".");
    }
    bool failed = parts.failed;
    aember_strings_free(&parts);
    char *result = aember_buffer_take(&buffer);
    if (failed) {
        free(result);
        return NULL;
    }
    return result;
}

aember_json_t *node_read_object(aember_call_t *call, const char *path, bool *unreadable) {
    if (unreadable != NULL) {
        *unreadable = false;
    }
    char *data = NULL;
    size_t length = 0;
    if (call->host->read(call, path, &data, &length) != AEMBER_OK) {
        return NULL;
    }
    aember_json_t *object = aember_json_parse(data, length);
    call->host->release(data);
    if (aember_json_type(object) != AEMBER_JSON_OBJECT) {
        aember_json_free(object);
        if (unreadable != NULL) {
            *unreadable = true;
        }
        return NULL;
    }
    return object;
}

aember_status_t node_reply_unreadable(aember_call_t *call, const char *name) {
    char *message = aember_format("Couldn't read %s", name);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "error", "unreadable");
    aember_json_field_string(&writer, "message", message != NULL ? message : name);
    aember_json_field_string(&writer, "file", name);
    aember_json_end_object(&writer);
    free(message);
    aember_json_reply(call, &writer, AEMBER_FAILED);
    return AEMBER_FAILED;
}

// MARK: - Which Tool

node_manager_t node_manager_from_field(const char *field) {
    // As Swift's split at the first "@", which leaves out an empty part
    const char *start = field[0] == '@' ? field + 1 : field;
    const char *end = field[0] == '@' ? start + strlen(start) : strchr(start, '@');
    if (end == NULL) {
        end = start + strlen(start);
    }
    while (start < end && (*start == ' ' || *start == '\t')) {
        start++;
    }
    while (end > start && (end[-1] == ' ' || end[-1] == '\t')) {
        end--;
    }
    size_t length = (size_t)(end - start);
    if (length == 3 && memcmp(start, "npm", 3) == 0) {
        return NODE_MANAGER_NPM;
    }
    if (length == 4 && memcmp(start, "pnpm", 4) == 0) {
        return NODE_MANAGER_PNPM;
    }
    if (length == 4 && memcmp(start, "yarn", 4) == 0) {
        return NODE_MANAGER_YARN;
    }
    return NODE_MANAGER_NONE;
}

/// @brief Whether a name in a folder exists.
static bool exists_in(aember_call_t *call, const char *folder, const char *name) {
    char *path = aember_path_join(folder, name);
    bool found = path != NULL && aember_exists(call, path);
    free(path);
    return found;
}

node_manager_t node_manager_detect(aember_call_t *call, const char *folder) {
    char *manifest = aember_path_join(folder, "package.json");
    if (manifest == NULL || !aember_exists(call, manifest)) {
        free(manifest);
        return NODE_MANAGER_NONE;
    }
    bool pnpm = exists_in(call, folder, "pnpm-lock.yaml");
    bool yarn = exists_in(call, folder, "yarn.lock");
    aember_json_t *object = node_read_object(call, manifest, NULL);
    free(manifest);
    const char *field = aember_json_get_string(object, "packageManager");
    node_manager_t manager = field != NULL ? node_manager_from_field(field) : NODE_MANAGER_NONE;
    aember_json_free(object);
    if (manager != NODE_MANAGER_NONE) {
        return manager;
    }
    if (pnpm) {
        return NODE_MANAGER_PNPM;
    }
    if (yarn) {
        return NODE_MANAGER_YARN;
    }
    return NODE_MANAGER_NPM;
}

aember_status_t node_reply_manifest(aember_call_t *call, node_manager_t manager) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *folder = aember_json_get_string(input, "folder");
    if (folder == NULL || node_manager_detect(call, folder) != manager) {
        aember_json_free(input);
        return aember_reply_null(call);
    }
    char *path = aember_path_join(folder, "package.json");
    aember_json_free(input);
    if (path == NULL) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_string_value(&writer, path);
    free(path);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

aember_status_t node_reply_lockfiles(aember_call_t *call, const char *name) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *manifest = aember_json_get_string(input, "manifest");
    char *folder = manifest != NULL ? node_folder_of(manifest) : NULL;
    char *path = folder != NULL ? aember_path_join(folder, name) : NULL;
    aember_json_free(input);
    free(folder);
    if (path == NULL) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", manifest == NULL ? "No manifest was given." : "Out of memory.");
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    aember_json_string_value(&writer, path);
    aember_json_end_array(&writer);
    free(path);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

long node_declaration_line(const char *text, const char *name, const char *kind) {
    const char *section = NULL;
    for (size_t index = 0; sections[index] != NULL; index++) {
        if (kind != NULL && strcmp(section_kinds[index], kind) == 0) {
            section = sections[index];
        }
    }
    if (section == NULL || text == NULL || name == NULL) {
        return 0;
    }
    char *section_key = aember_format("\"%s\"", section);
    char *name_key = aember_format("\"%s\"", name);
    long found = 0;
    bool in_section = false;
    long line_number = 1;
    for (const char *line = text; section_key != NULL && name_key != NULL; line_number++) {
        const char *end = strchr(line, '\n');
        size_t length = end != NULL ? (size_t)(end - line) : strlen(line);
        const char *start = line;
        while (length > 0 && (*start == ' ' || *start == '\t')) {
            start++;
            length--;
        }
        while (length > 0 && (start[length - 1] == ' ' || start[length - 1] == '\t')) {
            length--;
        }
        size_t section_length = strlen(section_key);
        size_t name_length = strlen(name_key);
        if (length >= section_length && memcmp(start, section_key, section_length) == 0) {
            in_section = true;
        } else if (in_section) {
            if (length > 0 && start[0] == '}') {
                in_section = false;
            } else if (length >= name_length && memcmp(start, name_key, name_length) == 0) {
                found = line_number;
                break;
            }
        }
        if (end == NULL) {
            break;
        }
        line = end + 1;
    }
    free(section_key);
    free(name_key);
    return found;
}

aember_status_t node_reply_declaration_line(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const aember_json_t *dependency = aember_json_get(input, "dependency");
    const char *kind = aember_json_get_string(dependency, "kind");
    long line = node_declaration_line(aember_json_get_string(input, "manifestText"), aember_json_get_string(dependency, "name"), kind != NULL ? kind : "normal");
    aember_json_free(input);
    if (line == 0) {
        return aember_reply_null(call);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_integer_value(&writer, line);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

// MARK: - Workspaces

/// @brief Adds the strings of an array that are strings.
static void add_strings(const aember_json_t *array, aember_strings_t *list) {
    for (size_t index = 0; index < aember_json_count(array); index++) {
        const char *text = aember_json_string(aember_json_at(array, index));
        if (text != NULL) {
            aember_strings_add(list, text);
        }
    }
}

/// @brief Whether every item of an array is a string.
static bool all_strings(const aember_json_t *array) {
    for (size_t index = 0; index < aember_json_count(array); index++) {
        if (aember_json_type(aember_json_at(array, index)) != AEMBER_JSON_STRING) {
            return false;
        }
    }
    return true;
}

bool node_workspace_patterns(const aember_json_t *manifest, aember_strings_t *patterns) {
    const aember_json_t *workspaces = aember_json_get(manifest, "workspaces");
    if (aember_json_type(workspaces) == AEMBER_JSON_ARRAY) {
        if (all_strings(workspaces)) {
            add_strings(workspaces, patterns);
        }
        return !patterns->failed;
    }
    const aember_json_t *packages = aember_json_get(workspaces, "packages");
    if (aember_json_type(packages) == AEMBER_JSON_ARRAY && all_strings(packages)) {
        add_strings(packages, patterns);
    }
    return !patterns->failed;
}

bool node_pnpm_patterns(const char *text, aember_strings_t *patterns) {
    aember_json_t *lock = lockfile_parse(text, LOCKFILE_YAML);
    if (lock == NULL) {
        return false;
    }
    const aember_json_t *packages = aember_json_get(lock, "packages");
    if (aember_json_type(packages) == AEMBER_JSON_ARRAY) {
        add_strings(packages, patterns);
    }
    aember_json_free(lock);
    return !patterns->failed;
}

/// @brief What is left of a pattern to match below a folder.
typedef struct step {
    /// The components left, joined with "/"; "" when matched
    char *rest;
    /// The folder matched so far, relative to the root
    char *path;
    bool negated;
} step_t;

/// @brief Steps, each once.
typedef struct steps {
    step_t *items;
    size_t count;
    bool failed;
} steps_t;

/// @brief Whether a list holds a step.
static bool steps_contain(const steps_t *steps, const char *rest, const char *path, bool negated) {
    for (size_t index = 0; index < steps->count; index++) {
        const step_t *step = &steps->items[index];
        if (step->negated == negated && strcmp(step->rest, rest) == 0 && strcmp(step->path, path) == 0) {
            return true;
        }
    }
    return false;
}

/// @brief Adds a copy of a step, unless the list holds it.
static void steps_add(steps_t *steps, const char *rest, const char *path, bool negated) {
    if (steps_contain(steps, rest, path, negated)) {
        return;
    }
    step_t *items = realloc(steps->items, (steps->count + 1) * sizeof(step_t));
    if (items == NULL) {
        steps->failed = true;
        return;
    }
    steps->items = items;
    step_t *step = &steps->items[steps->count];
    step->rest = aember_copy(rest, strlen(rest));
    step->path = aember_copy(path, strlen(path));
    step->negated = negated;
    if (step->rest == NULL || step->path == NULL) {
        free(step->rest);
        free(step->path);
        steps->failed = true;
        return;
    }
    steps->count++;
}

/// @brief Frees steps.
static void steps_free(steps_t *steps) {
    for (size_t index = 0; index < steps->count; index++) {
        free(steps->items[index].rest);
        free(steps->items[index].path);
    }
    free(steps->items);
    memset(steps, 0, sizeof(*steps));
}

/// @brief A folder and a name in it, relative; "" is the root.
static char *join_relative(const char *path, const char *name) {
    return path[0] == '\0' ? aember_copy(name, strlen(name)) : aember_format("%s/%s", path, name);
}

/// @brief The folders in a folder of the project.
/// @param call The call
/// @param root The root
/// @param path The folder, relative to root
/// @param names Gets the folders' names
static void list_folders(aember_call_t *call, const char *root, const char *path, aember_strings_t *names) {
    char *folder = path[0] == '\0' ? aember_copy(root, strlen(root)) : aember_path_join(root, path);
    char *json = NULL;
    if (folder == NULL || call->host->list(call, folder, &json) != AEMBER_OK) {
        free(folder);
        return;
    }
    free(folder);
    aember_json_t *entries = aember_json_parse(json, strlen(json));
    call->host->release(json);
    for (size_t index = 0; index < aember_json_count(entries); index++) {
        const aember_json_t *entry = aember_json_at(entries, index);
        const char *kind = aember_json_get_string(entry, "resolvedKind");
        if (kind == NULL) {
            kind = aember_json_get_string(entry, "kind");
        }
        const char *name = aember_json_get_string(entry, "name");
        if (name != NULL && kind != NULL && strcmp(kind, "directory") == 0) {
            aember_strings_add(names, name);
        }
    }
    aember_json_free(entries);
}

/// @brief Whether a folder can hold members: not node_modules, not
/// hidden.
static bool is_member_folder(const char *name) {
    return name[0] != '.' && strcmp(name, "node_modules") != 0;
}

/// @brief Matches one step against its folder's subfolders.
static void match_step(aember_call_t *call, const char *root, const step_t *step, steps_t *queue, steps_t *next, aember_strings_t *included, aember_strings_t *excluded) {
    if (step->rest[0] == '\0') {
        aember_strings_t *set = step->negated ? excluded : included;
        if (!aember_strings_contains(set, step->path)) {
            aember_strings_add(set, step->path);
        }
        return;
    }
    const char *slash = strchr(step->rest, '/');
    char *first = slash != NULL ? aember_copy(step->rest, (size_t)(slash - step->rest)) : aember_copy(step->rest, strlen(step->rest));
    const char *rest = slash != NULL ? slash + 1 : "";
    aember_strings_t names;
    aember_strings_init(&names);
    if (first == NULL) {
        next->failed = true;
        return;
    }
    list_folders(call, root, step->path, &names);
    if (strcmp(first, "**") == 0) {
        steps_add(queue, rest, step->path, step->negated);
        for (size_t index = 0; index < names.count; index++) {
            if (is_member_folder(names.items[index])) {
                char *path = join_relative(step->path, names.items[index]);
                if (path != NULL) {
                    steps_add(next, step->rest, path, step->negated);
                }
                free(path);
            }
        }
    } else if (strpbrk(first, "*?[") == NULL) {
        if (aember_strings_contains(&names, first)) {
            char *path = join_relative(step->path, first);
            if (path != NULL) {
                steps_add(next, rest, path, step->negated);
            }
            free(path);
        }
    } else {
        for (size_t index = 0; index < names.count; index++) {
            if (is_member_folder(names.items[index]) && fnmatch(first, names.items[index], 0) == 0) {
                char *path = join_relative(step->path, names.items[index]);
                if (path != NULL) {
                    steps_add(next, rest, path, step->negated);
                }
                free(path);
            }
        }
    }
    aember_strings_free(&names);
    free(first);
}

bool node_workspace_folders(aember_call_t *call, const aember_strings_t *patterns, const char *root, aember_strings_t *folders) {
    steps_t level = {0};
    for (size_t index = 0; index < patterns->count; index++) {
        const char *raw = patterns->items[index];
        bool negated = raw[0] == '!';
        const char *pattern = negated ? raw + 1 : raw;
        while (aember_has_prefix(pattern, "./")) {
            pattern += 2;
        }
        aember_buffer_t rest;
        aember_buffer_init(&rest);
        bool escapes = false;
        const char *cursor = pattern;
        while (*cursor != '\0') {
            while (*cursor == '/') {
                cursor++;
            }
            const char *end = cursor;
            while (*end != '\0' && *end != '/') {
                end++;
            }
            if (end > cursor) {
                if (end - cursor == 2 && cursor[0] == '.' && cursor[1] == '.') {
                    escapes = true;
                }
                if (rest.length > 0) {
                    aember_buffer_append(&rest, "/", 1);
                }
                aember_buffer_append(&rest, cursor, (size_t)(end - cursor));
            }
            cursor = end;
        }
        char *components = aember_buffer_take(&rest);
        if (components == NULL) {
            level.failed = true;
        } else if (components[0] != '\0' && !escapes) {
            steps_add(&level, components, "", negated);
        }
        free(components);
    }
    aember_strings_t included;
    aember_strings_t excluded;
    aember_strings_init(&included);
    aember_strings_init(&excluded);
    steps_t seen = {0};
    bool failed = level.failed;
    while (level.count > 0 && !failed) {
        steps_t next = {0};
        steps_t queue = {0};
        for (size_t index = 0; index < level.count; index++) {
            steps_add(&queue, level.items[index].rest, level.items[index].path, level.items[index].negated);
        }
        // Steps "**" adds at this level go on the queue as it is read
        for (size_t index = 0; index < queue.count; index++) {
            if (steps_contain(&seen, queue.items[index].rest, queue.items[index].path, queue.items[index].negated)) {
                continue;
            }
            steps_add(&seen, queue.items[index].rest, queue.items[index].path, queue.items[index].negated);
            // A copy, as matching may grow the queue
            step_t step = {aember_copy(queue.items[index].rest, strlen(queue.items[index].rest)), aember_copy(queue.items[index].path, strlen(queue.items[index].path)), queue.items[index].negated};
            if (step.rest != NULL && step.path != NULL) {
                match_step(call, root, &step, &queue, &next, &included, &excluded);
            } else {
                next.failed = true;
            }
            free(step.rest);
            free(step.path);
        }
        failed = queue.failed || next.failed || seen.failed;
        steps_free(&queue);
        steps_free(&level);
        level = next;
    }
    steps_free(&level);
    steps_free(&seen);
    for (size_t index = 0; index < included.count && !failed; index++) {
        const char *path = included.items[index];
        if (path[0] == '\0' || aember_strings_contains(&excluded, path)) {
            continue;
        }
        char *relative = aember_format("%s/package.json", path);
        char *manifest = relative != NULL ? aember_path_join(root, relative) : NULL;
        if (manifest != NULL && aember_exists(call, manifest)) {
            aember_strings_add(folders, path);
        }
        free(relative);
        free(manifest);
    }
    failed = failed || included.failed || excluded.failed || folders->failed;
    aember_strings_free(&included);
    aember_strings_free(&excluded);
    if (!failed && folders->count > 1) {
        qsort(folders->items, folders->count, sizeof(char *), compare_strings);
    }
    return !failed;
}

bool node_workspace_members(aember_call_t *call, const aember_strings_t *patterns, const char *root, node_member_reads_t *members) {
    aember_strings_t paths;
    aember_strings_init(&paths);
    bool found = node_workspace_folders(call, patterns, root, &paths);
    for (size_t index = 0; found && index < paths.count; index++) {
        char *relative = aember_format("%s/package.json", paths.items[index]);
        char *manifest_path = relative != NULL ? aember_path_join(root, relative) : NULL;
        free(relative);
        aember_json_t *manifest = manifest_path != NULL ? node_read_object(call, manifest_path, NULL) : NULL;
        if (manifest == NULL) {
            free(manifest_path);
            continue;
        }
        node_member_read_t *items = realloc(members->items, (members->count + 1) * sizeof(node_member_read_t));
        if (items == NULL) {
            free(manifest_path);
            aember_json_free(manifest);
            members->failed = true;
            break;
        }
        members->items = items;
        node_member_read_t *member = &members->items[members->count++];
        const char *name = aember_json_get_string(manifest, "name");
        member->path = aember_copy(paths.items[index], strlen(paths.items[index]));
        member->name = name != NULL ? aember_copy(name, strlen(name)) : node_last_component(paths.items[index]);
        member->has_name = name != NULL;
        member->manifest = manifest;
        member->manifest_path = manifest_path;
        if (member->path == NULL || member->name == NULL) {
            members->failed = true;
        }
    }
    aember_strings_free(&paths);
    return found && !members->failed;
}

void node_member_reads_free(node_member_reads_t *members) {
    for (size_t index = 0; index < members->count; index++) {
        free(members->items[index].path);
        free(members->items[index].name);
        aember_json_free(members->items[index].manifest);
        free(members->items[index].manifest_path);
    }
    free(members->items);
    memset(members, 0, sizeof(*members));
}

// MARK: - Commands

const node_flags_t node_save_flags = {"--save-dev", "--save-optional", "--save-exact"};
const node_flags_t node_yarn_flags = {"--dev", "--optional", "--exact"};

bool node_is_invalid_argument(const char *value) {
    if (value == NULL || value[0] == '\0' || value[0] == '-') {
        return true;
    }
    for (const unsigned char *c = (const unsigned char *)value; *c != '\0'; c++) {
        if (*c == '\n' || *c == '\r' || *c == '\v' || *c == '\f') {
            return true;
        }
        // U+0085, U+2028 and U+2029
        if ((c[0] == 0xC2 && c[1] == 0x85) || (c[0] == 0xE2 && c[1] == 0x80 && (c[2] == 0xA8 || c[2] == 0xA9))) {
            return true;
        }
    }
    return false;
}

char *node_requirement_string(const aember_json_t *rule) {
    const char *type = aember_json_get_string(rule, "type");
    const char *value = aember_json_get_string(rule, "value");
    if (type == NULL || value == NULL) {
        return NULL;
    }
    if (strcmp(type, "requirement") == 0 || strcmp(type, "exact") == 0) {
        return aember_copy(value, strlen(value));
    }
    if (strcmp(type, "upToNextMajor") == 0) {
        return aember_format("^%s", value);
    }
    if (strcmp(type, "upToNextMinor") == 0) {
        return aember_format("~%s", value);
    }
    return NULL;
}

void node_arguments_init(node_arguments_t *arguments) {
    aember_strings_init(&arguments->list);
    arguments->error = NULL;
    arguments->value = NULL;
}

void node_arguments_free(node_arguments_t *arguments) {
    aember_strings_free(&arguments->list);
    free(arguments->value);
    arguments->value = NULL;
    arguments->error = NULL;
}

/// @brief Sets invalidArgument for a value.
static bool invalid(node_arguments_t *arguments, const char *value) {
    arguments->error = "invalidArgument";
    free(arguments->value);
    arguments->value = aember_copy(value != NULL ? value : "", value != NULL ? strlen(value) : 0);
    return false;
}

bool node_arguments_add_checked(node_arguments_t *arguments, const char *value) {
    if (node_is_invalid_argument(value)) {
        return invalid(arguments, value);
    }
    aember_strings_add(&arguments->list, value);
    return true;
}

bool node_arguments_add_versioned(node_arguments_t *arguments, const char *name, const char *value) {
    if (node_is_invalid_argument(name)) {
        return invalid(arguments, name);
    }
    if (node_is_invalid_argument(value)) {
        return invalid(arguments, value);
    }
    aember_strings_add_owned(&arguments->list, aember_format("%s@%s", name, value));
    return true;
}

bool node_arguments_cannot_make(node_arguments_t *arguments) {
    arguments->error = "cannotMake";
    return false;
}

bool node_add_arguments(node_arguments_t *arguments, const char *name, const aember_json_t *rule, const char *kind, const node_flags_t *flags, const char *path_prefix) {
    if (kind != NULL && strcmp(kind, "build") == 0) {
        return node_arguments_cannot_make(arguments);
    }
    if (node_is_invalid_argument(name)) {
        return invalid(arguments, name);
    }
    const char *type = aember_json_get_string(rule, "type");
    const char *value = aember_json_get_string(rule, "value");
    if (aember_json_is_null(rule) || type == NULL) {
        aember_strings_add(&arguments->list, name);
    } else if (strcmp(type, "path") == 0) {
        char *path = aember_format("%s%s", path_prefix, value != NULL ? value : "");
        bool added = path != NULL && node_arguments_add_checked(arguments, path);
        free(path);
        if (!added) {
            return false;
        }
    } else if (strcmp(type, "exact") == 0) {
        if (!node_arguments_add_versioned(arguments, name, value)) {
            return false;
        }
        aember_strings_add(&arguments->list, flags->exact);
    } else {
        char *requirement = node_requirement_string(rule);
        if (requirement == NULL) {
            return node_arguments_cannot_make(arguments);
        }
        bool added = node_arguments_add_versioned(arguments, name, requirement);
        free(requirement);
        if (!added) {
            return false;
        }
    }
    if (kind != NULL && strcmp(kind, "dev") == 0) {
        aember_strings_add(&arguments->list, flags->dev);
    } else if (kind != NULL && strcmp(kind, "optional") == 0) {
        aember_strings_add(&arguments->list, flags->optional);
    }
    return true;
}

const aember_json_t *node_find_dependency(const aember_json_t *graph, const aember_json_t *member, const char *name, const char *kind) {
    const aember_json_t *dependencies = aember_json_get(aember_json_is_null(member) ? graph : member, "dependencies");
    for (size_t index = 0; name != NULL && index < aember_json_count(dependencies); index++) {
        const aember_json_t *dependency = aember_json_at(dependencies, index);
        const char *dependency_name = aember_json_get_string(dependency, "name");
        const char *dependency_kind = aember_json_get_string(dependency, "kind");
        if (dependency_kind == NULL) {
            dependency_kind = "normal";
        }
        if (dependency_name != NULL && strcmp(dependency_name, name) == 0 && (kind == NULL || strcmp(dependency_kind, kind) == 0)) {
            return dependency;
        }
    }
    return NULL;
}

aember_status_t node_reply_invalid_argument(aember_call_t *call, const char *value) {
    char *message = aember_format("“%s” can’t be passed to the package manager: it is empty, starts with “-” or spans lines.", value != NULL ? value : "");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "error", "invalidArgument");
    aember_json_field_string(&writer, "message", message != NULL ? message : "Invalid argument.");
    aember_json_field_string(&writer, "value", value != NULL ? value : "");
    aember_json_end_object(&writer);
    free(message);
    aember_json_reply(call, &writer, AEMBER_FAILED);
    return AEMBER_FAILED;
}

/// @brief Names joined as an English list: "a", "a and b", "a, b, and c".
static void append_list(aember_buffer_t *buffer, const aember_json_t *names) {
    size_t count = aember_json_count(names);
    for (size_t index = 0; index < count; index++) {
        if (index > 0) {
            aember_buffer_append_string(buffer, count == 2 ? " and " : (index == count - 1 ? ", and " : ", "));
        }
        const char *name = aember_json_string(aember_json_at(names, index));
        aember_buffer_append_string(buffer, name != NULL ? name : "");
    }
}

aember_status_t node_reply_cannot_make(aember_call_t *call, const aember_json_t *change, const char *display_name) {
    const char *type = aember_json_get_string(change, "type");
    aember_buffer_t message;
    aember_buffer_init(&message);
    aember_buffer_appendf(&message, "%s can’t do this: ", display_name);
    if (type != NULL && strcmp(type, "add") == 0) {
        const char *name = aember_json_get_string(aember_json_get(change, "spec"), "name");
        aember_buffer_appendf(&message, "Add %s", name != NULL ? name : "");
    } else if (type != NULL && strcmp(type, "remove") == 0) {
        const char *name = aember_json_get_string(change, "name");
        aember_buffer_appendf(&message, "Remove %s", name != NULL ? name : "");
    } else if (type != NULL && strcmp(type, "update") == 0) {
        const aember_json_t *names = aember_json_get(change, "names");
        if (aember_json_count(names) == 0) {
            aember_buffer_append_string(&message, "Update All Packages");
        } else {
            aember_buffer_append_string(&message, "Update ");
            append_list(&message, names);
        }
    } else if (type != NULL && strcmp(type, "changeRule") == 0) {
        const char *name = aember_json_get_string(change, "name");
        aember_buffer_appendf(&message, "Change Version Rule of %s", name != NULL ? name : "");
    } else {
        aember_buffer_append_string(&message, "Resolve Packages");
    }
    aember_buffer_append_string(&message, ".");
    char *text = aember_buffer_take(&message);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "error", "cannotMake");
    aember_json_field_string(&writer, "message", text != NULL ? text : "The package manager can’t make this change.");
    aember_json_key(&writer, "change");
    aember_json_value(&writer, change);
    aember_json_field_string(&writer, "tool", display_name);
    aember_json_end_object(&writer);
    free(text);
    aember_json_reply(call, &writer, AEMBER_FAILED);
    return AEMBER_FAILED;
}

aember_status_t node_reply_command(aember_call_t *call, const aember_json_t *change, const char *tool, const char *display_name, const aember_strings_t *prefix, const node_arguments_t *arguments, const aember_strings_t *suffix) {
    if (arguments->error != NULL && strcmp(arguments->error, "invalidArgument") == 0) {
        return node_reply_invalid_argument(call, arguments->value);
    }
    if (arguments->error != NULL) {
        return node_reply_cannot_make(call, change, display_name);
    }
    if (arguments->list.failed || (prefix != NULL && prefix->failed) || (suffix != NULL && suffix->failed)) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "manifestText");
    aember_json_null_value(&writer);
    aember_json_key(&writer, "steps");
    aember_json_begin_array(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "executable", tool);
    aember_json_key(&writer, "arguments");
    aember_json_begin_array(&writer);
    const aember_strings_t *parts[] = {prefix, &arguments->list, suffix};
    for (size_t part = 0; part < 3; part++) {
        for (size_t index = 0; parts[part] != NULL && index < parts[part]->count; index++) {
            aember_json_string_value(&writer, parts[part]->items[index]);
        }
    }
    aember_json_end_array(&writer);
    aember_json_end_object(&writer);
    aember_json_end_array(&writer);
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}
