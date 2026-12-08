/**
    @file cargo_backend.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief What Cargo's package backend reads and makes, apart from the
    host.
    @details
    The port of the static, pure parts of ../Sources/CargoBackend.swift,
    CargoChecks.swift and CratesIOSearch.swift, with the SDK helpers they
    used (PackageCommand.checked, VersionRule.requirementString,
    PackageVersion.newestFirst, URL.packageDisplayPath,
    PackageCheckRunner.toolProblem):

    - `cargo metadata --no-deps` read for the root package and the
      workspace's members, each with its direct dependencies in manifest
      order, one per key and kind.
    - Cargo.lock's [[package]] tables, read line by line as Cargo writes
      them.
    - The graph: the direct dependencies resolved through the lock, the
      lock's packages with their sources and the folders Cargo checked
      them out in, and the members resolved through the shared lock. A
      virtual workspace (a [workspace] without a [package]) has members
      only.
    - The line declaring a dependency in Cargo.toml, for Show in Manifest.
    - The command for each change: cargo add, remove, update and fetch,
      a member's add, remove and rule change with --package.
    - `cargo update --dry-run --verbose`'s updates and `cargo audit
      --json`'s advisories.
    - crates.io's search results and a crate's versions.
*/

#include "cargo_backend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// MARK: - Helpers

/// @brief A copy of a string; NULL for NULL.
static char *copy(const char *text) {
    return text != NULL ? aember_copy(text, strlen(text)) : NULL;
}

/// @brief Whether two strings are equal, neither NULL.
static bool same(const char *a, const char *b) {
    return a != NULL && b != NULL && strcmp(a, b) == 0;
}

/// @brief Whether a value is an array of objects only, as Swift's
/// `as? [[String: Any]]` takes.
static bool is_object_array(const aember_json_t *value) {
    if (aember_json_type(value) != AEMBER_JSON_ARRAY) {
        return false;
    }
    for (size_t i = 0; i < aember_json_count(value); i++) {
        if (aember_json_type(aember_json_at(value, i)) != AEMBER_JSON_OBJECT) {
            return false;
        }
    }
    return true;
}

/// @brief Whether a byte is a space or a tab, as Swift's .whitespaces.
static bool is_blank(char c) {
    return c == ' ' || c == '\t';
}

/// @brief A copy of a piece of text without the spaces and tabs at its
/// ends.
static char *trimmed(const char *start, size_t length) {
    const char *end = start + length;
    while (start < end && is_blank(*start)) {
        start++;
    }
    while (end > start && is_blank(end[-1])) {
        end--;
    }
    return aember_copy(start, (size_t)(end - start));
}

/// @brief Splits text at each newline, keeping empty lines, as Swift's
/// components(separatedBy: "\n").
static bool split_lines(const char *text, aember_strings_t *lines) {
    const char *start = text;
    for (;;) {
        const char *newline = strchr(start, '\n');
        size_t length = newline != NULL ? (size_t)(newline - start) : strlen(start);
        if (!aember_strings_add_owned(lines, aember_copy(start, length))) {
            return false;
        }
        if (newline == NULL) {
            return true;
        }
        start = newline + 1;
    }
}

/// @brief Writes a key and a value, or null.
static void field_string_or_null(aember_json_writer_t *writer, const char *key, const char *text) {
    aember_json_key(writer, key);
    aember_json_string_value(writer, text);
}

// MARK: - Errors

void cargo_error_free(cargo_error_t *error) {
    free(error->message);
    free(error->extra_value);
    memset(error, 0, sizeof(*error));
}

void cargo_error_set(cargo_error_t *error, const char *code, const char *message, const char *extra_key, const char *extra_value) {
    cargo_error_free(error);
    error->code = code;
    error->message = copy(message != NULL ? message : "Out of memory.");
    error->extra_key = extra_key;
    error->extra_value = copy(extra_value);
}

void cargo_error_write(aember_json_writer_t *writer, const cargo_error_t *error) {
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "error", error->code != NULL ? error->code : "failed");
    aember_json_field_string(writer, "message", error->message != NULL ? error->message : "Out of memory.");
    if (error->extra_key != NULL) {
        field_string_or_null(writer, error->extra_key, error->extra_value);
    }
    if (error->change != NULL) {
        aember_json_key(writer, "change");
        aember_json_value(writer, error->change);
    }
    aember_json_end_object(writer);
}

// MARK: - Paths

/// @brief A path's components, without empty ones and ".", with ".."
/// taking the one before: the path standardized without the disk.
static bool path_components(const char *path, aember_strings_t *components) {
    const char *cursor = path;
    while (*cursor != '\0') {
        while (*cursor == '/') {
            cursor++;
        }
        const char *start = cursor;
        while (*cursor != '\0' && *cursor != '/') {
            cursor++;
        }
        size_t length = (size_t)(cursor - start);
        if (length == 0 || (length == 1 && start[0] == '.')) {
            continue;
        }
        if (length == 2 && start[0] == '.' && start[1] == '.') {
            if (components->count > 0) {
                components->count--;
                free(components->items[components->count]);
                components->items[components->count] = NULL;
            }
            continue;
        }
        if (!aember_strings_add_owned(components, aember_copy(start, length))) {
            return false;
        }
    }
    return !components->failed;
}

/// @brief Components joined with slashes, from one index.
static char *join_components(const aember_strings_t *components, size_t from, bool absolute) {
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    for (size_t i = from; i < components->count; i++) {
        if (absolute || i > from) {
            aember_buffer_append_string(&buffer, "/");
        }
        aember_buffer_append_string(&buffer, components->items[i]);
    }
    if (absolute && buffer.length == 0) {
        aember_buffer_append_string(&buffer, "/");
    }
    return aember_buffer_take(&buffer);
}

/// @brief A path standardized without the disk.
static char *standardized(const char *path) {
    aember_strings_t components;
    aember_strings_init(&components);
    char *result = path_components(path, &components) ? join_components(&components, 0, path[0] == '/') : NULL;
    aember_strings_free(&components);
    return result;
}

/// @brief The folder a path is in, without a trailing slash.
static char *parent_folder(const char *path) {
    size_t length = strlen(path);
    while (length > 1 && path[length - 1] == '/') {
        length--;
    }
    while (length > 0 && path[length - 1] != '/') {
        length--;
    }
    while (length > 1 && path[length - 1] == '/') {
        length--;
    }
    if (length == 0) {
        return copy(".");
    }
    return aember_copy(path, length);
}

/// @brief A path's last component.
static char *last_component(const char *path) {
    size_t length = strlen(path);
    while (length > 1 && path[length - 1] == '/') {
        length--;
    }
    size_t start = length;
    while (start > 0 && path[start - 1] != '/') {
        start--;
    }
    if (start == length) {
        return copy(length > 0 ? "/" : "");
    }
    return aember_copy(path + start, length - start);
}

char *cargo_display_path(const char *path, const char *folder) {
    aember_strings_t target;
    aember_strings_t base;
    aember_strings_init(&target);
    aember_strings_init(&base);
    char *result = NULL;
    if (path_components(path, &target) && path_components(folder, &base)) {
        size_t common = 0;
        while (common < target.count && common < base.count && strcmp(target.items[common], base.items[common]) == 0) {
            common++;
        }
        if (common == 0) {
            // Only the root in common: absolute reads better
            size_t length = strlen(path);
            while (length > 1 && path[length - 1] == '/') {
                length--;
            }
            result = aember_copy(path, length);
        } else {
            aember_buffer_t buffer;
            aember_buffer_init(&buffer);
            for (size_t i = common; i < base.count; i++) {
                aember_buffer_append_string(&buffer, buffer.length > 0 ? "/.." : "..");
            }
            for (size_t i = common; i < target.count; i++) {
                if (buffer.length > 0) {
                    aember_buffer_append_string(&buffer, "/");
                }
                aember_buffer_append_string(&buffer, target.items[i]);
            }
            if (buffer.length == 0) {
                aember_buffer_append_string(&buffer, ".");
            }
            result = aember_buffer_take(&buffer);
        }
    }
    aember_strings_free(&target);
    aember_strings_free(&base);
    return result;
}

// MARK: - cargo metadata

/// @brief Frees a list of dependencies.
static void dependencies_free(cargo_dependencies_t *dependencies) {
    for (size_t i = 0; i < dependencies->count; i++) {
        cargo_dependency_t *dependency = &dependencies->items[i];
        free(dependency->name);
        free(dependency->crate);
        free(dependency->rule_value);
        free(dependency->location);
    }
    free(dependencies->items);
    memset(dependencies, 0, sizeof(*dependencies));
}

/// @brief Adds a dependency to a list, which takes over its strings.
static bool dependencies_add(cargo_dependencies_t *dependencies, cargo_dependency_t dependency) {
    if (dependency.name == NULL || dependency.crate == NULL || dependency.rule_value == NULL || dependencies->failed) {
        dependencies->failed = true;
        free(dependency.name);
        free(dependency.crate);
        free(dependency.rule_value);
        free(dependency.location);
        return false;
    }
    if (dependencies->count == dependencies->capacity) {
        size_t capacity = dependencies->capacity < 8 ? 8 : dependencies->capacity * 2;
        cargo_dependency_t *items = realloc(dependencies->items, capacity * sizeof(cargo_dependency_t));
        if (items == NULL) {
            dependencies->failed = true;
            free(dependency.name);
            free(dependency.crate);
            free(dependency.rule_value);
            free(dependency.location);
            return false;
        }
        dependencies->items = items;
        dependencies->capacity = capacity;
    }
    dependencies->items[dependencies->count++] = dependency;
    return true;
}

const char *cargo_crate_name(const cargo_dependencies_t *dependencies, const char *name) {
    for (size_t i = dependencies->count; i > 0; i--) {
        if (strcmp(dependencies->items[i - 1].name, name) == 0) {
            return dependencies->items[i - 1].crate;
        }
    }
    return NULL;
}

/// @brief One package's dependencies from cargo metadata: in manifest
/// order, the same crate for several targets once.
/// @param package The package's object
/// @param folder Its folder, for path dependencies
/// @param dependencies Gets them
/// @return false out of memory
static bool read_dependencies(const aember_json_t *package, const char *folder, cargo_dependencies_t *dependencies) {
    const aember_json_t *entries = aember_json_get(package, "dependencies");
    if (!is_object_array(entries)) {
        return true;
    }
    for (size_t i = 0; i < aember_json_count(entries); i++) {
        const aember_json_t *entry = aember_json_at(entries, i);
        const char *crate = aember_json_get_string(entry, "name");
        if (crate == NULL) {
            continue;
        }
        const char *rename = aember_json_get_string(entry, "rename");
        const char *key = rename != NULL ? rename : crate;
        const char *kind_text = aember_json_get_string(entry, "kind");
        const char *kind = "normal";
        if (same(kind_text, "dev")) {
            kind = "dev";
        } else if (same(kind_text, "build")) {
            kind = "build";
        } else if (aember_json_type(aember_json_get(entry, "optional")) == AEMBER_JSON_BOOL && aember_json_bool(aember_json_get(entry, "optional"), false)) {
            kind = "optional";
        }
        // The same crate for several targets is one dependency
        bool seen = false;
        for (size_t j = 0; j < dependencies->count && !seen; j++) {
            seen = strcmp(dependencies->items[j].name, key) == 0 && strcmp(dependencies->items[j].kind, kind) == 0;
        }
        if (seen) {
            continue;
        }
        const char *path = aember_json_get_string(entry, "path");
        const char *requirement = aember_json_get_string(entry, "req");
        if (requirement == NULL) {
            requirement = "*";
        }
        cargo_dependency_t dependency = {.name = copy(key), .crate = copy(crate), .kind = kind};
        if (path != NULL && strcmp(requirement, "*") == 0) {
            dependency.rule_type = "path";
            dependency.rule_value = cargo_display_path(path, folder);
        } else {
            dependency.rule_type = "requirement";
            dependency.rule_value = copy(requirement);
        }
        const char *location = path != NULL ? path : aember_json_get_string(entry, "source");
        dependency.location = copy(location);
        if (location != NULL && dependency.location == NULL) {
            dependencies->failed = true;
        }
        if (!dependencies_add(dependencies, dependency)) {
            return false;
        }
    }
    return !dependencies->failed;
}

/// @brief Frees a member's strings.
static void member_free(cargo_member_t *member) {
    free(member->name);
    free(member->version);
    free(member->path);
    free(member->manifest);
    dependencies_free(&member->dependencies);
}

void cargo_metadata_free(cargo_metadata_t *metadata) {
    free(metadata->name);
    free(metadata->root);
    dependencies_free(&metadata->dependencies);
    for (size_t i = 0; i < metadata->member_count; i++) {
        member_free(&metadata->members[i]);
    }
    free(metadata->members);
    memset(metadata, 0, sizeof(*metadata));
}

/// @brief A package's manifest path, standardized, or NULL.
static char *package_manifest(const aember_json_t *package) {
    const char *path = aember_json_get_string(package, "manifest_path");
    return path != NULL ? standardized(path) : NULL;
}

bool cargo_parse_metadata(const char *json, size_t length, const char *manifest, const char *real_manifest, cargo_metadata_t *metadata, cargo_error_t *error) {
    memset(metadata, 0, sizeof(*metadata));
    aember_json_t *object = aember_json_parse(json, length);
    const aember_json_t *packages = aember_json_get(object, "packages");
    if (aember_json_type(object) != AEMBER_JSON_OBJECT || !is_object_array(packages)) {
        aember_json_free(object);
        cargo_error_set(error, "unreadable", "Couldn't read cargo metadata", NULL, NULL);
        return false;
    }
    char *target = standardized(real_manifest != NULL ? real_manifest : manifest);
    char *base = target != NULL ? parent_folder(target) : NULL;
    char *folder = parent_folder(manifest);
    bool ok = target != NULL && base != NULL && folder != NULL;
    const aember_json_t *root = NULL;
    for (size_t i = 0; ok && i < aember_json_count(packages) && root == NULL; i++) {
        char *path = package_manifest(aember_json_at(packages, i));
        if (same(path, target)) {
            root = aember_json_at(packages, i);
        }
        free(path);
    }
    if (ok) {
        const char *root_name = aember_json_get_string(root, "name");
        metadata->name = root_name != NULL ? copy(root_name) : last_component(folder);
        if (root_name != NULL) {
            const char *version = aember_json_get_string(root, "version");
            metadata->root = aember_format("%s %s", root_name, version != NULL ? version : "");
            ok = metadata->root != NULL;
        }
        ok = ok && metadata->name != NULL && read_dependencies(root, base, &metadata->dependencies);
        metadata->is_virtual = root == NULL;
    }
    size_t prefix_length = base != NULL ? strlen(base) : 0;
    for (size_t i = 0; ok && i < aember_json_count(packages); i++) {
        const aember_json_t *package = aember_json_at(packages, i);
        const char *name = aember_json_get_string(package, "name");
        char *path = package_manifest(package);
        if (path == NULL || strcmp(path, target) == 0 || name == NULL) {
            free(path);
            continue;
        }
        cargo_member_t *members = realloc(metadata->members, (metadata->member_count + 1) * sizeof(cargo_member_t));
        if (members == NULL) {
            free(path);
            ok = false;
            break;
        }
        metadata->members = members;
        cargo_member_t *member = &members[metadata->member_count++];
        memset(member, 0, sizeof(*member));
        member->manifest = path;
        char *member_folder = parent_folder(path);
        const char *relative = member_folder;
        if (member_folder != NULL && strncmp(member_folder, base, prefix_length) == 0 && member_folder[prefix_length] == '/') {
            relative = member_folder + prefix_length + 1;
        }
        const char *version = aember_json_get_string(package, "version");
        member->name = copy(name);
        member->version = copy(version != NULL ? version : "");
        member->path = copy(relative);
        ok = member_folder != NULL && member->name != NULL && member->version != NULL && member->path != NULL && read_dependencies(package, member_folder, &member->dependencies);
        free(member_folder);
    }
    // Sorted by path, keeping the order of equal ones
    for (size_t i = 1; ok && i < metadata->member_count; i++) {
        cargo_member_t member = metadata->members[i];
        size_t j = i;
        while (j > 0 && strcmp(member.path, metadata->members[j - 1].path) < 0) {
            metadata->members[j] = metadata->members[j - 1];
            j--;
        }
        metadata->members[j] = member;
    }
    free(target);
    free(base);
    free(folder);
    aember_json_free(object);
    if (!ok) {
        cargo_metadata_free(metadata);
        cargo_error_set(error, "failed", NULL, NULL, NULL);
    }
    return ok;
}

// MARK: - Cargo.lock

/// @brief The contents of a TOML basic string: "text", with a trailing
/// comma or not.
/// @return The contents, or NULL when it isn't quoted
static char *quoted(const char *text) {
    size_t length = strlen(text);
    if (length > 0 && text[length - 1] == ',') {
        length--;
    }
    if (length < 2 || text[0] != '"' || text[length - 1] != '"') {
        return NULL;
    }
    return aember_copy(text + 1, length - 2);
}

/// @brief Frees one lock package's strings.
static void lock_package_free(cargo_lock_package_t *package) {
    free(package->name);
    free(package->version);
    free(package->source);
    free(package->id);
    aember_strings_free(&package->dependencies);
}

void cargo_lock_free(cargo_lock_t *lock) {
    for (size_t i = 0; i < lock->count; i++) {
        lock_package_free(&lock->items[i]);
    }
    free(lock->items);
    lock->items = NULL;
    lock->count = 0;
}

/// @brief Ends the package being read: kept when it has a name.
static bool finish_package(cargo_lock_t *lock, cargo_lock_package_t *current, bool *reading) {
    if (!*reading) {
        return true;
    }
    *reading = false;
    if (current->name == NULL || current->name[0] == '\0') {
        lock_package_free(current);
        return true;
    }
    if (current->version == NULL) {
        current->version = copy("");
    }
    current->id = aember_format("%s %s", current->name, current->version != NULL ? current->version : "");
    cargo_lock_package_t *items = realloc(lock->items, (lock->count + 1) * sizeof(cargo_lock_package_t));
    if (items == NULL || current->id == NULL || current->version == NULL || current->dependencies.failed) {
        if (items != NULL) {
            lock->items = items;
        }
        lock_package_free(current);
        return false;
    }
    lock->items = items;
    lock->items[lock->count++] = *current;
    return true;
}

bool cargo_parse_lock(const char *text, cargo_lock_t *lock) {
    lock->items = NULL;
    lock->count = 0;
    aember_strings_t lines;
    aember_strings_init(&lines);
    bool ok = split_lines(text, &lines);
    cargo_lock_package_t current;
    memset(&current, 0, sizeof(current));
    bool reading = false;
    bool in_dependencies = false;
    for (size_t index = 0; ok && index < lines.count; index++) {
        char *line = trimmed(lines.items[index], strlen(lines.items[index]));
        if (line == NULL) {
            ok = false;
            break;
        }
        if (strcmp(line, "[[package]]") == 0) {
            ok = finish_package(lock, &current, &reading);
            memset(&current, 0, sizeof(current));
            aember_strings_init(&current.dependencies);
            reading = true;
            in_dependencies = false;
        } else if (line[0] == '[' && !in_dependencies) {
            ok = finish_package(lock, &current, &reading);
        } else if (reading && in_dependencies) {
            if (line[0] == ']') {
                in_dependencies = false;
            } else {
                char *value = quoted(line);
                if (value != NULL) {
                    aember_strings_add_owned(&current.dependencies, value);
                }
            }
        } else if (reading) {
            char *equals = strchr(line, '=');
            if (equals != NULL) {
                char *key = trimmed(line, (size_t)(equals - line));
                char *value = trimmed(equals + 1, strlen(equals + 1));
                if (key == NULL || value == NULL) {
                    ok = false;
                } else if (strcmp(key, "name") == 0 || strcmp(key, "version") == 0) {
                    char *inner = quoted(value);
                    char **field = strcmp(key, "name") == 0 ? &current.name : &current.version;
                    free(*field);
                    *field = inner != NULL ? inner : copy(value);
                } else if (strcmp(key, "source") == 0) {
                    free(current.source);
                    current.source = quoted(value);
                } else if (strcmp(key, "dependencies") == 0) {
                    size_t length = strlen(value);
                    if (length >= 2 && value[0] == '[' && value[length - 1] == ']') {
                        aember_strings_free(&current.dependencies);
                        const char *cursor = value + 1;
                        const char *end = value + length - 1;
                        while (cursor < end) {
                            const char *comma = memchr(cursor, ',', (size_t)(end - cursor));
                            const char *stop = comma != NULL ? comma : end;
                            if (stop > cursor) {
                                char *item = trimmed(cursor, (size_t)(stop - cursor));
                                char *inner = item != NULL ? quoted(item) : NULL;
                                if (inner != NULL) {
                                    aember_strings_add_owned(&current.dependencies, inner);
                                }
                                free(item);
                            }
                            cursor = stop + 1;
                        }
                    } else {
                        in_dependencies = true;
                    }
                }
                free(key);
                free(value);
            }
        }
        free(line);
    }
    if (ok) {
        ok = finish_package(lock, &current, &reading);
    } else if (reading) {
        lock_package_free(&current);
    }
    aember_strings_free(&lines);
    if (!ok) {
        cargo_lock_free(lock);
    }
    return ok;
}

// MARK: - Checkouts

cargo_folder_t *cargo_checkouts_add(cargo_folder_t **folders, size_t *count, const char *path) {
    char *owned = copy(path);
    cargo_folder_t *items = owned != NULL ? realloc(*folders, (*count + 1) * sizeof(cargo_folder_t)) : NULL;
    if (items == NULL) {
        free(owned);
        return NULL;
    }
    *folders = items;
    cargo_folder_t *folder = &items[(*count)++];
    folder->path = owned;
    aember_strings_init(&folder->names);
    return folder;
}

/// @brief Frees a list of folders.
static void folders_free(cargo_folder_t *folders, size_t count) {
    for (size_t i = 0; i < count; i++) {
        free(folders[i].path);
        aember_strings_free(&folders[i].names);
    }
    free(folders);
}

void cargo_checkouts_free(cargo_checkouts_t *checkouts) {
    folders_free(checkouts->registry, checkouts->registry_count);
    folders_free(checkouts->git, checkouts->git_count);
    memset(checkouts, 0, sizeof(*checkouts));
}

/// @brief Compares two folders by path, for qsort.
static int compare_folders(const void *a, const void *b) {
    const cargo_folder_t *const *left = a;
    const cargo_folder_t *const *right = b;
    return strcmp((*left)->path, (*right)->path);
}

/// @brief Folders sorted by path, as pointers the caller frees.
static const cargo_folder_t **sorted_folders(const cargo_folder_t *folders, size_t count) {
    const cargo_folder_t **sorted = malloc((count > 0 ? count : 1) * sizeof(cargo_folder_t *));
    if (sorted != NULL) {
        for (size_t i = 0; i < count; i++) {
            sorted[i] = &folders[i];
        }
        qsort(sorted, count, sizeof(cargo_folder_t *), compare_folders);
    }
    return sorted;
}

// MARK: - The Graph

char *cargo_git_source(const char *source, char **revision) {
    const char *text = aember_has_prefix(source, "git+") ? source + 4 : source;
    const char *hash = strchr(text, '#');
    size_t length = hash != NULL ? (size_t)(hash - text) : strlen(text);
    *revision = hash != NULL ? copy(hash + 1) : NULL;
    const char *query = memchr(text, '?', length);
    if (query != NULL) {
        length = (size_t)(query - text);
    }
    return aember_copy(text, length);
}

/// @brief The lock's only package of a name's id, or NULL when it has
/// none or several.
static const char *unique_id(const cargo_lock_t *lock, const char *name) {
    const char *found = NULL;
    for (size_t i = 0; i < lock->count; i++) {
        if (strcmp(lock->items[i].name, name) == 0) {
            if (found != NULL) {
                return NULL;
            }
            found = lock->items[i].id;
        }
    }
    return found;
}

/// @brief The id a lock's dependency entry names: "name version" as
/// written, else the lock's only package of the name.
/// @return The id, the caller's to free, or NULL
static char *resolve_reference(const cargo_lock_t *lock, const char *reference) {
    aember_strings_t parts;
    aember_strings_init(&parts);
    char *result = NULL;
    const char *cursor = reference;
    while (*cursor != '\0' && parts.count < 2) {
        while (*cursor == ' ') {
            cursor++;
        }
        const char *start = cursor;
        while (*cursor != '\0' && *cursor != ' ') {
            cursor++;
        }
        if (cursor > start) {
            aember_strings_add_owned(&parts, aember_copy(start, (size_t)(cursor - start)));
        }
    }
    if (parts.count >= 2) {
        result = aember_format("%s %s", parts.items[0], parts.items[1]);
    } else if (parts.count == 1) {
        result = copy(unique_id(lock, parts.items[0]));
    }
    aember_strings_free(&parts);
    return result;
}

/// @brief Resolves a lock package's dependency entries into ids.
static void resolve_all(const cargo_lock_t *lock, const aember_strings_t *references, aember_strings_t *ids) {
    for (size_t i = 0; i < references->count; i++) {
        char *id = resolve_reference(lock, references->items[i]);
        if (id != NULL) {
            aember_strings_add_owned(ids, id);
        }
    }
}

/// @brief Writes a rule.
static void write_rule(aember_json_writer_t *writer, const char *type, const char *value) {
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "type", type);
    aember_json_field_string(writer, "value", value);
    aember_json_end_object(writer);
}

/// @brief Writes dependencies, resolved by a package's ids when a lock is
/// given.
/// @param writer The writer
/// @param dependencies The dependencies
/// @param lock The lock, or NULL
/// @param ids The ids the package's lock entry resolves to
static void write_dependencies(aember_json_writer_t *writer, const cargo_dependencies_t *dependencies, const cargo_lock_t *lock, const aember_strings_t *ids) {
    aember_json_begin_array(writer);
    for (size_t i = 0; i < dependencies->count; i++) {
        const cargo_dependency_t *dependency = &dependencies->items[i];
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "name", dependency->name);
        aember_json_key(writer, "rule");
        write_rule(writer, dependency->rule_type, dependency->rule_value);
        aember_json_field_string(writer, "kind", dependency->kind);
        aember_json_field_string(writer, "location", dependency->location);
        if (lock != NULL) {
            const char *crate = cargo_crate_name(dependencies, dependency->name);
            if (crate == NULL) {
                crate = dependency->name;
            }
            size_t crate_length = strlen(crate);
            const char *resolved = NULL;
            for (size_t j = 0; ids != NULL && j < ids->count && resolved == NULL; j++) {
                if (strncmp(ids->items[j], crate, crate_length) == 0 && ids->items[j][crate_length] == ' ') {
                    resolved = ids->items[j];
                }
            }
            aember_json_field_string(writer, "resolvedID", resolved != NULL ? resolved : unique_id(lock, crate));
        }
        aember_json_end_object(writer);
    }
    aember_json_end_array(writer);
}

/// @brief The name a git repository's checkouts start with: its URL's
/// last component without an extension.
static char *repository_name(const char *url, const char *fallback) {
    const char *scheme = strstr(url, "://");
    if (scheme == NULL) {
        return copy(fallback);
    }
    const char *path = strchr(scheme + 3, '/');
    if (path == NULL) {
        return copy("");
    }
    char *last = last_component(path);
    char *dot = last != NULL ? strrchr(last, '.') : NULL;
    if (dot != NULL && dot != last) {
        *dot = '\0';
    }
    return last;
}

void cargo_write_graph(aember_json_writer_t *writer, const cargo_metadata_t *metadata, const cargo_lock_t *lock, const cargo_checkouts_t *checkouts) {
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "rootName", metadata->name);
    aember_json_field_bool(writer, "isResolved", lock != NULL);
    aember_json_field_bool(writer, "hasEdges", lock != NULL);
    aember_json_field_bool(writer, "isWorkspaceOnly", metadata->is_virtual);
    aember_json_field_strings(writer, "targets", NULL);
    if (lock == NULL) {
        aember_json_key(writer, "dependencies");
        write_dependencies(writer, &metadata->dependencies, NULL, NULL);
        aember_json_key(writer, "packages");
        aember_json_begin_array(writer);
        aember_json_end_array(writer);
        aember_json_key(writer, "members");
        aember_json_begin_array(writer);
        for (size_t i = 0; i < metadata->member_count; i++) {
            const cargo_member_t *member = &metadata->members[i];
            aember_json_begin_object(writer);
            aember_json_field_string(writer, "name", member->name);
            aember_json_field_string(writer, "path", member->path);
            aember_json_field_string(writer, "manifest", member->manifest);
            aember_json_key(writer, "dependencies");
            write_dependencies(writer, &member->dependencies, NULL, NULL);
            aember_json_field_bool(writer, "hasName", true);
            aember_json_end_object(writer);
        }
        aember_json_end_array(writer);
        aember_json_end_object(writer);
        return;
    }
    // The root's lock entry resolves the direct dependencies
    aember_strings_t root_ids;
    aember_strings_init(&root_ids);
    for (size_t i = 0; i < lock->count; i++) {
        if (lock->items[i].source == NULL && same(lock->items[i].id, metadata->root)) {
            resolve_all(lock, &lock->items[i].dependencies, &root_ids);
        }
    }
    aember_json_key(writer, "dependencies");
    write_dependencies(writer, &metadata->dependencies, lock, &root_ids);
    aember_strings_free(&root_ids);

    const cargo_folder_t **registry = sorted_folders(checkouts->registry, checkouts->registry_count);
    const cargo_folder_t **git = sorted_folders(checkouts->git, checkouts->git_count);
    if (registry == NULL || git == NULL) {
        writer->failed = true;
    }
    aember_strings_t package_ids;
    aember_strings_init(&package_ids);
    aember_json_key(writer, "packages");
    aember_json_begin_array(writer);
    for (size_t i = 0; i < lock->count && registry != NULL && git != NULL; i++) {
        const cargo_lock_package_t *package = &lock->items[i];
        if (same(package->id, metadata->root) && package->source == NULL) {
            continue;
        }
        aember_strings_add(&package_ids, package->id);
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "id", package->id);
        aember_json_field_string(writer, "name", package->name);
        aember_json_field_string(writer, "version", package->version);
        aember_strings_t ids;
        aember_strings_init(&ids);
        resolve_all(lock, &package->dependencies, &ids);
        aember_json_field_strings(writer, "dependencies", aember_strings_list(&ids));
        aember_strings_free(&ids);
        aember_json_key(writer, "source");
        if (package->source != NULL && aember_has_prefix(package->source, "git+")) {
            char *revision = NULL;
            char *url = cargo_git_source(package->source, &revision);
            write_rule(writer, "git", url);
            aember_json_field_string(writer, "revision", revision);
            if (revision != NULL && url != NULL) {
                char *name = repository_name(url, package->name);
                char *short_revision = aember_copy(revision, strlen(revision) < 7 ? strlen(revision) : 7);
                for (size_t j = 0; name != NULL && short_revision != NULL && j < checkouts->git_count; j++) {
                    const char *folder_path = git[j]->path;
                    char *folder_name = last_component(folder_path);
                    bool matches = folder_name != NULL && strncmp(folder_name, name, strlen(name)) == 0 && folder_name[strlen(name)] == '-' && aember_strings_contains(&git[j]->names, short_revision);
                    free(folder_name);
                    if (matches) {
                        char *checkout = aember_path_join(folder_path, short_revision);
                        aember_json_field_string(writer, "checkout", checkout);
                        free(checkout);
                        break;
                    }
                }
                free(name);
                free(short_revision);
            }
            free(url);
            free(revision);
        } else if (package->source != NULL) {
            aember_buffer_t value;
            aember_buffer_init(&value);
            for (const char *cursor = package->source; *cursor != '\0';) {
                if (aember_has_prefix(cursor, "registry+")) {
                    cursor += strlen("registry+");
                } else {
                    aember_buffer_append(&value, cursor, 1);
                    cursor++;
                }
            }
            char *registry_value = aember_buffer_take(&value);
            write_rule(writer, "registry", registry_value != NULL ? registry_value : "");
            free(registry_value);
            char *folder = aember_format("%s-%s", package->name, package->version);
            for (size_t j = 0; folder != NULL && j < checkouts->registry_count; j++) {
                if (aember_strings_contains(&registry[j]->names, folder)) {
                    char *checkout = aember_path_join(registry[j]->path, folder);
                    aember_json_field_string(writer, "checkout", checkout);
                    free(checkout);
                    break;
                }
            }
            free(folder);
        } else {
            const cargo_member_t *member = NULL;
            for (size_t j = 0; j < metadata->member_count && member == NULL; j++) {
                if (strcmp(metadata->members[j].name, package->name) == 0) {
                    member = &metadata->members[j];
                }
            }
            if (member != NULL && strcmp(member->version, package->version) != 0) {
                member = NULL;
            }
            // A path dependency's location is its folder; others' is
            // their registry or git source
            const char *direct = NULL;
            for (size_t j = 0; member == NULL && j < metadata->dependencies.count && direct == NULL; j++) {
                const cargo_dependency_t *dependency = &metadata->dependencies.items[j];
                const char *crate = cargo_crate_name(&metadata->dependencies, dependency->name);
                if (dependency->location != NULL && dependency->location[0] == '/' && strcmp(crate != NULL ? crate : dependency->name, package->name) == 0) {
                    direct = dependency->location;
                }
            }
            if (member != NULL) {
                write_rule(writer, "path", member->path);
                char *checkout = parent_folder(member->manifest);
                aember_json_field_string(writer, "checkout", checkout);
                free(checkout);
            } else if (direct != NULL) {
                write_rule(writer, "path", direct);
                aember_json_field_string(writer, "checkout", direct);
            } else {
                write_rule(writer, "path", "");
            }
        }
        aember_json_end_object(writer);
    }
    aember_json_end_array(writer);

    aember_json_key(writer, "members");
    aember_json_begin_array(writer);
    for (size_t i = 0; i < metadata->member_count; i++) {
        const cargo_member_t *member = &metadata->members[i];
        char *member_id = aember_format("%s %s", member->name, member->version);
        aember_strings_t ids;
        aember_strings_init(&ids);
        for (size_t j = 0; member_id != NULL && j < lock->count; j++) {
            if (lock->items[j].source == NULL && strcmp(lock->items[j].id, member_id) == 0) {
                resolve_all(lock, &lock->items[j].dependencies, &ids);
                break;
            }
        }
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "name", member->name);
        aember_json_field_string(writer, "path", member->path);
        aember_json_field_string(writer, "manifest", member->manifest);
        aember_json_key(writer, "dependencies");
        write_dependencies(writer, &member->dependencies, lock, &ids);
        if (member_id != NULL && aember_strings_contains(&package_ids, member_id)) {
            aember_json_field_string(writer, "packageID", member_id);
        }
        aember_json_field_bool(writer, "hasName", true);
        aember_json_end_object(writer);
        aember_strings_free(&ids);
        free(member_id);
    }
    aember_json_end_array(writer);
    aember_json_end_object(writer);
    aember_strings_free(&package_ids);
    free(registry);
    free(git);
}

// MARK: - The Declaration

int64_t cargo_declaration_line(const char *name, const char *kind, const char *manifest) {
    const char *table = "dependencies";
    if (same(kind, "dev")) {
        table = "dev-dependencies";
    } else if (same(kind, "build")) {
        table = "build-dependencies";
    }
    char *dotted = aember_format("%s.%s", table, name);
    char *suffixed = aember_format(".%s.%s", table, name);
    char *table_suffix = aember_format(".%s", table);
    char *quoted_key = aember_format("\"%s\"", name);
    aember_strings_t lines;
    aember_strings_init(&lines);
    int64_t found = 0;
    if (dotted != NULL && suffixed != NULL && table_suffix != NULL && quoted_key != NULL && split_lines(manifest, &lines)) {
        bool in_table = false;
        for (size_t index = 0; index < lines.count && found == 0; index++) {
            char *line = trimmed(lines.items[index], strlen(lines.items[index]));
            if (line == NULL) {
                break;
            }
            if (line[0] == '[') {
                const char *start = line;
                const char *end = line + strlen(line);
                while (start < end && (*start == '[' || *start == ']' || *start == ' ')) {
                    start++;
                }
                while (end > start && (end[-1] == '[' || end[-1] == ']' || end[-1] == ' ')) {
                    end--;
                }
                char *header = aember_copy(start, (size_t)(end - start));
                if (header != NULL && (strcmp(header, dotted) == 0 || aember_has_suffix(header, suffixed))) {
                    found = (int64_t)index + 1;
                }
                in_table = header != NULL && (strcmp(header, table) == 0 || aember_has_suffix(header, table_suffix));
                free(header);
                free(line);
                continue;
            }
            const char *candidates[] = {name, quoted_key};
            for (size_t i = 0; in_table && i < 2 && found == 0; i++) {
                if (aember_has_prefix(line, candidates[i])) {
                    const char *rest = line + strlen(candidates[i]);
                    while (is_blank(*rest)) {
                        rest++;
                    }
                    if (*rest == '=' || *rest == '.') {
                        found = (int64_t)index + 1;
                    }
                }
            }
            free(line);
        }
    }
    aember_strings_free(&lines);
    free(dotted);
    free(suffixed);
    free(table_suffix);
    free(quoted_key);
    return found;
}

// MARK: - Changes

/// @brief Whether a value would read as an option: empty, starting with
/// "-", or spanning lines.
static bool is_invalid_argument(const char *value) {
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

/// @brief Checks a value before it goes on a command line.
/// @return Whether it may, with invalidArgument set when not
static bool checked(const char *value, cargo_error_t *error) {
    if (!is_invalid_argument(value)) {
        return true;
    }
    char *message = aember_format("\xE2\x80\x9C%s\xE2\x80\x9D can\xE2\x80\x99t be passed to the package manager: it is empty, starts with \xE2\x80\x9C-\xE2\x80\x9D or spans lines.", value != NULL ? value : "");
    cargo_error_set(error, "invalidArgument", message, "value", value != NULL ? value : "");
    free(message);
    return false;
}

/// @brief A change's title, as the Builds log shows it.
static char *change_title(const aember_json_t *change) {
    const char *type = aember_json_get_string(change, "type");
    if (same(type, "add")) {
        const char *name = aember_json_get_string(aember_json_get(change, "spec"), "name");
        return aember_format("Add %s", name != NULL ? name : "");
    }
    if (same(type, "remove")) {
        const char *name = aember_json_get_string(change, "name");
        return aember_format("Remove %s", name != NULL ? name : "");
    }
    if (same(type, "changeRule")) {
        const char *name = aember_json_get_string(change, "name");
        return aember_format("Change Version Rule of %s", name != NULL ? name : "");
    }
    if (same(type, "update")) {
        const aember_json_t *names = aember_json_get(change, "names");
        size_t count = aember_json_count(names);
        if (count == 0) {
            return copy("Update All Packages");
        }
        aember_buffer_t buffer;
        aember_buffer_init(&buffer);
        aember_buffer_append_string(&buffer, "Update ");
        for (size_t i = 0; i < count; i++) {
            const char *name = aember_json_string(aember_json_at(names, i));
            if (i > 0) {
                aember_buffer_append_string(&buffer, count == 2 ? " and " : (i == count - 1 ? ", and " : ", "));
            }
            aember_buffer_append_string(&buffer, name != NULL ? name : "");
        }
        return aember_buffer_take(&buffer);
    }
    return copy("Resolve Packages");
}

/// @brief Sets cannotMake for a change Cargo can't make.
/// @return false
static bool cannot_make(const aember_json_t *change, cargo_error_t *error) {
    char *title = change_title(change);
    char *message = aember_format("Cargo can\xE2\x80\x99t do this: %s.", title != NULL ? title : "");
    cargo_error_set(error, "cannotMake", message, "tool", "Cargo");
    error->change = change;
    free(message);
    free(title);
    return false;
}

/// @brief The flag for a change's type.
static unsigned capability(const char *type) {
    if (same(type, "add")) {
        return CARGO_CAN_ADD;
    }
    if (same(type, "remove")) {
        return CARGO_CAN_REMOVE;
    }
    if (same(type, "update")) {
        return CARGO_CAN_UPDATE;
    }
    if (same(type, "changeRule")) {
        return CARGO_CAN_CHANGE_RULE;
    }
    if (same(type, "resolve")) {
        return CARGO_CAN_RESOLVE;
    }
    return 0;
}

unsigned cargo_capabilities(const aember_json_t *graph, const char *member) {
    if (aember_json_is_null(graph)) {
        return CARGO_CAN_RESOLVE;
    }
    if (member != NULL) {
        const aember_json_t *members = aember_json_get(graph, "members");
        for (size_t i = 0; i < aember_json_count(members); i++) {
            if (same(aember_json_get_string(aember_json_at(members, i), "path"), member)) {
                return CARGO_CAN_ALL;
            }
        }
        return 0;
    }
    return aember_json_bool(aember_json_get(graph, "isWorkspaceOnly"), false) ? CARGO_CAN_UPDATE | CARGO_CAN_RESOLVE : CARGO_CAN_ALL;
}

/// @brief A rule as a Cargo requirement string: a requirement as written,
/// from: as ^, upToNextMinor as ~, exact as =.
/// @return The requirement, the caller's to free, or NULL for ranges,
/// branches, revisions and paths
static char *requirement_string(const aember_json_t *rule) {
    const char *type = aember_json_get_string(rule, "type");
    const char *value = aember_json_get_string(rule, "value");
    if (value == NULL) {
        value = "";
    }
    if (same(type, "requirement")) {
        return copy(value);
    }
    if (same(type, "upToNextMajor")) {
        return aember_format("^%s", value);
    }
    if (same(type, "upToNextMinor")) {
        return aember_format("~%s", value);
    }
    if (same(type, "exact")) {
        return aember_format("=%s", value);
    }
    return NULL;
}

/// @brief Adds cargo add's flag for a kind.
static void add_kind_arguments(aember_strings_t *arguments, const char *kind) {
    if (same(kind, "dev")) {
        aember_strings_add(arguments, "--dev");
    } else if (same(kind, "build")) {
        aember_strings_add(arguments, "--build");
    } else if (same(kind, "optional")) {
        aember_strings_add(arguments, "--optional");
    }
}

/// @brief A direct dependency of a list by name, and kind when given.
static const aember_json_t *find_dependency(const aember_json_t *dependencies, const char *name, const char *kind) {
    for (size_t i = 0; i < aember_json_count(dependencies); i++) {
        const aember_json_t *dependency = aember_json_at(dependencies, i);
        if (same(aember_json_get_string(dependency, "name"), name) && (kind == NULL || same(aember_json_get_string(dependency, "kind"), kind))) {
            return dependency;
        }
    }
    return NULL;
}

/// @brief The name of the package a resolved id is in the graph, or NULL.
static const char *package_name(const aember_json_t *graph, const char *id) {
    const aember_json_t *packages = aember_json_get(graph, "packages");
    for (size_t i = 0; id != NULL && i < aember_json_count(packages); i++) {
        const aember_json_t *package = aember_json_at(packages, i);
        if (same(aember_json_get_string(package, "id"), id)) {
            return aember_json_get_string(package, "name");
        }
    }
    return NULL;
}

/// @brief The arguments of the root's command for a change, before a
/// member's --package.
/// @return Whether they were made, with error set when not
static bool root_arguments(const aember_json_t *change, const aember_json_t *graph, const aember_json_t *member, aember_strings_t *arguments, cargo_error_t *error) {
    const char *type = aember_json_get_string(change, "type");
    const char *kind = aember_json_get_string(change, "kind");
    if (kind == NULL) {
        kind = "normal";
    }
    if (same(type, "add")) {
        const aember_json_t *spec = aember_json_get(change, "spec");
        const aember_json_t *rule = aember_json_get(spec, "rule");
        const char *name = aember_json_get_string(spec, "name");
        aember_strings_add(arguments, "add");
        if (!checked(name, error)) {
            return false;
        }
        const char *rule_type = aember_json_get_string(rule, "type");
        const char *value = aember_json_get_string(rule, "value");
        if (aember_json_is_null(rule)) {
            aember_strings_add(arguments, name);
        } else if (same(rule_type, "path")) {
            if (!checked(value, error)) {
                return false;
            }
            aember_strings_add(arguments, "--path");
            aember_strings_add(arguments, value);
        } else if (same(rule_type, "branch") || same(rule_type, "revision")) {
            if (!checked(value, error)) {
                return false;
            }
            aember_strings_add(arguments, "--git");
            aember_strings_add(arguments, name);
            aember_strings_add(arguments, same(rule_type, "branch") ? "--branch" : "--rev");
            aember_strings_add(arguments, value);
        } else {
            char *requirement = requirement_string(rule);
            if (requirement == NULL) {
                return cannot_make(change, error);
            }
            bool valid = checked(requirement, error);
            if (valid) {
                aember_strings_add_owned(arguments, aember_format("%s@%s", name, requirement));
            }
            free(requirement);
            if (!valid) {
                return false;
            }
        }
        add_kind_arguments(arguments, kind);
        return true;
    }
    if (same(type, "remove")) {
        const char *name = aember_json_get_string(change, "name");
        if (!checked(name, error)) {
            return false;
        }
        aember_strings_add(arguments, "remove");
        aember_strings_add(arguments, name);
        if (same(kind, "dev") || same(kind, "build")) {
            add_kind_arguments(arguments, kind);
        }
        return true;
    }
    if (same(type, "update")) {
        const aember_json_t *names = aember_json_get(change, "names");
        aember_strings_add(arguments, "update");
        for (size_t i = 0; i < aember_json_count(names); i++) {
            // Updated by crate, not by a renamed key
            const char *name = aember_json_string(aember_json_at(names, i));
            const aember_json_t *dependency = name != NULL ? find_dependency(aember_json_get(graph, "dependencies"), name, NULL) : NULL;
            const char *crate = package_name(graph, aember_json_get_string(dependency, "resolvedID"));
            if (crate == NULL) {
                crate = name;
            }
            if (!checked(crate, error)) {
                return false;
            }
            aember_strings_add(arguments, crate);
        }
        return true;
    }
    if (same(type, "changeRule")) {
        const char *name = aember_json_get_string(change, "name");
        const aember_json_t *list = !aember_json_is_null(member) ? aember_json_get(member, "dependencies") : aember_json_get(graph, "dependencies");
        const aember_json_t *dependency = name != NULL ? find_dependency(list, name, kind) : NULL;
        // A path dependency has no rule to change
        bool is_path = same(aember_json_get_string(aember_json_get(dependency, "rule"), "type"), "path");
        char *requirement = dependency != NULL && !is_path ? requirement_string(aember_json_get(change, "rule")) : NULL;
        if (requirement == NULL) {
            return cannot_make(change, error);
        }
        const char *crate = package_name(graph, aember_json_get_string(dependency, "resolvedID"));
        if (crate == NULL) {
            crate = name;
        }
        bool valid = checked(crate, error) && checked(requirement, error);
        if (valid) {
            aember_strings_add(arguments, "add");
            aember_strings_add_owned(arguments, aember_format("%s@%s", crate, requirement));
        }
        free(requirement);
        if (!valid) {
            return false;
        }
        if (strcmp(crate, name) != 0) {
            if (!checked(name, error)) {
                return false;
            }
            aember_strings_add(arguments, "--rename");
            aember_strings_add(arguments, name);
        }
        if (same(kind, "dev") || same(kind, "build")) {
            add_kind_arguments(arguments, kind);
        }
        return true;
    }
    if (same(type, "resolve")) {
        aember_strings_add(arguments, "fetch");
        return true;
    }
    return cannot_make(change, error);
}

bool cargo_write_command(aember_json_writer_t *writer, const aember_json_t *change, const aember_json_t *graph, const aember_json_t *member, cargo_error_t *error) {
    const char *type = aember_json_get_string(change, "type");
    const char *member_path = !aember_json_is_null(member) ? aember_json_get_string(member, "path") : NULL;
    if (!aember_json_is_null(member) && member_path == NULL) {
        member_path = "";
    }
    if ((cargo_capabilities(graph, member_path) & capability(type)) == 0) {
        return cannot_make(change, error);
    }
    aember_strings_t arguments;
    aember_strings_init(&arguments);
    if (!root_arguments(change, graph, member, &arguments, error)) {
        aember_strings_free(&arguments);
        return false;
    }
    if (member_path != NULL && (same(type, "add") || same(type, "remove") || same(type, "changeRule"))) {
        const char *name = aember_json_get_string(member, "name");
        if (!checked(name, error)) {
            aember_strings_free(&arguments);
            return false;
        }
        aember_strings_add(&arguments, "--package");
        aember_strings_add(&arguments, name);
    }
    if (arguments.failed) {
        aember_strings_free(&arguments);
        cargo_error_set(error, "failed", NULL, NULL, NULL);
        return false;
    }
    aember_json_begin_object(writer);
    aember_json_key(writer, "manifestText");
    aember_json_null_value(writer);
    aember_json_key(writer, "steps");
    aember_json_begin_array(writer);
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "executable", "cargo");
    aember_json_field_strings(writer, "arguments", aember_strings_list(&arguments));
    aember_json_end_object(writer);
    aember_json_end_array(writer);
    aember_json_end_object(writer);
    aember_strings_free(&arguments);
    return true;
}

// MARK: - Checks

/// @brief The graph's package of a name, and version when given.
static const aember_json_t *find_package(const aember_json_t *graph, const char *name, const char *version) {
    const aember_json_t *packages = aember_json_get(graph, "packages");
    for (size_t i = 0; i < aember_json_count(packages); i++) {
        const aember_json_t *package = aember_json_at(packages, i);
        if (same(aember_json_get_string(package, "name"), name) && (version == NULL || same(aember_json_get_string(package, "version"), version))) {
            return package;
        }
    }
    return NULL;
}

/// @brief Whether a byte is whitespace, as \s matches.
static bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\v' || c == '\f';
}

/// @brief Skips whitespace, needing at least one when asked.
static const char *skip_spaces(const char *cursor, bool needed) {
    const char *start = cursor;
    while (is_space(*cursor)) {
        cursor++;
    }
    return needed && cursor == start ? NULL : cursor;
}

/// @brief Reads a run of non-space bytes.
static const char *word(const char *cursor, const char **start, size_t *length) {
    *start = cursor;
    while (*cursor != '\0' && !is_space(*cursor)) {
        cursor++;
    }
    *length = (size_t)(cursor - *start);
    return *length > 0 ? cursor : NULL;
}

void cargo_write_dry_run(aember_json_writer_t *writer, const char *text, const aember_json_t *graph) {
    aember_strings_t lines;
    aember_strings_init(&lines);
    // Lines end at any newline, as .newlines splits them
    const char *start = text;
    for (const char *cursor = text;; cursor++) {
        if (*cursor == '\n' || *cursor == '\r' || *cursor == '\0') {
            aember_strings_add_owned(&lines, aember_copy(start, (size_t)(cursor - start)));
            if (*cursor == '\0') {
                break;
            }
            start = cursor + 1;
        }
    }
    for (size_t index = 0; index < lines.count; index++) {
        // ^\s*(Updating|Unchanged)\s+(\S+)\s+v(\S+)(?:\s+->\s+v(\S+))?
        // (?:\s+\((?:available|latest):\s+v([^)\s]+)\))?\s*$
        const char *cursor = skip_spaces(lines.items[index], false);
        if (aember_has_prefix(cursor, "Updating")) {
            cursor += strlen("Updating");
        } else if (aember_has_prefix(cursor, "Unchanged")) {
            cursor += strlen("Unchanged");
        } else {
            continue;
        }
        const char *name;
        const char *current;
        size_t name_length;
        size_t current_length;
        cursor = skip_spaces(cursor, true);
        cursor = cursor != NULL ? word(cursor, &name, &name_length) : NULL;
        cursor = cursor != NULL ? skip_spaces(cursor, true) : NULL;
        if (cursor == NULL || *cursor != 'v') {
            continue;
        }
        cursor = word(cursor + 1, &current, &current_length);
        if (cursor == NULL) {
            continue;
        }
        const char *compatible = NULL;
        size_t compatible_length = 0;
        const char *arrow = skip_spaces(cursor, true);
        if (arrow != NULL && aember_has_prefix(arrow, "->")) {
            const char *version = skip_spaces(arrow + 2, true);
            if (version != NULL && *version == 'v') {
                const char *after = word(version + 1, &compatible, &compatible_length);
                if (after != NULL) {
                    cursor = after;
                } else {
                    compatible = NULL;
                }
            }
        }
        const char *latest = NULL;
        size_t latest_length = 0;
        const char *open = skip_spaces(cursor, true);
        if (open != NULL && *open == '(') {
            const char *label = open + 1;
            if (aember_has_prefix(label, "available:")) {
                label += strlen("available:");
            } else if (aember_has_prefix(label, "latest:")) {
                label += strlen("latest:");
            } else {
                label = NULL;
            }
            label = label != NULL ? skip_spaces(label, true) : NULL;
            if (label != NULL && *label == 'v') {
                const char *version = label + 1;
                const char *end = version;
                while (*end != '\0' && *end != ')' && !is_space(*end)) {
                    end++;
                }
                if (end > version && *end == ')') {
                    latest = version;
                    latest_length = (size_t)(end - version);
                    cursor = end + 1;
                }
            }
        }
        cursor = skip_spaces(cursor, false);
        if (*cursor != '\0') {
            continue;
        }
        char *name_text = aember_copy(name, name_length);
        char *current_text = aember_copy(current, current_length);
        const aember_json_t *package = name_text != NULL && current_text != NULL ? find_package(graph, name_text, current_text) : NULL;
        if (package != NULL && (compatible != NULL || latest != NULL)) {
            aember_json_begin_object(writer);
            aember_json_field_string(writer, "packageID", aember_json_get_string(package, "id"));
            aember_json_field_string(writer, "current", current_text);
            if (compatible != NULL) {
                aember_json_key(writer, "compatible");
                aember_json_string_bytes(writer, compatible, compatible_length);
            }
            aember_json_key(writer, "latest");
            if (latest != NULL) {
                aember_json_string_bytes(writer, latest, latest_length);
            } else {
                aember_json_string_bytes(writer, compatible, compatible_length);
            }
            aember_json_end_object(writer);
        }
        free(name_text);
        free(current_text);
    }
    aember_strings_free(&lines);
}

/// @brief Whether text can be a URL: not empty, without spaces or
/// control characters.
static bool is_url(const char *text) {
    if (text == NULL || text[0] == '\0') {
        return false;
    }
    for (const unsigned char *c = (const unsigned char *)text; *c != '\0'; c++) {
        if (*c <= ' ' || *c == '"' || *c == '<' || *c == '>' || *c == '\\' || *c == '^' || *c == '`' || *c == '{' || *c == '|' || *c == '}' || *c == 0x7F) {
            return false;
        }
    }
    return true;
}

void cargo_write_audit(aember_json_writer_t *writer, const aember_json_t *report, const aember_json_t *graph) {
    const aember_json_t *list = aember_json_get(aember_json_get(report, "vulnerabilities"), "list");
    if (!is_object_array(list)) {
        return;
    }
    for (size_t i = 0; i < aember_json_count(list); i++) {
        const aember_json_t *entry = aember_json_at(list, i);
        const aember_json_t *advisory = aember_json_get(entry, "advisory");
        const aember_json_t *package = aember_json_get(entry, "package");
        const char *identifier = aember_json_get_string(advisory, "id");
        const char *name = aember_json_get_string(package, "name");
        if (aember_json_type(advisory) != AEMBER_JSON_OBJECT || aember_json_type(package) != AEMBER_JSON_OBJECT || identifier == NULL || name == NULL) {
            continue;
        }
        const aember_json_t *resolved = find_package(graph, name, aember_json_get_string(package, "version"));
        if (resolved == NULL) {
            continue;
        }
        const char *url = aember_json_get_string(advisory, "url");
        char *fallback = is_url(url) ? NULL : aember_format("https://rustsec.org/advisories/%s", identifier);
        const char *title = aember_json_get_string(advisory, "title");
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "packageID", aember_json_get_string(resolved, "id"));
        aember_json_field_string(writer, "version", aember_json_get_string(resolved, "version"));
        aember_json_field_string(writer, "identifier", identifier);
        aember_json_field_string(writer, "title", title != NULL ? title : identifier);
        aember_json_field_string(writer, "url", fallback != NULL ? fallback : url);
        aember_json_end_object(writer);
        free(fallback);
    }
}

char *cargo_tool_problem(const char *command, const char *message) {
    const char *cursor = message != NULL ? message : "";
    while (*cursor != '\0') {
        const char *end = cursor;
        while (*end != '\0' && *end != '\n' && *end != '\r') {
            end++;
        }
        for (const char *c = cursor; c < end; c++) {
            if (!is_blank(*c)) {
                return aember_copy(cursor, (size_t)(end - cursor));
            }
        }
        cursor = *end != '\0' ? end + 1 : end;
    }
    return aember_format("%s failed", command);
}

// MARK: - crates.io

/// @brief A copy of text without whitespace and newlines at its ends.
static char *trimmed_text(const char *text) {
    const char *start = text;
    const char *end = text + strlen(text);
    while (start < end && (is_space(*start) || *start == '\n' || *start == '\r')) {
        start++;
    }
    while (end > start && (is_space(end[-1]) || end[-1] == '\n' || end[-1] == '\r')) {
        end--;
    }
    return aember_copy(start, (size_t)(end - start));
}

bool cratesio_write_search(aember_json_writer_t *writer, const aember_json_t *answer) {
    const aember_json_t *crates = aember_json_get(answer, "crates");
    if (!is_object_array(crates)) {
        return false;
    }
    aember_json_begin_object(writer);
    aember_json_key(writer, "results");
    aember_json_begin_array(writer);
    for (size_t i = 0; i < aember_json_count(crates); i++) {
        const aember_json_t *crate = aember_json_at(crates, i);
        const char *name = aember_json_get_string(crate, "name");
        if (name == NULL) {
            continue;
        }
        // The newest stable version, else the newest
        const char *latest = aember_json_get_string(crate, "max_stable_version");
        if (latest == NULL) {
            latest = aember_json_get_string(crate, "newest_version");
        }
        if (latest == NULL) {
            latest = aember_json_get_string(crate, "max_version");
        }
        const char *description = aember_json_get_string(crate, "description");
        char *summary = description != NULL ? trimmed_text(description) : NULL;
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "name", name);
        aember_json_field_string(writer, "location", name);
        aember_json_field_string(writer, "summary", summary);
        aember_json_field_string(writer, "latestVersion", latest);
        aember_json_end_object(writer);
        free(summary);
    }
    aember_json_end_array(writer);
    aember_json_key(writer, "listDate");
    aember_json_null_value(writer);
    aember_json_key(writer, "listNotice");
    aember_json_null_value(writer);
    aember_json_end_object(writer);
    return true;
}

bool cratesio_versions(const aember_json_t *answer, aember_strings_t *versions) {
    const aember_json_t *list = aember_json_get(answer, "versions");
    if (!is_object_array(list)) {
        return false;
    }
    for (size_t i = 0; i < aember_json_count(list); i++) {
        const aember_json_t *version = aember_json_at(list, i);
        const aember_json_t *yanked = aember_json_get(version, "yanked");
        const char *number = aember_json_get_string(version, "num");
        if ((aember_json_type(yanked) == AEMBER_JSON_BOOL && aember_json_bool(yanked, false)) || number == NULL) {
            continue;
        }
        aember_strings_add(versions, number);
    }
    package_versions_newest_first(versions);
    return true;
}

char *cratesio_url_component(const char *text) {
    static const char hex[] = "0123456789ABCDEF";
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    for (const unsigned char *c = (const unsigned char *)text; *c != '\0'; c++) {
        bool allowed = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '.' || *c == '_' || *c == '~';
        if (allowed) {
            aember_buffer_append(&buffer, (const char *)c, 1);
        } else {
            char escaped[3] = {'%', hex[*c >> 4], hex[*c & 15]};
            aember_buffer_append(&buffer, escaped, 3);
        }
    }
    return aember_buffer_take(&buffer);
}

// MARK: - Versions

/// @brief A version's parts: its numbers and its pre-release.
typedef struct version_parts {
    int64_t *numbers;
    size_t count;
    /// The pre-release, or NULL for none
    const char *prerelease;
    size_t prerelease_length;
} version_parts_t;

/// @brief Reads text as an integer, as Swift's Int() does: an optional
/// sign and digits.
static bool read_integer(const char *text, size_t length, int64_t *value) {
    size_t i = 0;
    bool negative = false;
    if (length > 0 && (text[0] == '+' || text[0] == '-')) {
        negative = text[0] == '-';
        i = 1;
    }
    if (i == length) {
        return false;
    }
    int64_t result = 0;
    for (; i < length; i++) {
        if (text[i] < '0' || text[i] > '9' || result > (INT64_MAX - 9) / 10) {
            return false;
        }
        result = result * 10 + (text[i] - '0');
    }
    *value = negative ? -result : result;
    return true;
}

/// @brief The parts of a version: a leading "v" dropped, build metadata
/// after "+" ignored.
/// @return false when it doesn't start with numbers; parts->numbers is
/// then freed
static bool version_parts(const char *text, version_parts_t *parts) {
    memset(parts, 0, sizeof(*parts));
    const char *start = text;
    if (*start == 'v' || *start == 'V') {
        start++;
    }
    const char *end = strchr(start, '+');
    if (end == NULL) {
        end = start + strlen(start);
    }
    const char *dash = memchr(start, '-', (size_t)(end - start));
    const char *numbers_end = dash != NULL ? dash : end;
    if (dash != NULL) {
        parts->prerelease = dash + 1;
        parts->prerelease_length = (size_t)(end - dash - 1);
    }
    size_t count = 1;
    for (const char *c = start; c < numbers_end; c++) {
        count += *c == '.';
    }
    parts->numbers = malloc(count * sizeof(int64_t));
    if (parts->numbers == NULL) {
        return false;
    }
    const char *piece = start;
    for (size_t i = 0; i < count; i++) {
        const char *stop = memchr(piece, '.', (size_t)(numbers_end - piece));
        if (stop == NULL) {
            stop = numbers_end;
        }
        if (!read_integer(piece, (size_t)(stop - piece), &parts->numbers[i])) {
            free(parts->numbers);
            parts->numbers = NULL;
            return false;
        }
        piece = stop + 1;
    }
    parts->count = count;
    return true;
}

/// @brief Compares two pieces of text as Swift compares strings.
static int compare_text(const char *a, size_t a_length, const char *b, size_t b_length) {
    size_t length = a_length < b_length ? a_length : b_length;
    int order = memcmp(a, b, length);
    if (order != 0) {
        return order;
    }
    return a_length < b_length ? -1 : (a_length > b_length ? 1 : 0);
}

/// @brief The next dot-separated identifier of a pre-release, skipping
/// empty ones.
static bool next_identifier(const char **cursor, const char *end, const char **start, size_t *length) {
    while (*cursor < end && **cursor == '.') {
        (*cursor)++;
    }
    if (*cursor >= end) {
        return false;
    }
    *start = *cursor;
    while (*cursor < end && **cursor != '.') {
        (*cursor)++;
    }
    *length = (size_t)(*cursor - *start);
    return true;
}

/// @brief Orders two pre-releases by their identifiers: numbers by value,
/// before words.
static bool prerelease_is_older(const char *lhs, size_t lhs_length, const char *rhs, size_t rhs_length) {
    const char *left = lhs;
    const char *right = rhs;
    const char *left_end = lhs + lhs_length;
    const char *right_end = rhs + rhs_length;
    const char *a;
    const char *b;
    size_t a_length;
    size_t b_length;
    size_t left_count = 0;
    size_t right_count = 0;
    for (;;) {
        bool has_left = next_identifier(&left, left_end, &a, &a_length);
        bool has_right = next_identifier(&right, right_end, &b, &b_length);
        left_count += has_left;
        right_count += has_right;
        if (!has_left || !has_right) {
            // Count what is left of the longer one
            while (has_left && next_identifier(&left, left_end, &a, &a_length)) {
                left_count++;
            }
            while (has_right && next_identifier(&right, right_end, &b, &b_length)) {
                right_count++;
            }
            return left_count < right_count;
        }
        if (compare_text(a, a_length, b, b_length) == 0) {
            continue;
        }
        int64_t x;
        int64_t y;
        bool a_number = read_integer(a, a_length, &x);
        bool b_number = read_integer(b, b_length, &y);
        if (a_number && b_number) {
            return x < y;
        }
        if (a_number != b_number) {
            return a_number;
        }
        return compare_text(a, a_length, b, b_length) < 0;
    }
}

bool package_version_is_older(const char *lhs, const char *rhs) {
    version_parts_t left;
    version_parts_t right;
    if (!version_parts(lhs, &left)) {
        bool rhs_is_version = version_parts(rhs, &right);
        free(right.numbers);
        return rhs_is_version || strcmp(lhs, rhs) < 0;
    }
    if (!version_parts(rhs, &right)) {
        free(left.numbers);
        return false;
    }
    bool result = false;
    bool decided = false;
    size_t count = left.count > right.count ? left.count : right.count;
    for (size_t i = 0; i < count && !decided; i++) {
        int64_t a = i < left.count ? left.numbers[i] : 0;
        int64_t b = i < right.count ? right.numbers[i] : 0;
        if (a != b) {
            result = a < b;
            decided = true;
        }
    }
    if (!decided) {
        if (left.prerelease == NULL) {
            result = false;
        } else if (right.prerelease == NULL) {
            result = true;
        } else {
            result = prerelease_is_older(left.prerelease, left.prerelease_length, right.prerelease, right.prerelease_length);
        }
    }
    free(left.numbers);
    free(right.numbers);
    return result;
}

void package_versions_newest_first(aember_strings_t *versions) {
    // Without duplicates, the first kept
    size_t kept = 0;
    for (size_t i = 0; i < versions->count; i++) {
        bool duplicate = false;
        for (size_t j = 0; j < kept && !duplicate; j++) {
            duplicate = strcmp(versions->items[j], versions->items[i]) == 0;
        }
        if (duplicate) {
            free(versions->items[i]);
        } else {
            versions->items[kept++] = versions->items[i];
        }
    }
    versions->count = kept;
    if (versions->items != NULL) {
        versions->items[kept] = NULL;
    }
    // Newest first, keeping the order of equal ones
    for (size_t i = 1; i < versions->count; i++) {
        char *version = versions->items[i];
        size_t j = i;
        while (j > 0 && package_version_is_older(versions->items[j - 1], version)) {
            versions->items[j] = versions->items[j - 1];
            j--;
        }
        versions->items[j] = version;
    }
}
