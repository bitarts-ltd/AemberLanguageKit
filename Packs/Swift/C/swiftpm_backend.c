/**
    @file swiftpm_backend.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Swift Package Manager's dependencies, read and changed.
    @details
    The port of ../Sources/SwiftPMBackend.swift's parsers, graph,
    declaration lines and commands, and of SwiftRegistryConfiguration in
    ../Sources/SwiftPackageSearch.swift; see swiftpm_backend.h.
    JSONSerialization's casts become type checks: an array whose items
    aren't all of the type cast to reads as none, as `as? [[String:
    Any]]` does. Paths are compared standardized; the Swift resolved
    symbolic links too, which needs the files.
*/

#include "swiftpm_backend.h"
#include "swift_common.h"
#include "swiftpm_manifest_editor.h"

#include <stdlib.h>
#include <string.h>

// MARK: - Errors

void swiftpm_write_error(aember_json_writer_t *writer, const char *code, const char *message, const char *key, const char *value) {
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "error", code);
    aember_json_field_string(writer, "message", message);
    if (key != NULL) {
        aember_json_field_string(writer, key, value != NULL ? value : "");
    }
    aember_json_end_object(writer);
}

// MARK: - JSON Helpers

/// @brief Whether a value is an array whose items are all of a type.
static bool is_array_of(const aember_json_t *value, aember_json_type_t type) {
    if (aember_json_type(value) != AEMBER_JSON_ARRAY) {
        return false;
    }
    for (size_t index = 0; index < aember_json_count(value); index++) {
        if (aember_json_type(aember_json_at(value, index)) != type) {
            return false;
        }
    }
    return true;
}

/// @brief The first object of an array of objects, as `(x as?
/// [[String: Any]])?.first`.
static const aember_json_t *first_object(const aember_json_t *value) {
    if (!is_array_of(value, AEMBER_JSON_OBJECT) || aember_json_count(value) == 0) {
        return NULL;
    }
    return aember_json_at(value, 0);
}

/// @brief The first string of an array of strings, as `(x as?
/// [String])?.first`.
static const char *first_string(const aember_json_t *value) {
    if (!is_array_of(value, AEMBER_JSON_STRING) || aember_json_count(value) == 0) {
        return NULL;
    }
    return aember_json_string(aember_json_at(value, 0));
}

/// @brief A copy of a string, or NULL for NULL.
static char *copy_or_null(const char *text) {
    return text != NULL ? aember_copy(text, strlen(text)) : NULL;
}

/// @brief Writes a string field when the string isn't NULL.
static void field_if(aember_json_writer_t *writer, const char *key, const char *value) {
    if (value != NULL) {
        aember_json_field_string(writer, key, value);
    }
}

// MARK: - dump-package

char *swiftpm_next_version(const char *version, bool major) {
    // The first two pieces between dots, empty ones left out
    long long numbers[2] = {0, 0};
    size_t found = 0;
    const char *cursor = version;
    while (*cursor != '\0' && found < 2) {
        if (*cursor == '.') {
            cursor++;
            continue;
        }
        size_t length = strcspn(cursor, ".");
        if (!sw_parse_int(cursor, length, &numbers[found])) {
            return NULL;
        }
        found++;
        cursor += length;
    }
    if (found != 2) {
        return NULL;
    }
    if (major) {
        return aember_format("%lld.0.0", numbers[0] + 1);
    }
    return aember_format("%lld.%lld.0", numbers[0], numbers[1] + 1);
}

/// @brief Splits a standardized path into its components, "/" first.
static void path_components(const char *path, aember_strings_t *components) {
    if (path[0] == '/') {
        aember_strings_add(components, "/");
    }
    const char *cursor = path;
    while (*cursor != '\0') {
        if (*cursor == '/') {
            cursor++;
            continue;
        }
        size_t length = strcspn(cursor, "/");
        aember_strings_add_owned(components, aember_copy(cursor, length));
        cursor += length;
    }
}

char *swiftpm_display_path(const char *path, const char *folder) {
    char *target_path = sw_standardize_path(path);
    char *base_path = sw_standardize_path(folder);
    if (target_path == NULL || base_path == NULL) {
        free(target_path);
        free(base_path);
        return NULL;
    }
    aember_strings_t target;
    aember_strings_t base;
    aember_strings_init(&target);
    aember_strings_init(&base);
    path_components(target_path, &target);
    path_components(base_path, &base);
    size_t common = 0;
    while (common < target.count && common < base.count && strcmp(target.items[common], base.items[common]) == 0) {
        common++;
    }
    char *result = NULL;
    if (common <= 1) {
        // Only the root in common: absolute reads better
        result = target_path;
        target_path = NULL;
    } else {
        aember_buffer_t buffer;
        aember_buffer_init(&buffer);
        size_t parts = 0;
        for (size_t index = common; index < base.count; index++) {
            aember_buffer_append_string(&buffer, parts++ > 0 ? "/.." : "..");
        }
        for (size_t index = common; index < target.count; index++) {
            if (parts++ > 0) {
                aember_buffer_append_string(&buffer, "/");
            }
            aember_buffer_append_string(&buffer, target.items[index]);
        }
        result = parts == 0 ? aember_copy(".", 1) : aember_buffer_take(&buffer);
        aember_buffer_free(&buffer);
    }
    free(target_path);
    free(base_path);
    aember_strings_free(&target);
    aember_strings_free(&base);
    return result;
}

/// @brief Sets a rule.
static void set_rule(swiftpm_rule_t *rule, const char *type, const char *value, const char *upper) {
    rule->type = copy_or_null(type);
    rule->value = copy_or_null(value);
    rule->upper = copy_or_null(upper);
}

/// @brief A dump-package requirement as a rule: a range up to the next
/// major is upToNextMajor, up to the next minor upToNextMinor, anything
/// else a range.
static void read_rule(const aember_json_t *requirement, swiftpm_rule_t *rule) {
    memset(rule, 0, sizeof(*rule));
    if (aember_json_type(requirement) != AEMBER_JSON_OBJECT) {
        return;
    }
    const aember_json_t *range = first_object(aember_json_get(requirement, "range"));
    const char *lower = aember_json_get_string(range, "lowerBound");
    const char *upper = aember_json_get_string(range, "upperBound");
    if (range != NULL && lower != NULL && upper != NULL) {
        char *next_major = swiftpm_next_version(lower, true);
        char *next_minor = swiftpm_next_version(lower, false);
        if (next_major != NULL && strcmp(upper, next_major) == 0) {
            set_rule(rule, "upToNextMajor", lower, NULL);
        } else if (next_minor != NULL && strcmp(upper, next_minor) == 0) {
            set_rule(rule, "upToNextMinor", lower, NULL);
        } else {
            set_rule(rule, "range", lower, upper);
        }
        free(next_major);
        free(next_minor);
        return;
    }
    static const char *const kinds[][2] = {{"exact", "exact"}, {"branch", "branch"}, {"revision", "revision"}};
    for (size_t index = 0; index < 3; index++) {
        const char *value = first_string(aember_json_get(requirement, kinds[index][0]));
        if (value != NULL) {
            set_rule(rule, kinds[index][1], value, NULL);
            return;
        }
    }
}

void swiftpm_rule_free(swiftpm_rule_t *rule) {
    free(rule->type);
    free(rule->value);
    free(rule->upper);
    memset(rule, 0, sizeof(*rule));
}

/// @brief Reads one dump-package dependency.
/// @return false when it is of no form known
static bool read_dependency(const aember_json_t *entry, const char *folder, swiftpm_dependency_t *dependency) {
    memset(dependency, 0, sizeof(*dependency));
    const aember_json_t *source = first_object(aember_json_get(entry, "sourceControl"));
    const char *identity = aember_json_get_string(source, "identity");
    if (source != NULL && identity != NULL) {
        const aember_json_t *location = aember_json_get(source, "location");
        if (aember_json_type(location) != AEMBER_JSON_OBJECT) {
            location = NULL;
        }
        const char *remote = aember_json_get_string(first_object(aember_json_get(location, "remote")), "urlString");
        const char *local = first_string(aember_json_get(location, "local"));
        dependency->name = copy_or_null(identity);
        read_rule(aember_json_get(source, "requirement"), &dependency->rule);
        dependency->location = copy_or_null(remote != NULL ? remote : local);
        return true;
    }
    source = first_object(aember_json_get(entry, "fileSystem"));
    identity = aember_json_get_string(source, "identity");
    const char *path = aember_json_get_string(source, "path");
    if (source != NULL && identity != NULL && path != NULL) {
        dependency->name = copy_or_null(identity);
        dependency->rule.type = copy_or_null("path");
        dependency->rule.value = swiftpm_display_path(path, folder);
        dependency->location = copy_or_null(path);
        return true;
    }
    source = first_object(aember_json_get(entry, "registry"));
    identity = aember_json_get_string(source, "identity");
    if (source != NULL && identity != NULL) {
        dependency->name = copy_or_null(identity);
        read_rule(aember_json_get(source, "requirement"), &dependency->rule);
        dependency->location = copy_or_null(identity);
        return true;
    }
    return false;
}

bool swiftpm_parse_dump(const char *text, size_t length, const char *folder, swiftpm_dump_t *dump) {
    memset(dump, 0, sizeof(*dump));
    aember_strings_init(&dump->targets);
    aember_json_t *object = aember_json_parse(text, length);
    const char *name = aember_json_get_string(object, "name");
    if (aember_json_type(object) != AEMBER_JSON_OBJECT || name == NULL) {
        aember_json_free(object);
        return false;
    }
    dump->name = copy_or_null(name);
    const aember_json_t *entries = aember_json_get(object, "dependencies");
    if (is_array_of(entries, AEMBER_JSON_OBJECT) && aember_json_count(entries) > 0) {
        dump->dependencies = calloc(aember_json_count(entries), sizeof(swiftpm_dependency_t));
        for (size_t index = 0; dump->dependencies != NULL && index < aember_json_count(entries); index++) {
            if (read_dependency(aember_json_at(entries, index), folder, &dump->dependencies[dump->count])) {
                dump->count++;
            }
        }
    }
    const aember_json_t *targets = aember_json_get(object, "targets");
    if (is_array_of(targets, AEMBER_JSON_OBJECT)) {
        for (size_t index = 0; index < aember_json_count(targets); index++) {
            const aember_json_t *target = aember_json_at(targets, index);
            const char *target_name = aember_json_get_string(target, "name");
            const char *type = aember_json_get_string(target, "type");
            if (type == NULL) {
                type = "regular";
            }
            bool dependent = strcmp(type, "regular") == 0 || strcmp(type, "executable") == 0 || strcmp(type, "test") == 0 || strcmp(type, "macro") == 0;
            if (target_name != NULL && dependent) {
                aember_strings_add(&dump->targets, target_name);
            }
        }
    }
    aember_json_free(object);
    return true;
}

void swiftpm_dump_free(swiftpm_dump_t *dump) {
    for (size_t index = 0; index < dump->count; index++) {
        free(dump->dependencies[index].name);
        free(dump->dependencies[index].location);
        swiftpm_rule_free(&dump->dependencies[index].rule);
    }
    free(dump->dependencies);
    free(dump->name);
    aember_strings_free(&dump->targets);
    memset(dump, 0, sizeof(*dump));
}

// MARK: - Package.resolved

/// @brief Reads a pin's state.
static void read_state(const aember_json_t *pin, swiftpm_pin_t *read) {
    const aember_json_t *state = aember_json_get(pin, "state");
    if (aember_json_type(state) != AEMBER_JSON_OBJECT) {
        return;
    }
    read->version = copy_or_null(aember_json_get_string(state, "version"));
    read->revision = copy_or_null(aember_json_get_string(state, "revision"));
    read->branch = copy_or_null(aember_json_get_string(state, "branch"));
}

bool swiftpm_parse_resolved(const char *text, size_t length, swiftpm_pins_t *pins) {
    pins->items = NULL;
    pins->count = 0;
    aember_json_t *object = aember_json_parse(text, length);
    if (aember_json_type(object) != AEMBER_JSON_OBJECT) {
        aember_json_free(object);
        return false;
    }
    const aember_json_t *list = aember_json_get(object, "pins");
    bool version1 = false;
    if (!is_array_of(list, AEMBER_JSON_OBJECT)) {
        const aember_json_t *inner = aember_json_get(object, "object");
        list = aember_json_type(inner) == AEMBER_JSON_OBJECT ? aember_json_get(inner, "pins") : NULL;
        if (!is_array_of(list, AEMBER_JSON_OBJECT)) {
            aember_json_free(object);
            return false;
        }
        version1 = true;
    }
    size_t count = aember_json_count(list);
    pins->items = count > 0 ? calloc(count, sizeof(swiftpm_pin_t)) : NULL;
    for (size_t index = 0; pins->items != NULL && index < count; index++) {
        const aember_json_t *pin = aember_json_at(list, index);
        swiftpm_pin_t *read = &pins->items[pins->count];
        if (version1) {
            const char *location = aember_json_get_string(pin, "repositoryURL");
            if (location == NULL) {
                continue;
            }
            read->identity = sw_package_identity(location);
            read->kind = copy_or_null("remoteSourceControl");
            read->location = copy_or_null(location);
        } else {
            const char *identity = aember_json_get_string(pin, "identity");
            if (identity == NULL) {
                continue;
            }
            const char *kind = aember_json_get_string(pin, "kind");
            const char *location = aember_json_get_string(pin, "location");
            read->identity = copy_or_null(identity);
            read->kind = copy_or_null(kind != NULL ? kind : "remoteSourceControl");
            read->location = copy_or_null(location != NULL ? location : "");
        }
        read_state(pin, read);
        pins->count++;
    }
    aember_json_free(object);
    return true;
}

void swiftpm_pins_free(swiftpm_pins_t *pins) {
    for (size_t index = 0; index < pins->count; index++) {
        swiftpm_pin_t *pin = &pins->items[index];
        free(pin->identity);
        free(pin->kind);
        free(pin->location);
        free(pin->version);
        free(pin->revision);
        free(pin->branch);
    }
    free(pins->items);
    pins->items = NULL;
    pins->count = 0;
}

// MARK: - show-dependencies

/// @brief Reads one node of show-dependencies' tree, with its children.
/// @return false without an identity
static bool read_node(const aember_json_t *object, swiftpm_node_t *node) {
    memset(node, 0, sizeof(*node));
    const char *identity = aember_json_get_string(object, "identity");
    if (identity == NULL) {
        return false;
    }
    const char *name = aember_json_get_string(object, "name");
    const char *url = aember_json_get_string(object, "url");
    const char *version = aember_json_get_string(object, "version");
    const char *path = aember_json_get_string(object, "path");
    node->identity = copy_or_null(identity);
    node->name = copy_or_null(name != NULL ? name : identity);
    node->url = copy_or_null(url != NULL ? url : "");
    node->version = copy_or_null(version != NULL ? version : "unspecified");
    node->path = copy_or_null(path != NULL ? path : "");
    const aember_json_t *children = aember_json_get(object, "dependencies");
    if (is_array_of(children, AEMBER_JSON_OBJECT) && aember_json_count(children) > 0) {
        node->dependencies = calloc(aember_json_count(children), sizeof(swiftpm_node_t));
        for (size_t index = 0; node->dependencies != NULL && index < aember_json_count(children); index++) {
            if (read_node(aember_json_at(children, index), &node->dependencies[node->count])) {
                node->count++;
            }
        }
    }
    return true;
}

bool swiftpm_parse_show_dependencies(const char *text, size_t length, swiftpm_node_t *root) {
    memset(root, 0, sizeof(*root));
    aember_json_t *object = aember_json_parse(text, length);
    bool read = aember_json_type(object) == AEMBER_JSON_OBJECT && read_node(object, root);
    aember_json_free(object);
    return read;
}

void swiftpm_node_free(swiftpm_node_t *node) {
    for (size_t index = 0; index < node->count; index++) {
        swiftpm_node_free(&node->dependencies[index]);
    }
    free(node->dependencies);
    free(node->identity);
    free(node->name);
    free(node->url);
    free(node->version);
    free(node->path);
    memset(node, 0, sizeof(*node));
}

// MARK: - Registries

void swiftpm_registries_init(swiftpm_registries_t *registries) {
    registries->default_registry = NULL;
    aember_strings_init(&registries->scopes);
    aember_strings_init(&registries->urls);
}

/// @brief Sets a scope's registry, replacing one it had.
static void set_scope(swiftpm_registries_t *registries, const char *scope, const char *url) {
    for (size_t index = 0; index < registries->scopes.count; index++) {
        if (strcmp(registries->scopes.items[index], scope) == 0) {
            char *copy = copy_or_null(url);
            if (copy != NULL) {
                free(registries->urls.items[index]);
                registries->urls.items[index] = copy;
            }
            return;
        }
    }
    aember_strings_add(&registries->scopes, scope);
    aember_strings_add(&registries->urls, url);
}

/// @brief Whether text reads as a URL, as URL(string:) takes it: not
/// empty, no spaces or control characters.
static bool reads_as_url(const char *text) {
    if (text[0] == '\0') {
        return false;
    }
    for (const unsigned char *cursor = (const unsigned char *)text; *cursor != '\0'; cursor++) {
        if (*cursor <= ' ' || *cursor == 0x7f) {
            return false;
        }
    }
    return true;
}

void swiftpm_registries_parse(const char *text, size_t length, swiftpm_registries_t *registries) {
    aember_json_t *object = aember_json_parse(text, length);
    const aember_json_t *list = aember_json_get(object, "registries");
    if (aember_json_type(object) != AEMBER_JSON_OBJECT || aember_json_type(list) != AEMBER_JSON_OBJECT) {
        aember_json_free(object);
        return;
    }
    for (size_t index = 0; index < aember_json_count(list); index++) {
        const char *scope = aember_json_key_at(list, index);
        const char *url = aember_json_get_string(aember_json_at(list, index), "url");
        if (scope == NULL || url == NULL || !reads_as_url(url)) {
            continue;
        }
        if (strcmp(scope, "[default]") == 0) {
            free(registries->default_registry);
            registries->default_registry = copy_or_null(url);
        } else {
            char *lowered = sw_lowercase(scope);
            if (lowered != NULL) {
                set_scope(registries, lowered, url);
            }
            free(lowered);
        }
    }
    aember_json_free(object);
}

void swiftpm_registries_over(const swiftpm_registries_t *mine, swiftpm_registries_t *other) {
    if (mine->default_registry != NULL) {
        free(other->default_registry);
        other->default_registry = copy_or_null(mine->default_registry);
    }
    for (size_t index = 0; index < mine->scopes.count; index++) {
        set_scope(other, mine->scopes.items[index], mine->urls.items[index]);
    }
}

bool swiftpm_registries_empty(const swiftpm_registries_t *registries) {
    return registries->default_registry == NULL && registries->scopes.count == 0;
}

const char *swiftpm_registry_for(const swiftpm_registries_t *registries, const char *identity) {
    while (*identity == '.') {
        identity++;
    }
    size_t length = strcspn(identity, ".");
    char *scope = aember_copy(identity, length);
    char *lowered = scope != NULL ? sw_lowercase(scope) : NULL;
    free(scope);
    const char *found = registries->default_registry;
    for (size_t index = 0; lowered != NULL && index < registries->scopes.count; index++) {
        if (strcmp(registries->scopes.items[index], lowered) == 0) {
            found = registries->urls.items[index];
            break;
        }
    }
    free(lowered);
    return found;
}

void swiftpm_registries_free(swiftpm_registries_t *registries) {
    free(registries->default_registry);
    registries->default_registry = NULL;
    aember_strings_free(&registries->scopes);
    aember_strings_free(&registries->urls);
}

// MARK: - The Graph

/// @brief A resolved package, while the graph is put together.
typedef struct package {
    char *id;
    char *version;
    char *revision;
    char *branch;
    /// "registry", "git" or "path"
    const char *source_type;
    char *source_value;
    char *checkout;
    aember_strings_t dependencies;
} package_t;

/// @brief The packages, in the order first added.
typedef struct packages {
    package_t *items;
    size_t count;
    size_t capacity;
} packages_t;

/// @brief A package by id.
static package_t *package_named(packages_t *packages, const char *id) {
    for (size_t index = 0; index < packages->count; index++) {
        if (strcmp(packages->items[index].id, id) == 0) {
            return &packages->items[index];
        }
    }
    return NULL;
}

/// @brief Frees a package's fields.
static void package_free(package_t *package) {
    free(package->id);
    free(package->version);
    free(package->revision);
    free(package->branch);
    free(package->source_value);
    free(package->checkout);
    aember_strings_free(&package->dependencies);
}

/// @brief Adds a package, which the list takes; one of the same id is
/// replaced where it is.
static void package_add(packages_t *packages, package_t package) {
    package_t *found = package_named(packages, package.id);
    if (found != NULL) {
        package_free(found);
        *found = package;
        return;
    }
    if (packages->count == packages->capacity) {
        size_t capacity = packages->capacity == 0 ? 8 : packages->capacity * 2;
        package_t *items = realloc(packages->items, capacity * sizeof(package_t));
        if (items == NULL) {
            package_free(&package);
            return;
        }
        packages->items = items;
        packages->capacity = capacity;
    }
    packages->items[packages->count++] = package;
}

/// @brief A package's checkout from the folders in .build/checkouts:
/// its identity's, its URL's last component's, or that without its
/// extension.
static char *pin_checkout(const swiftpm_pin_t *pin, const char *checkouts, const aember_strings_t *checked_out) {
    char *folder_name = sw_package_identity(pin->location);
    char *last = sw_last_component(pin->location);
    char *bare = last != NULL ? sw_delete_extension(last) : NULL;
    const char *candidates[] = {pin->identity, folder_name, bare};
    char *checkout = NULL;
    for (size_t index = 0; index < 3 && checkout == NULL; index++) {
        if (candidates[index] != NULL && checked_out != NULL && aember_strings_contains(checked_out, candidates[index])) {
            checkout = aember_path_join(checkouts, candidates[index]);
        }
    }
    free(folder_name);
    free(last);
    free(bare);
    return checkout;
}

/// @brief Adds a tree's node and those under it.
static void visit(packages_t *packages, const swiftpm_node_t *node) {
    package_t package;
    memset(&package, 0, sizeof(package));
    const package_t *found = package_named(packages, node->identity);
    if (found != NULL) {
        package.id = copy_or_null(found->id);
        package.version = copy_or_null(found->version);
        package.revision = copy_or_null(found->revision);
        package.branch = copy_or_null(found->branch);
        package.source_type = found->source_type;
        package.source_value = copy_or_null(found->source_value);
        package.checkout = copy_or_null(found->checkout);
    } else {
        package.id = copy_or_null(node->identity);
        package.version = strcmp(node->version, "unspecified") == 0 ? NULL : copy_or_null(node->version);
        package.source_type = node->url[0] == '/' ? "path" : "git";
        package.source_value = copy_or_null(node->url);
    }
    aember_strings_init(&package.dependencies);
    for (size_t index = 0; index < node->count; index++) {
        aember_strings_add(&package.dependencies, node->dependencies[index].identity);
    }
    if (node->path[0] != '\0') {
        free(package.checkout);
        package.checkout = copy_or_null(node->path);
    }
    if (package.id == NULL) {
        package_free(&package);
        return;
    }
    package_add(packages, package);
    for (size_t index = 0; index < node->count; index++) {
        visit(packages, &node->dependencies[index]);
    }
}

/// @brief Writes a rule, or null for none.
static void write_rule(aember_json_writer_t *writer, const swiftpm_rule_t *rule) {
    if (rule->type == NULL) {
        aember_json_null_value(writer);
        return;
    }
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "type", rule->type);
    aember_json_field_string(writer, "value", rule->value != NULL ? rule->value : "");
    field_if(writer, "upper", rule->upper);
    aember_json_end_object(writer);
}

void swiftpm_write_graph(const swiftpm_dump_t *dump, const swiftpm_pins_t *pins, const swiftpm_node_t *tree, const char *checkouts, const aember_strings_t *checked_out, const swiftpm_registries_t *registries, aember_json_writer_t *writer) {
    packages_t packages = {0};
    for (size_t index = 0; pins != NULL && index < pins->count; index++) {
        const swiftpm_pin_t *pin = &pins->items[index];
        package_t package;
        memset(&package, 0, sizeof(package));
        aember_strings_init(&package.dependencies);
        package.id = copy_or_null(pin->identity);
        package.version = copy_or_null(pin->version);
        package.revision = copy_or_null(pin->revision);
        package.branch = copy_or_null(pin->branch);
        if (strcmp(pin->kind, "registry") == 0) {
            package.source_type = "registry";
            package.source_value = registries != NULL ? copy_or_null(swiftpm_registry_for(registries, pin->identity)) : NULL;
        } else if (strcmp(pin->kind, "localSourceControl") == 0) {
            package.source_type = "path";
            package.source_value = copy_or_null(pin->location);
        } else {
            package.source_type = "git";
            package.source_value = copy_or_null(pin->location);
        }
        package.checkout = pin_checkout(pin, checkouts, checked_out);
        if (package.id == NULL) {
            package_free(&package);
            continue;
        }
        package_add(&packages, package);
    }
    // Path dependencies resolve to themselves
    bool only_paths = true;
    for (size_t index = 0; index < dump->count; index++) {
        const swiftpm_dependency_t *dependency = &dump->dependencies[index];
        bool is_path = dependency->rule.type != NULL && strcmp(dependency->rule.type, "path") == 0;
        if (!is_path) {
            only_paths = false;
            continue;
        }
        if (dependency->location == NULL || package_named(&packages, dependency->name) != NULL) {
            continue;
        }
        package_t package;
        memset(&package, 0, sizeof(package));
        aember_strings_init(&package.dependencies);
        package.id = copy_or_null(dependency->name);
        package.source_type = "path";
        package.source_value = copy_or_null(dependency->location);
        package.checkout = copy_or_null(dependency->location);
        package_add(&packages, package);
    }
    if (tree != NULL) {
        for (size_t index = 0; index < tree->count; index++) {
            visit(&packages, &tree->dependencies[index]);
        }
    }
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "rootName", dump->name != NULL ? dump->name : "");
    aember_json_key(writer, "dependencies");
    aember_json_begin_array(writer);
    for (size_t index = 0; index < dump->count; index++) {
        const swiftpm_dependency_t *dependency = &dump->dependencies[index];
        // Identities are case-insensitive: a registry identity keeps the
        // manifest's case in dump-package, and is lowercased in its pin
        char *lowered = sw_lowercase(dependency->name);
        const char *resolved = NULL;
        if (package_named(&packages, dependency->name) != NULL) {
            resolved = dependency->name;
        } else if (lowered != NULL && package_named(&packages, lowered) != NULL) {
            resolved = lowered;
        }
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "name", dependency->name);
        aember_json_key(writer, "rule");
        write_rule(writer, &dependency->rule);
        aember_json_field_string(writer, "kind", "normal");
        field_if(writer, "location", dependency->location);
        field_if(writer, "resolvedID", resolved);
        aember_json_end_object(writer);
        free(lowered);
    }
    aember_json_end_array(writer);
    aember_json_key(writer, "packages");
    aember_json_begin_array(writer);
    for (size_t index = 0; index < packages.count; index++) {
        const package_t *package = &packages.items[index];
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "id", package->id);
        aember_json_field_string(writer, "name", package->id);
        field_if(writer, "version", package->version);
        field_if(writer, "revision", package->revision);
        field_if(writer, "branch", package->branch);
        aember_json_key(writer, "source");
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "type", package->source_type);
        field_if(writer, "value", package->source_value);
        aember_json_end_object(writer);
        field_if(writer, "checkout", package->checkout);
        aember_json_field_strings(writer, "dependencies", aember_strings_list(&package->dependencies));
        aember_json_end_object(writer);
    }
    aember_json_end_array(writer);
    aember_json_field_bool(writer, "isResolved", pins != NULL || tree != NULL || only_paths);
    aember_json_field_bool(writer, "hasEdges", tree != NULL);
    aember_json_field_bool(writer, "isWorkspaceOnly", false);
    aember_json_field_strings(writer, "targets", aember_strings_list(&dump->targets));
    aember_json_key(writer, "members");
    aember_json_begin_array(writer);
    aember_json_end_array(writer);
    aember_json_end_object(writer);
    for (size_t index = 0; index < packages.count; index++) {
        package_free(&packages.items[index]);
    }
    free(packages.items);
}

// MARK: - The Declaration

void swiftpm_string_literals(const char *line, size_t length, aember_strings_t *literals) {
    aember_buffer_t current;
    aember_buffer_init(&current);
    bool in_string = false;
    bool escaped = false;
    char previous = '\0';
    for (size_t index = 0; index < length; index++) {
        char character = line[index];
        // A // outside a string starts a comment
        if (!in_string && character == '/' && previous == '/') {
            break;
        }
        if (in_string) {
            if (escaped) {
                aember_buffer_append(&current, &character, 1);
                escaped = false;
            } else if (character == '\\') {
                escaped = true;
            } else if (character == '"') {
                aember_strings_add_owned(literals, current.data != NULL ? aember_buffer_take(&current) : aember_copy("", 0));
                aember_buffer_init(&current);
                in_string = false;
            } else {
                aember_buffer_append(&current, &character, 1);
            }
        } else if (character == '"') {
            in_string = true;
        }
        previous = character;
    }
    aember_buffer_free(&current);
}

/// @brief A path standardized, a relative one taken from a folder.
static char *standardized(const char *path, const char *folder) {
    if (path[0] == '/') {
        return sw_standardize_path(path);
    }
    char *joined = aember_format("%s/%s", folder, path);
    char *result = joined != NULL ? sw_standardize_path(joined) : NULL;
    free(joined);
    return result;
}

long swiftpm_declaration_line(const char *location, bool is_path, const char *manifest, const char *folder) {
    if (location == NULL) {
        return 0;
    }
    char *target = sw_standardize_path(location);
    if (target == NULL) {
        return 0;
    }
    long found = 0;
    long number = 0;
    const char *line = manifest;
    while (found == 0) {
        number++;
        size_t length = strcspn(line, "\n");
        aember_strings_t literals;
        aember_strings_init(&literals);
        swiftpm_string_literals(line, length, &literals);
        for (size_t index = 0; index < literals.count && found == 0; index++) {
            if (is_path) {
                char *path = standardized(literals.items[index], folder);
                if (path != NULL && strcmp(path, target) == 0) {
                    found = number;
                }
                free(path);
            } else if (strcmp(literals.items[index], location) == 0) {
                found = number;
            }
        }
        aember_strings_free(&literals);
        if (line[length] == '\0') {
            break;
        }
        line += length + 1;
    }
    free(target);
    return found;
}

// MARK: - Changes

const char *swiftpm_source_type(const char *name, const char *rule_type) {
    if (rule_type != NULL && strcmp(rule_type, "path") == 0) {
        return "path";
    }
    if (strstr(name, "://") != NULL || aember_has_prefix(name, "git@")) {
        return "url";
    }
    if (name[0] == '/' || name[0] == '.' || name[0] == '~') {
        return "path";
    }
    // Two pieces between one dot, neither empty, and no slash
    const char *dot = strchr(name, '.');
    if (dot != NULL && dot != name && dot[1] != '\0' && strchr(dot + 1, '.') == NULL && strchr(name, '/') == NULL) {
        return "registry";
    }
    return "url";
}

/// @brief Whether a value spans lines, as Swift's isNewline sees them.
static bool has_newline(const char *value) {
    for (const unsigned char *cursor = (const unsigned char *)value; *cursor != '\0'; cursor++) {
        if (*cursor == '\n' || *cursor == '\r' || *cursor == '\v' || *cursor == '\f') {
            return true;
        }
        if (cursor[0] == 0xC2 && cursor[1] == 0x85) {
            return true;
        }
        if (cursor[0] == 0xE2 && cursor[1] == 0x80 && (cursor[2] == 0xA8 || cursor[2] == 0xA9)) {
            return true;
        }
    }
    return false;
}

/// @brief The steps of a command, while it is made.
typedef struct steps {
    aember_strings_t *items;
    size_t count;
    size_t capacity;
    /// The error, once one is written
    bool failed;
} steps_t;

/// @brief Starts a step: `swift` and its first arguments.
static aember_strings_t *step_add(steps_t *steps, const char *const *arguments) {
    if (steps->count == steps->capacity) {
        size_t capacity = steps->capacity == 0 ? 4 : steps->capacity * 2;
        aember_strings_t *items = realloc(steps->items, capacity * sizeof(aember_strings_t));
        if (items == NULL) {
            return NULL;
        }
        steps->items = items;
        steps->capacity = capacity;
    }
    aember_strings_t *step = &steps->items[steps->count++];
    aember_strings_init(step);
    for (size_t index = 0; arguments != NULL && arguments[index] != NULL; index++) {
        aember_strings_add(step, arguments[index]);
    }
    return step;
}

/// @brief Frees steps.
static void steps_free(steps_t *steps) {
    for (size_t index = 0; index < steps->count; index++) {
        aember_strings_free(&steps->items[index]);
    }
    free(steps->items);
}

/// @brief Checks a name, version or requirement before it goes on a
/// command line: not empty, not starting with "-", not spanning lines.
/// @return false with invalidArgument written
static bool checked(const char *value, aember_json_writer_t *error) {
    if (value != NULL && value[0] != '\0' && value[0] != '-' && !has_newline(value)) {
        return true;
    }
    char *message = aember_format("“%s” can’t be passed to the package manager: it is empty, starts with “-” or spans lines.", value != NULL ? value : "");
    swiftpm_write_error(error, "invalidArgument", message != NULL ? message : "", "value", value != NULL ? value : "");
    free(message);
    return false;
}

/// @brief Writes cannotMake for a change.
static void cannot_make(aember_json_writer_t *error, const aember_json_t *change) {
    aember_json_begin_object(error);
    aember_json_field_string(error, "error", "cannotMake");
    aember_json_field_string(error, "message", "Swift can’t make this change.");
    aember_json_key(error, "change");
    aember_json_value(error, change);
    aember_json_field_string(error, "tool", "Swift");
    aember_json_end_object(error);
}

/// @brief Adds a checked argument to a step.
static bool add_checked(aember_strings_t *step, const char *value, aember_json_writer_t *error) {
    if (!checked(value, error)) {
        return false;
    }
    aember_strings_add(step, value);
    return true;
}

/// @brief add-dependency's arguments for a location and rule.
/// @param location The URL, folder or registry identity
/// @param rule The rule, or NULL; a URL or registry package needs one
/// @param type "url", "path" or "registry"
/// @param change The change, for the error
/// @return false with the error written: cannotMake for a rule SwiftPM
/// doesn't take, unsupported for none where one is needed
static bool add_arguments(steps_t *steps, const char *location, const aember_json_t *rule, const char *type, const aember_json_t *change, aember_json_writer_t *error) {
    static const char *const start[] = {"package", "add-dependency", NULL};
    aember_strings_t *step = step_add(steps, start);
    if (step == NULL || !add_checked(step, location, error)) {
        return false;
    }
    const char *rule_type = aember_json_type(rule) == AEMBER_JSON_OBJECT ? aember_json_get_string(rule, "type") : NULL;
    const char *value = aember_json_get_string(rule, "value");
    if (rule_type == NULL) {
        if (strcmp(type, "path") != 0) {
            swiftpm_write_error(error, "unsupported", "Choose a version rule for the package.", NULL, NULL);
            return false;
        }
    } else if (strcmp(rule_type, "upToNextMajor") == 0) {
        aember_strings_add(step, "--from");
        if (!add_checked(step, value, error)) {
            return false;
        }
    } else if (strcmp(rule_type, "upToNextMinor") == 0) {
        aember_strings_add(step, "--up-to-next-minor-from");
        if (!add_checked(step, value, error)) {
            return false;
        }
    } else if (strcmp(rule_type, "exact") == 0) {
        aember_strings_add(step, "--exact");
        if (!add_checked(step, value, error)) {
            return false;
        }
    } else if (strcmp(rule_type, "range") == 0) {
        aember_strings_add(step, "--from");
        if (!add_checked(step, value, error)) {
            return false;
        }
        aember_strings_add(step, "--to");
        if (!add_checked(step, aember_json_get_string(rule, "upper"), error)) {
            return false;
        }
    } else if (strcmp(rule_type, "branch") == 0) {
        aember_strings_add(step, "--branch");
        if (!add_checked(step, value, error)) {
            return false;
        }
    } else if (strcmp(rule_type, "revision") == 0) {
        aember_strings_add(step, "--revision");
        if (!add_checked(step, value, error)) {
            return false;
        }
    } else if (strcmp(rule_type, "path") == 0) {
        if (strcmp(type, "path") != 0) {
            cannot_make(error, change);
            return false;
        }
    } else {
        cannot_make(error, change);
        return false;
    }
    if (strcmp(type, "url") != 0) {
        aember_strings_add(step, "--type");
        aember_strings_add(step, type);
    }
    return true;
}

/// @brief A direct dependency of the graph, by name.
/// @return The dependency, or NULL with unsupported written
static const aember_json_t *graph_dependency(const aember_json_t *graph, const char *name, aember_json_writer_t *error) {
    const aember_json_t *dependencies = aember_json_get(graph, "dependencies");
    for (size_t index = 0; name != NULL && index < aember_json_count(dependencies); index++) {
        const aember_json_t *dependency = aember_json_at(dependencies, index);
        const char *found = aember_json_get_string(dependency, "name");
        if (found != NULL && strcmp(found, name) == 0) {
            return dependency;
        }
    }
    char *message = aember_format("%s isn’t a dependency of this package.", name != NULL ? name : "");
    swiftpm_write_error(error, "unsupported", message != NULL ? message : "", NULL, NULL);
    free(message);
    return NULL;
}

/// @brief The manifest's text without a dependency.
/// @return The text, or NULL with notWrittenLiterally written
static char *without_dependency(const aember_json_t *dependency, const char *name, const char *manifest, const char *folder, bool products, aember_json_writer_t *error) {
    const aember_json_t *rule = aember_json_get(dependency, "rule");
    const char *rule_type = aember_json_get_string(rule, "type");
    swiftpm_removal_t removal = {aember_json_get_string(dependency, "name"), aember_json_get_string(dependency, "location"), rule_type != NULL && strcmp(rule_type, "path") == 0};
    char *text = swiftpm_manifest_removing(&removal, manifest, strlen(manifest), folder, products);
    if (text == NULL) {
        char *message = aember_format("%s isn’t written in the manifest in a way Aember can edit; remove it there by hand.", name);
        swiftpm_write_error(error, "notWrittenLiterally", message != NULL ? message : "", "name", name);
        free(message);
    }
    return text;
}

/// @brief Makes the steps of a change.
/// @return The manifest's new text through manifest_text; false with the
/// error written
static bool make_steps(const aember_json_t *change, const aember_json_t *graph, const char *manifest, const char *folder, steps_t *steps, char **manifest_text, aember_json_writer_t *error) {
    static const char *const resolve[] = {"package", "resolve", NULL};
    const char *type = aember_json_get_string(change, "type");
    if (type == NULL) {
        swiftpm_write_error(error, "unsupported", "The change has no type.", NULL, NULL);
        return false;
    }
    if (strcmp(type, "add") == 0) {
        const char *kind = aember_json_get_string(change, "kind");
        if (kind != NULL && strcmp(kind, "normal") != 0) {
            cannot_make(error, change);
            return false;
        }
        const aember_json_t *spec = aember_json_get(change, "spec");
        const char *name = aember_json_get_string(spec, "name");
        const aember_json_t *rule = aember_json_get(spec, "rule");
        const char *source = swiftpm_source_type(name != NULL ? name : "", aember_json_get_string(rule, "type"));
        if (!add_arguments(steps, name, rule, source, change, error)) {
            return false;
        }
        char *identity = strcmp(source, "registry") == 0 ? sw_lowercase(name) : sw_package_identity(name);
        const aember_json_t *products = aember_json_get(spec, "products");
        bool ok = identity != NULL;
        for (size_t index = 0; ok && index < aember_json_count(products); index++) {
            const aember_json_t *product = aember_json_at(products, index);
            static const char *const target[] = {"package", "add-target-dependency", NULL};
            aember_strings_t *step = step_add(steps, target);
            ok = step != NULL && add_checked(step, aember_json_get_string(product, "product"), error) && add_checked(step, aember_json_get_string(product, "target"), error);
            if (ok) {
                aember_strings_add(step, "--package");
                aember_strings_add(step, identity);
            }
        }
        free(identity);
        return ok && step_add(steps, resolve) != NULL;
    }
    if (strcmp(type, "remove") == 0) {
        const char *name = aember_json_get_string(change, "name");
        const aember_json_t *dependency = graph_dependency(graph, name, error);
        if (dependency == NULL) {
            return false;
        }
        *manifest_text = without_dependency(dependency, name, manifest, folder, true, error);
        return *manifest_text != NULL && step_add(steps, resolve) != NULL;
    }
    if (strcmp(type, "update") == 0) {
        static const char *const update[] = {"package", "update", NULL};
        aember_strings_t *step = step_add(steps, update);
        const aember_json_t *names = aember_json_get(change, "names");
        for (size_t index = 0; step != NULL && index < aember_json_count(names); index++) {
            if (!add_checked(step, aember_json_string(aember_json_at(names, index)), error)) {
                return false;
            }
        }
        return step != NULL;
    }
    if (strcmp(type, "changeRule") == 0) {
        const char *name = aember_json_get_string(change, "name");
        const aember_json_t *dependency = graph_dependency(graph, name, error);
        if (dependency == NULL) {
            return false;
        }
        const char *rule_type = aember_json_get_string(aember_json_get(dependency, "rule"), "type");
        const char *location = aember_json_get_string(dependency, "location");
        if ((rule_type != NULL && strcmp(rule_type, "path") == 0) || location == NULL) {
            cannot_make(error, change);
            return false;
        }
        *manifest_text = without_dependency(dependency, name, manifest, folder, false, error);
        if (*manifest_text == NULL) {
            return false;
        }
        const char *dependency_name = aember_json_get_string(dependency, "name");
        const char *source = dependency_name != NULL && strcmp(location, dependency_name) == 0 && strchr(location, '/') == NULL ? "registry" : "url";
        return add_arguments(steps, location, aember_json_get(change, "rule"), source, change, error) && step_add(steps, resolve) != NULL;
    }
    if (strcmp(type, "resolve") == 0) {
        return step_add(steps, resolve) != NULL;
    }
    swiftpm_write_error(error, "unsupported", "Swift can’t make this change.", NULL, NULL);
    return false;
}

aember_status_t swiftpm_command(const aember_json_t *input, const char *folder, aember_json_writer_t *writer) {
    const char *manifest = aember_json_get_string(input, "manifestText");
    steps_t steps = {0};
    char *manifest_text = NULL;
    aember_json_writer_t error;
    aember_json_writer_init(&error);
    bool made = make_steps(aember_json_get(input, "change"), aember_json_get(input, "graph"), manifest != NULL ? manifest : "", folder, &steps, &manifest_text, &error);
    if (!made) {
        size_t length = 0;
        const char *text = aember_json_writer_text(&error, &length);
        aember_json_t *parsed = text != NULL ? aember_json_parse(text, length) : NULL;
        if (parsed != NULL) {
            aember_json_value(writer, parsed);
        } else {
            swiftpm_write_error(writer, "failed", "Out of memory.", NULL, NULL);
        }
        aember_json_free(parsed);
        aember_json_writer_free(&error);
        steps_free(&steps);
        free(manifest_text);
        return AEMBER_FAILED;
    }
    aember_json_writer_free(&error);
    aember_json_begin_object(writer);
    aember_json_key(writer, "manifestText");
    if (manifest_text != NULL) {
        aember_json_string_value(writer, manifest_text);
    } else {
        aember_json_null_value(writer);
    }
    aember_json_key(writer, "steps");
    aember_json_begin_array(writer);
    for (size_t index = 0; index < steps.count; index++) {
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "executable", "swift");
        aember_json_field_strings(writer, "arguments", aember_strings_list(&steps.items[index]));
        aember_json_end_object(writer);
    }
    aember_json_end_array(writer);
    aember_json_end_object(writer);
    steps_free(&steps);
    free(manifest_text);
    return AEMBER_OK;
}
