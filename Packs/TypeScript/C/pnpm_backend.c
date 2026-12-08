/**
    @file pnpm_backend.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief pnpm's dependencies.
    @details
    The port of the Swift pack's PNPMBackend.swift. Reads the direct
    dependencies from package.json, as npm does, and the resolved graph
    from pnpm-lock.yaml without running pnpm: lockfile version 9
    (packages and snapshots, keys "name@version(peer@version)") and 6
    (packages only, keys "/name@version"), the root importer's sections
    giving each direct dependency's version. A link: dependency is a
    folder. A package's files are its folder in node_modules/.pnpm when
    installed. A workspace's members (pnpm-workspace.yaml's "packages")
    are the graph's members: each one's importer in the lockfile gives
    its dependencies' versions, as the root's does, and a link: to a
    sibling is that folder.

    Changes run `pnpm add` (--save-dev, --save-optional, --save-exact),
    `pnpm remove`, `pnpm update` and `pnpm install`; a member's add,
    remove and rule change run with `--filter ./<folder>`.
*/

#include "node_backends.h"
#include "lockfile_text.h"

#include <stdlib.h>
#include <string.h>

aember_status_t pnpm_manifest(aember_call_t *call) {
    return node_reply_manifest(call, NODE_MANAGER_PNPM);
}

aember_status_t pnpm_lockfiles(aember_call_t *call) {
    return node_reply_lockfiles(call, "pnpm-lock.yaml");
}

// MARK: - pnpm-lock.yaml

char *pnpm_base_path(const char *key) {
    const char *start = key[0] == '/' ? key + 1 : key;
    const char *paren = strchr(start, '(');
    return aember_copy(start, paren != NULL ? (size_t)(paren - start) : strlen(start));
}

bool pnpm_name_and_version(const char *key, char **name, char **version) {
    *name = NULL;
    *version = NULL;
    char *base = pnpm_base_path(key);
    if (base == NULL) {
        return false;
    }
    const char *at = base[0] != '\0' ? strchr(base + 1, '@') : NULL;
    if (at == NULL) {
        free(base);
        return false;
    }
    *name = aember_copy(base, (size_t)(at - base));
    *version = aember_copy(at + 1, strlen(at + 1));
    free(base);
    if (*name == NULL || *version == NULL) {
        free(*name);
        free(*version);
        *name = NULL;
        *version = NULL;
        return false;
    }
    return true;
}

char *pnpm_store_folder_name(const char *key) {
    const char *start = key[0] == '/' ? key + 1 : key;
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    for (const char *c = start; *c != '\0'; c++) {
        if (c[0] == ')' && c[1] == '(') {
            aember_buffer_append(&buffer, "_", 1);
            c++;
        } else if (*c == '(') {
            aember_buffer_append(&buffer, "_", 1);
        } else if (*c == ')') {
            continue;
        } else if (*c == '/' || *c == ':') {
            aember_buffer_append(&buffer, "+", 1);
        } else {
            aember_buffer_append(&buffer, c, 1);
        }
    }
    return aember_buffer_take(&buffer);
}

char *pnpm_relative_path(const char *path, const char *base) {
    if (base[0] == '\0') {
        return aember_copy(path, strlen(path));
    }
    aember_strings_t parts;
    aember_strings_init(&parts);
    const char *sources[] = {base, path};
    for (size_t source = 0; source < 2; source++) {
        const char *cursor = sources[source];
        while (*cursor != '\0') {
            while (*cursor == '/') {
                cursor++;
            }
            const char *end = cursor;
            while (*end != '\0' && *end != '/') {
                end++;
            }
            size_t length = (size_t)(end - cursor);
            if (length == 0) {
                break;
            }
            if (source == 1 && length == 1 && cursor[0] == '.') {
                // Nothing
            } else if (source == 1 && length == 2 && cursor[0] == '.' && cursor[1] == '.') {
                if (parts.count > 0) {
                    free(parts.items[--parts.count]);
                    parts.items[parts.count] = NULL;
                }
            } else {
                aember_strings_add_owned(&parts, aember_copy(cursor, length));
            }
            cursor = end;
        }
    }
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    for (size_t index = 0; index < parts.count; index++) {
        if (index > 0) {
            aember_buffer_append(&buffer, "/", 1);
        }
        aember_buffer_append_string(&buffer, parts.items[index]);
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

/// @brief What a graph's resolution shares.
typedef struct pnpm_context {
    aember_call_t *call;
    const char *folder;
    const aember_json_t *snapshots;
    /// "" for version 9, "/" for version 6
    const char *prefix;
    node_graph_t *graph;
    /// The folders whose package.json gives a package's version: the
    /// package's id, and the folder relative to the root
    aember_strings_t version_ids;
    aember_strings_t version_paths;
} pnpm_context_t;

/// @brief A dependency's key: name@version, or its version when that is
/// a key itself (v6's file:, an alias's name@version).
/// @return The key, allocated, or NULL
static char *snapshot_key(const pnpm_context_t *context, const char *name, const char *version) {
    char *candidates[3] = {aember_format("%s%s@%s", context->prefix, name, version), aember_copy(version, strlen(version)), aember_format("/%s", version)};
    char *found = NULL;
    for (size_t index = 0; index < 3; index++) {
        if (found == NULL && candidates[index] != NULL && aember_json_get(context->snapshots, candidates[index]) != NULL) {
            found = candidates[index];
        } else {
            free(candidates[index]);
        }
    }
    return found;
}

/// @brief Reads the snapshots into packages.
static void add_snapshots(pnpm_context_t *context, const aember_json_t *packages) {
    aember_strings_t keys;
    aember_strings_init(&keys);
    if (!node_sorted_keys(context->snapshots, &keys)) {
        context->graph->failed = true;
    }
    for (size_t index = 0; index < keys.count; index++) {
        const char *key = keys.items[index];
        const aember_json_t *snapshot = aember_json_get(context->snapshots, key);
        const aember_json_t *entry = aember_json_get(packages, key);
        if (aember_json_type(entry) != AEMBER_JSON_OBJECT) {
            char *base = pnpm_base_path(key);
            char *prefixed = base != NULL ? aember_format("%s%s", context->prefix, base) : NULL;
            entry = prefixed != NULL ? aember_json_get(packages, prefixed) : NULL;
            free(base);
            free(prefixed);
        }
        if (aember_json_type(entry) != AEMBER_JSON_OBJECT) {
            entry = NULL;
        }
        const aember_json_t *resolution = aember_json_get(entry, "resolution");
        if (aember_json_type(resolution) != AEMBER_JSON_OBJECT) {
            resolution = NULL;
        }
        char *split_name = NULL;
        char *split_version = NULL;
        pnpm_name_and_version(key, &split_name, &split_version);
        const char *name = aember_json_get_string(entry, "name");
        const char *version = aember_json_get_string(entry, "version");
        if (name == NULL) {
            name = split_name;
        }
        if (version == NULL) {
            version = split_version;
        }
        if (name == NULL) {
            free(split_name);
            free(split_version);
            continue;
        }
        const char *source_type = "registry";
        const char *source_value = NULL;
        const char *directory = aember_json_get_string(resolution, "directory");
        const char *repository = aember_json_get_string(resolution, "repo");
        const char *tarball = aember_json_get_string(resolution, "tarball");
        if (directory != NULL) {
            source_type = "path";
            source_value = directory;
            version = NULL;
            aember_strings_add(&context->version_ids, key);
            aember_strings_add(&context->version_paths, directory);
        } else if (repository != NULL) {
            source_type = "git";
            source_value = repository;
            version = NULL;
        } else if (tarball != NULL && aember_has_prefix(tarball, "file:")) {
            source_type = "path";
            source_value = tarball + strlen("file:");
        }
        char *store_name = pnpm_store_folder_name(key);
        char *store = store_name != NULL ? aember_format("%s/node_modules/.pnpm/%s/node_modules/%s", context->folder, store_name, name) : NULL;
        free(store_name);
        node_package_t *package = store != NULL ? node_packages_add(&context->graph->packages, key, name) : NULL;
        if (package == NULL) {
            free(store);
            free(split_name);
            free(split_version);
            context->graph->failed = true;
            break;
        }
        package->source_type = source_type;
        package->checkout = store;
        if (!node_set(&package->version, version) || !node_set(&package->revision, aember_json_get_string(resolution, "commit")) || !node_set(&package->source_value, source_value)) {
            context->graph->failed = true;
        }
        static const char *const child_sections[] = {"dependencies", "optionalDependencies", NULL};
        for (size_t section = 0; child_sections[section] != NULL; section++) {
            const aember_json_t *entries = aember_json_get(snapshot, child_sections[section]);
            aember_strings_t children;
            aember_strings_init(&children);
            node_sorted_keys(entries, &children);
            for (size_t child = 0; child < children.count; child++) {
                const char *child_version = aember_json_get_string(entries, children.items[child]);
                char *child_key = child_version != NULL ? snapshot_key(context, children.items[child], child_version) : NULL;
                if (child_key != NULL) {
                    aember_strings_add_owned(&package->dependencies, child_key);
                }
            }
            aember_strings_free(&children);
        }
        free(split_name);
        free(split_version);
    }
    aember_strings_free(&keys);
}

/// @brief An importer's direct dependencies, resolved; base is the
/// importer's folder, which its link: paths are relative to.
static void resolve_importer(pnpm_context_t *context, node_dependencies_t *direct, const aember_json_t *importer, const char *base) {
    static const char *const importer_sections[] = {"dependencies", "devDependencies", "optionalDependencies", NULL};
    // Each name's version; a later section's replaces an earlier's
    aember_strings_t names;
    aember_strings_t versions;
    aember_strings_init(&names);
    aember_strings_init(&versions);
    for (size_t section = 0; importer_sections[section] != NULL; section++) {
        const aember_json_t *entries = aember_json_get(importer, importer_sections[section]);
        aember_strings_t keys;
        aember_strings_init(&keys);
        node_sorted_keys(entries, &keys);
        for (size_t index = 0; index < keys.count; index++) {
            const aember_json_t *value = aember_json_get(entries, keys.items[index]);
            const char *version = aember_json_type(value) == AEMBER_JSON_OBJECT ? aember_json_get_string(value, "version") : aember_json_string(value);
            if (version == NULL) {
                continue;
            }
            bool replaced = false;
            for (size_t known = 0; known < names.count && !replaced; known++) {
                if (strcmp(names.items[known], keys.items[index]) == 0) {
                    node_set(&versions.items[known], version);
                    replaced = true;
                }
            }
            if (!replaced) {
                aember_strings_add(&names, keys.items[index]);
                aember_strings_add(&versions, version);
            }
        }
        aember_strings_free(&keys);
    }
    for (size_t index = 0; index < direct->count; index++) {
        node_dependency_t *dependency = &direct->items[index];
        const char *version = NULL;
        for (size_t known = 0; known < names.count && version == NULL; known++) {
            if (strcmp(names.items[known], dependency->name) == 0) {
                version = versions.items[known];
            }
        }
        if (version == NULL) {
            continue;
        }
        free(dependency->resolved_id);
        dependency->resolved_id = NULL;
        if (!aember_has_prefix(version, "link:")) {
            dependency->resolved_id = snapshot_key(context, dependency->name, version);
            continue;
        }
        char *path = pnpm_relative_path(version + strlen("link:"), base);
        char *id = path != NULL ? aember_format("%s@link:%s", dependency->name, path) : NULL;
        if (id == NULL) {
            free(path);
            context->graph->failed = true;
            continue;
        }
        if (node_packages_find(&context->graph->packages, id) < 0) {
            node_package_t *package = node_packages_add(&context->graph->packages, id, dependency->name);
            if (package != NULL) {
                package->source_type = "path";
                package->source_value = aember_copy(path, strlen(path));
                package->checkout = aember_path_join(context->folder, path);
                aember_strings_add(&context->version_ids, id);
                aember_strings_add(&context->version_paths, path);
            } else {
                context->graph->failed = true;
            }
        }
        dependency->resolved_id = id;
        free(path);
    }
    if (names.failed || versions.failed) {
        context->graph->failed = true;
    }
    aember_strings_free(&names);
    aember_strings_free(&versions);
}

/// @brief Adds the members with their dependencies, unresolved.
static void add_unresolved_members(node_graph_t *graph, const node_member_reads_t *reads) {
    for (size_t index = 0; index < reads->count; index++) {
        const node_member_read_t *read = &reads->items[index];
        node_member_t member = {0};
        member.has_name = read->has_name;
        node_dependencies_of(read->manifest, &member.dependencies);
        if (!node_set(&member.name, read->name) || !node_set(&member.path, read->path) || !node_set(&member.manifest, read->manifest_path) || member.dependencies.failed) {
            graph->failed = true;
        }
        node_graph_add_member(graph, &member);
    }
}

void pnpm_graph(aember_call_t *call, const aember_json_t *manifest, const aember_json_t *lock, const char *folder, const aember_strings_t *workspace, node_graph_t *graph) {
    node_graph_init(graph);
    const char *root_name = aember_json_get_string(manifest, "name");
    graph->root_name = root_name != NULL ? aember_copy(root_name, strlen(root_name)) : node_last_component(folder);
    if (graph->root_name == NULL) {
        graph->failed = true;
    }
    node_dependencies_of(manifest, &graph->dependencies);
    node_member_reads_t reads = {0};
    if (workspace != NULL && workspace->count > 0 && !node_workspace_members(call, workspace, folder, &reads)) {
        graph->failed = true;
    }
    if (lock == NULL || aember_json_get(lock, "lockfileVersion") == NULL) {
        add_unresolved_members(graph, &reads);
        node_member_reads_free(&reads);
        return;
    }
    const char *version_text = aember_json_get_string(lock, "lockfileVersion");
    long major = 0;
    for (const char *c = version_text != NULL ? version_text : ""; *c >= '0' && *c <= '9' && major < 100000; c++) {
        major = major * 10 + (*c - '0');
    }
    const aember_json_t *packages = aember_json_get(lock, "packages");
    if (aember_json_type(packages) != AEMBER_JSON_OBJECT) {
        packages = NULL;
    }
    const aember_json_t *snapshots = major >= 9 ? aember_json_get(lock, "snapshots") : packages;
    if (aember_json_type(snapshots) != AEMBER_JSON_OBJECT) {
        snapshots = NULL;
    }
    const aember_json_t *importers = aember_json_get(lock, "importers");
    const aember_json_t *importer = aember_json_get(importers, ".");
    if (aember_json_type(importer) != AEMBER_JSON_OBJECT) {
        importer = lock;
    }
    pnpm_context_t context = {call, folder, snapshots, major >= 9 ? "" : "/", graph, {0}, {0}};
    aember_strings_init(&context.version_ids);
    aember_strings_init(&context.version_paths);
    add_snapshots(&context, packages);
    resolve_importer(&context, &graph->dependencies, importer, "");
    for (size_t index = 0; index < reads.count; index++) {
        const node_member_read_t *read = &reads.items[index];
        node_member_t member = {0};
        member.has_name = read->has_name;
        node_dependencies_of(read->manifest, &member.dependencies);
        const aember_json_t *member_importer = aember_json_get(importers, read->path);
        resolve_importer(&context, &member.dependencies, aember_json_type(member_importer) == AEMBER_JSON_OBJECT ? member_importer : NULL, read->path);
        if (!node_set(&member.name, read->name) || !node_set(&member.path, read->path) || !node_set(&member.manifest, read->manifest_path) || member.dependencies.failed) {
            graph->failed = true;
        }
        node_graph_add_member(graph, &member);
    }
    node_member_reads_free(&reads);
    // A checkout is kept only when it is there
    for (size_t index = 0; index < graph->packages.count; index++) {
        node_package_t *package = &graph->packages.items[index];
        if (package->checkout != NULL && !aember_exists(call, package->checkout)) {
            free(package->checkout);
            package->checkout = NULL;
        }
    }
    // A direct package not in the store is still linked at the top
    for (size_t index = 0; index < graph->dependencies.count; index++) {
        const node_dependency_t *dependency = &graph->dependencies.items[index];
        if (dependency->resolved_id == NULL) {
            continue;
        }
        char *top = aember_format("%s/node_modules/%s", folder, dependency->name);
        long found = node_packages_find(&graph->packages, dependency->resolved_id);
        if (top != NULL && found >= 0 && graph->packages.items[found].checkout == NULL && aember_exists(call, top)) {
            graph->packages.items[found].checkout = top;
            top = NULL;
        }
        free(top);
    }
    // A folder's version is its package.json's
    for (size_t index = 0; index < context.version_ids.count && index < context.version_paths.count; index++) {
        long found = node_packages_find(&graph->packages, context.version_ids.items[index]);
        char *relative = aember_format("%s/package.json", context.version_paths.items[index]);
        char *path = relative != NULL ? aember_path_join(folder, relative) : NULL;
        free(relative);
        char *data = NULL;
        size_t length = 0;
        if (found >= 0 && path != NULL && call->host->read(call, path, &data, &length) == AEMBER_OK) {
            aember_json_t *object = aember_json_parse(data, length);
            call->host->release(data);
            const char *version = aember_json_type(object) == AEMBER_JSON_OBJECT ? aember_json_get_string(object, "version") : NULL;
            node_set(&graph->packages.items[found].version, version);
            aember_json_free(object);
        }
        free(path);
    }
    if (context.version_ids.failed || context.version_paths.failed) {
        graph->failed = true;
    }
    aember_strings_free(&context.version_ids);
    aember_strings_free(&context.version_paths);
    graph->is_resolved = true;
    graph->has_edges = true;
    // A member another one links to is that package
    for (size_t index = 0; index < graph->member_count; index++) {
        node_member_t *member = &graph->members[index];
        for (size_t package = 0; package < graph->packages.count; package++) {
            const node_package_t *candidate = &graph->packages.items[package];
            if (strcmp(candidate->source_type, "path") == 0 && candidate->source_value != NULL && strcmp(candidate->source_value, member->path) == 0) {
                node_set(&member->package_id, candidate->id);
                break;
            }
        }
    }
}

aember_status_t pnpm_read_graph(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *manifest_path = aember_json_get_string(input, "manifest");
    if (manifest_path == NULL) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "unreadable", "No manifest was given.");
    }
    char *folder = node_folder_of(manifest_path);
    char *name = node_last_component(manifest_path);
    char *lock_path = folder != NULL ? aember_path_join(folder, "pnpm-lock.yaml") : NULL;
    char *workspace_path = folder != NULL ? aember_path_join(folder, "pnpm-workspace.yaml") : NULL;
    aember_json_t *manifest = node_read_object(call, manifest_path, NULL);
    char *lock_text = manifest != NULL && lock_path != NULL ? aember_read_file(call, lock_path, NULL) : NULL;
    char *workspace_text = manifest != NULL && workspace_path != NULL ? aember_read_file(call, workspace_path, NULL) : NULL;
    aember_json_t *lock = lock_text != NULL ? lockfile_parse(lock_text, LOCKFILE_YAML) : NULL;
    aember_strings_t workspace;
    aember_strings_init(&workspace);
    bool read = workspace_text == NULL || node_pnpm_patterns(workspace_text, &workspace);
    aember_status_t status;
    if (folder == NULL || name == NULL || lock_path == NULL || workspace_path == NULL || !read || (lock_text != NULL && lock == NULL)) {
        status = aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    } else if (manifest == NULL) {
        status = node_reply_unreadable(call, name);
    } else {
        node_graph_t graph;
        pnpm_graph(call, manifest, lock, folder, &workspace, &graph);
        status = node_graph_reply(call, &graph);
        node_graph_free(&graph);
    }
    aember_strings_free(&workspace);
    aember_json_free(lock);
    free(workspace_text);
    free(lock_text);
    aember_json_free(manifest);
    free(workspace_path);
    free(lock_path);
    free(name);
    free(folder);
    aember_json_free(input);
    return status;
}

// MARK: - Changes

/// @brief The arguments for a change, before a member's --filter.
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
        const aember_json_t *spec = aember_json_get(change, "spec");
        aember_strings_add(&arguments->list, "add");
        return node_add_arguments(arguments, aember_json_get_string(spec, "name"), aember_json_get(spec, "rule"), kind, &node_save_flags, "");
    }
    if (strcmp(type, "remove") == 0) {
        aember_strings_add(&arguments->list, "remove");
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
        bool changeable = dependency != NULL && (current == NULL || strcmp(current, "path") != 0) && requirement != NULL;
        free(requirement);
        if (!changeable) {
            return node_arguments_cannot_make(arguments);
        }
        aember_strings_add(&arguments->list, "add");
        return node_add_arguments(arguments, name, rule, kind, &node_save_flags, "");
    }
    if (strcmp(type, "resolve") == 0) {
        aember_strings_add(&arguments->list, "install");
        return true;
    }
    return node_arguments_cannot_make(arguments);
}

aember_status_t pnpm_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const aember_json_t *change = aember_json_get(input, "change");
    const aember_json_t *member = aember_json_get(input, "member");
    node_arguments_t arguments;
    node_arguments_init(&arguments);
    aember_strings_t filter;
    aember_strings_init(&filter);
    bool made = root_arguments(change, aember_json_get(input, "graph"), member, &arguments);
    const char *type = aember_json_get_string(change, "type");
    bool acts_on_member = type != NULL && (strcmp(type, "add") == 0 || strcmp(type, "remove") == 0 || strcmp(type, "changeRule") == 0);
    if (made && !aember_json_is_null(member) && acts_on_member) {
        const char *path = aember_json_get_string(member, "path");
        if (node_is_invalid_argument(path)) {
            node_arguments_add_checked(&arguments, path);
        } else {
            aember_strings_add(&filter, "--filter");
            aember_strings_add_owned(&filter, aember_format("./%s", path));
        }
    }
    aember_status_t status = node_reply_command(call, change, "pnpm", "pnpm", &filter, &arguments, NULL);
    aember_strings_free(&filter);
    node_arguments_free(&arguments);
    aember_json_free(input);
    return status;
}
