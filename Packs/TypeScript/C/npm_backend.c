/**
    @file npm_backend.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief npm's dependencies.
    @details
    The port of the Swift pack's NPMBackend.swift. Reads a package.json's
    dependencies without the network or npm itself: the direct ones from
    package.json (dependencies, devDependencies, optionalDependencies),
    the resolved graph from package-lock.json (lockfile versions 2 and 3,
    whose packages map is keyed by install path). A package's
    dependencies are found as Node finds them, in the nearest
    node_modules up from the package, and its files are its folder in
    node_modules when installed. Files are read through the host.

    Changes run `npm install`, `npm uninstall` and `npm update`; a rule
    change installs the package again with the new requirement, in the
    section it was in. A workspace's members (package.json's
    "workspaces") are the graph's members: each one's dependencies
    resolve from its folder's key in the lockfile, and a change to one
    runs with `--workspace <folder>`.

    A package.json belongs to one of npm, pnpm and Yarn
    (node_manager_detect()); this backend takes it when the others
    don't.
*/

#include "node_backends.h"

#include <stdlib.h>
#include <string.h>

aember_status_t npm_manifest(aember_call_t *call) {
    return node_reply_manifest(call, NODE_MANAGER_NPM);
}

aember_status_t npm_lockfiles(aember_call_t *call) {
    return node_reply_lockfiles(call, "package-lock.json");
}

// MARK: - package-lock.json

char *npm_name_of_key(const char *key) {
    const char *marker = "node_modules/";
    const char *found = NULL;
    for (const char *cursor = strstr(key, marker); cursor != NULL; cursor = strstr(cursor + 1, marker)) {
        found = cursor;
    }
    if (found == NULL) {
        return node_last_component(key);
    }
    const char *name = found + strlen(marker);
    return aember_copy(name, strlen(name));
}

/// @brief Where a substring last is in a text.
static const char *last_occurrence(const char *text, const char *part) {
    const char *found = NULL;
    for (const char *cursor = strstr(text, part); cursor != NULL; cursor = strstr(cursor + 1, part)) {
        found = cursor;
    }
    return found;
}

char *npm_resolve(const char *name, const char *key, const aember_json_t *packages) {
    char *base = aember_copy(key, strlen(key));
    while (base != NULL) {
        char *candidate = base[0] == '\0' ? aember_format("node_modules/%s", name) : aember_format("%s/node_modules/%s", base, name);
        if (candidate == NULL) {
            break;
        }
        if (aember_json_get(packages, candidate) != NULL) {
            free(base);
            return candidate;
        }
        free(candidate);
        if (base[0] == '\0') {
            break;
        }
        // Up one package: drop "/node_modules/<name>", or leave a
        // top-level package for the root
        char *up = (char *)last_occurrence(base, "/node_modules/");
        if (up != NULL) {
            *up = '\0';
        } else {
            base[0] = '\0';
        }
    }
    free(base);
    return NULL;
}

/// @brief Resolves direct dependencies from a lockfile key.
static void resolve_dependencies(node_dependencies_t *dependencies, const char *key, const aember_json_t *packages) {
    for (size_t index = 0; packages != NULL && index < dependencies->count; index++) {
        free(dependencies->items[index].resolved_id);
        dependencies->items[index].resolved_id = npm_resolve(dependencies->items[index].name, key, packages);
    }
}

/// @brief A workspace's members, their dependencies resolved from their
/// folders.
static void add_members(aember_call_t *call, node_graph_t *graph, const aember_json_t *manifest, const char *folder, const aember_json_t *packages) {
    aember_strings_t patterns;
    aember_strings_init(&patterns);
    node_member_reads_t reads = {0};
    if (!node_workspace_patterns(manifest, &patterns) || !node_workspace_members(call, &patterns, folder, &reads)) {
        graph->failed = true;
    }
    for (size_t index = 0; index < reads.count; index++) {
        const node_member_read_t *read = &reads.items[index];
        node_member_t member = {0};
        member.has_name = read->has_name;
        node_dependencies_of(read->manifest, &member.dependencies);
        resolve_dependencies(&member.dependencies, read->path, packages);
        char *link = aember_format("node_modules/%s", read->name);
        bool linked = link != NULL && packages != NULL && aember_json_get(packages, link) != NULL;
        if (!node_set(&member.name, read->name) || !node_set(&member.path, read->path) || !node_set(&member.manifest, read->manifest_path) || !node_set(&member.package_id, linked ? link : NULL) || member.dependencies.failed) {
            graph->failed = true;
        }
        free(link);
        node_graph_add_member(graph, &member);
    }
    node_member_reads_free(&reads);
    aember_strings_free(&patterns);
}

/// @brief The dependency names of a lockfile entry, each once, in its
/// sections' order.
static void entry_dependency_names(const aember_json_t *entry, aember_strings_t *names) {
    static const char *const entry_sections[] = {"dependencies", "optionalDependencies", "peerDependencies", NULL};
    for (size_t section = 0; entry_sections[section] != NULL; section++) {
        aember_strings_t keys;
        aember_strings_init(&keys);
        node_sorted_keys(aember_json_get(entry, entry_sections[section]), &keys);
        for (size_t index = 0; index < keys.count; index++) {
            if (!aember_strings_contains(names, keys.items[index])) {
                aember_strings_add(names, keys.items[index]);
            }
        }
        if (keys.failed) {
            names->failed = true;
        }
        aember_strings_free(&keys);
    }
}

void npm_graph(aember_call_t *call, const aember_json_t *manifest, const aember_json_t *lock, const char *folder, node_graph_t *graph) {
    node_graph_init(graph);
    const char *name = aember_json_get_string(manifest, "name");
    graph->root_name = name != NULL ? aember_copy(name, strlen(name)) : node_last_component(folder);
    if (graph->root_name == NULL) {
        graph->failed = true;
    }
    node_dependencies_of(manifest, &graph->dependencies);
    const aember_json_t *packages = aember_json_get(lock, "packages");
    if (aember_json_type(packages) != AEMBER_JSON_OBJECT) {
        add_members(call, graph, manifest, folder, NULL);
        return;
    }
    aember_strings_t keys;
    aember_strings_init(&keys);
    if (!node_sorted_keys(packages, &keys)) {
        graph->failed = true;
    }
    for (size_t index = 0; index < keys.count; index++) {
        const char *key = keys.items[index];
        if (!aember_has_prefix(key, "node_modules/") && strstr(key, "/node_modules/") == NULL) {
            continue;
        }
        const aember_json_t *entry = aember_json_get(packages, key);
        if (aember_json_type(entry) != AEMBER_JSON_OBJECT) {
            continue;
        }
        const char *dependency_base = key;
        char *checkout = aember_path_join(folder, key);
        const char *source_type = "registry";
        const char *source_value = NULL;
        const char *resolved = aember_json_get_string(entry, "resolved");
        if (aember_json_bool(aember_json_get(entry, "link"), false) && resolved != NULL) {
            source_type = "path";
            source_value = resolved;
            free(checkout);
            checkout = aember_path_join(folder, resolved);
            const aember_json_t *target = aember_json_get(packages, resolved);
            if (aember_json_type(target) == AEMBER_JSON_OBJECT) {
                entry = target;
                dependency_base = resolved;
            }
        } else if (resolved != NULL && aember_has_prefix(resolved, "git")) {
            source_type = "git";
            source_value = resolved;
        }
        char *package_name = npm_name_of_key(key);
        node_package_t *package = package_name != NULL ? node_packages_add(&graph->packages, key, package_name) : NULL;
        free(package_name);
        if (package == NULL || checkout == NULL) {
            free(checkout);
            graph->failed = true;
            break;
        }
        package->source_type = source_type;
        package->checkout = checkout;
        if (!node_set(&package->source_value, source_value) || !node_set(&package->version, aember_json_get_string(entry, "version"))) {
            graph->failed = true;
        }
        aember_strings_t names;
        aember_strings_init(&names);
        entry_dependency_names(entry, &names);
        for (size_t child = 0; child < names.count; child++) {
            char *id = npm_resolve(names.items[child], dependency_base, packages);
            if (id != NULL) {
                aember_strings_add_owned(&package->dependencies, id);
            }
        }
        if (names.failed) {
            graph->failed = true;
        }
        aember_strings_free(&names);
    }
    aember_strings_free(&keys);
    // A checkout is kept only when it is there
    for (size_t index = 0; index < graph->packages.count; index++) {
        node_package_t *package = &graph->packages.items[index];
        if (package->checkout != NULL && !aember_exists(call, package->checkout)) {
            free(package->checkout);
            package->checkout = NULL;
        }
    }
    resolve_dependencies(&graph->dependencies, "", packages);
    graph->is_resolved = true;
    graph->has_edges = true;
    add_members(call, graph, manifest, folder, packages);
}

aember_status_t npm_read_graph(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *manifest_path = aember_json_get_string(input, "manifest");
    if (manifest_path == NULL) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "unreadable", "No manifest was given.");
    }
    char *folder = node_folder_of(manifest_path);
    char *name = node_last_component(manifest_path);
    char *lock_path = folder != NULL ? aember_path_join(folder, "package-lock.json") : NULL;
    aember_status_t status;
    aember_json_t *manifest = node_read_object(call, manifest_path, NULL);
    bool lock_unreadable = false;
    aember_json_t *lock = manifest != NULL && lock_path != NULL ? node_read_object(call, lock_path, &lock_unreadable) : NULL;
    if (folder == NULL || name == NULL || lock_path == NULL) {
        status = aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    } else if (manifest == NULL) {
        status = node_reply_unreadable(call, name);
    } else if (lock_unreadable) {
        status = node_reply_unreadable(call, "package-lock.json");
    } else {
        node_graph_t graph;
        npm_graph(call, manifest, lock, folder, &graph);
        status = node_graph_reply(call, &graph);
        node_graph_free(&graph);
    }
    aember_json_free(lock);
    aember_json_free(manifest);
    free(lock_path);
    free(name);
    free(folder);
    aember_json_free(input);
    return status;
}

// MARK: - Changes

/// @brief npm install's flag for the section a kind goes in.
static void add_save_argument(node_arguments_t *arguments, const char *kind) {
    if (strcmp(kind, "dev") == 0) {
        aember_strings_add(&arguments->list, "--save-dev");
    } else if (strcmp(kind, "optional") == 0) {
        aember_strings_add(&arguments->list, "--save-optional");
    }
}

/// @brief The arguments for a change, before a member's --workspace.
/// @return false with the arguments' error set
static bool root_arguments(const aember_json_t *change, const aember_json_t *graph, const aember_json_t *member, node_arguments_t *arguments) {
    const char *type = aember_json_get_string(change, "type");
    const char *kind = aember_json_get_string(change, "kind");
    if (kind == NULL) {
        kind = "normal";
    }
    if (type == NULL) {
        return node_arguments_cannot_make(arguments);
    }
    if (strcmp(type, "add") == 0) {
        if (strcmp(kind, "build") == 0) {
            return node_arguments_cannot_make(arguments);
        }
        const aember_json_t *spec = aember_json_get(change, "spec");
        const char *name = aember_json_get_string(spec, "name");
        if (node_is_invalid_argument(name)) {
            aember_strings_add(&arguments->list, "install");
            return node_arguments_add_checked(arguments, name);
        }
        const aember_json_t *rule = aember_json_get(spec, "rule");
        const char *rule_type = aember_json_get_string(rule, "type");
        aember_strings_add(&arguments->list, "install");
        if (aember_json_is_null(rule) || rule_type == NULL) {
            aember_strings_add(&arguments->list, name);
        } else if (strcmp(rule_type, "path") == 0) {
            if (!node_arguments_add_checked(arguments, aember_json_get_string(rule, "value"))) {
                return false;
            }
        } else if (strcmp(rule_type, "exact") == 0) {
            if (!node_arguments_add_versioned(arguments, name, aember_json_get_string(rule, "value"))) {
                return false;
            }
            aember_strings_add(&arguments->list, "--save-exact");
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
        add_save_argument(arguments, kind);
        return true;
    }
    if (strcmp(type, "remove") == 0) {
        aember_strings_add(&arguments->list, "uninstall");
        return node_arguments_add_checked(arguments, aember_json_get_string(change, "name"));
    }
    if (strcmp(type, "update") == 0) {
        aember_strings_add(&arguments->list, "update");
        const aember_json_t *names = aember_json_get(change, "names");
        for (size_t index = 0; index < aember_json_count(names); index++) {
            if (!node_arguments_add_checked(arguments, aember_json_string(aember_json_at(names, index)))) {
                return false;
            }
        }
        return true;
    }
    if (strcmp(type, "changeRule") == 0) {
        const char *name = aember_json_get_string(change, "name");
        const aember_json_t *rule = aember_json_get(change, "rule");
        const aember_json_t *dependency = node_find_dependency(graph, member, name, kind);
        const char *current = aember_json_get_string(aember_json_get(dependency, "rule"), "type");
        char *requirement = node_requirement_string(rule);
        if (dependency == NULL || (current != NULL && strcmp(current, "path") == 0) || requirement == NULL) {
            free(requirement);
            return node_arguments_cannot_make(arguments);
        }
        aember_strings_add(&arguments->list, "install");
        bool added = node_arguments_add_versioned(arguments, name, requirement);
        free(requirement);
        if (!added) {
            return false;
        }
        const char *rule_type = aember_json_get_string(rule, "type");
        if (rule_type != NULL && strcmp(rule_type, "exact") == 0) {
            aember_strings_add(&arguments->list, "--save-exact");
        }
        add_save_argument(arguments, kind);
        return true;
    }
    if (strcmp(type, "resolve") == 0) {
        aember_strings_add(&arguments->list, "install");
        return true;
    }
    return node_arguments_cannot_make(arguments);
}

aember_status_t npm_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const aember_json_t *change = aember_json_get(input, "change");
    const aember_json_t *graph = aember_json_get(input, "graph");
    const aember_json_t *member = aember_json_get(input, "member");
    node_arguments_t arguments;
    node_arguments_init(&arguments);
    aember_strings_t workspace;
    aember_strings_init(&workspace);
    bool made = root_arguments(change, graph, member, &arguments);
    const char *type = aember_json_get_string(change, "type");
    bool acts_on_member = type != NULL && (strcmp(type, "add") == 0 || strcmp(type, "remove") == 0 || strcmp(type, "changeRule") == 0);
    if (made && !aember_json_is_null(member) && acts_on_member) {
        const char *path = aember_json_get_string(member, "path");
        if (node_is_invalid_argument(path)) {
            node_arguments_add_checked(&arguments, path);
        } else {
            aember_strings_add(&workspace, "--workspace");
            aember_strings_add(&workspace, path);
        }
    }
    aember_status_t status = node_reply_command(call, change, "npm", "npm", NULL, &arguments, &workspace);
    aember_strings_free(&workspace);
    node_arguments_free(&arguments);
    aember_json_free(input);
    return status;
}
