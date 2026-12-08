/**
    @file yarn_backend.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Yarn's dependencies, Yarn 1 and Yarn 2+.
    @details
    The port of the Swift pack's YarnBackend.swift. Reads the direct
    dependencies from package.json, as npm does, and the resolved graph
    from yarn.lock without running Yarn. Yarn 1's lockfile (its own
    format) keys each entry by the descriptors it satisfies
    ("chalk@^4.1.0"); a package's id is its name@version. Yarn 2 and
    later write YAML with a __metadata entry, descriptors with a protocol
    ("chalk@npm:^4.1.0") and each entry's resolution ("chalk@npm:4.1.2"),
    which is the package's id; the root workspace's entry gives the
    descriptors of the direct dependencies. A package's files are
    node_modules/<name> when installed there at its version; Plug'n'Play
    keeps them in zip archives, so they show none.

    A workspace's members (package.json's "workspaces") are the graph's
    members, their dependencies looked up by their own ranges; Yarn 2+'s
    lockfile has an entry per workspace, which is a member's package and
    gives its dependencies' descriptors. A member's add, remove and rule
    change run as `yarn workspace <name> ...`, which needs the member's
    package.json to name it.

    Changes differ between the two: Yarn 1 updates with `yarn upgrade`,
    Yarn 2+ with `yarn up -R`. Adding takes --dev, --optional and
    --exact; Yarn 1 takes a folder as file:<path>. Whether the folder
    uses Yarn 2+ is read from its files with each command.
*/

#include "node_backends.h"
#include "lockfile_text.h"

#include <stdlib.h>
#include <string.h>

aember_status_t yarn_manifest(aember_call_t *call) {
    return node_reply_manifest(call, NODE_MANAGER_YARN);
}

aember_status_t yarn_lockfiles(aember_call_t *call) {
    return node_reply_lockfiles(call, "yarn.lock");
}

// MARK: - Which Yarn

bool yarn_is_modern_lockfile(const char *text) {
    return strstr(text, "\n__metadata:") != NULL || aember_has_prefix(text, "__metadata:");
}

/// @brief Whether a folder uses Yarn 2 or later, from its lockfile and
/// package.json already read.
static bool is_modern(aember_call_t *call, const char *lock_text, const aember_json_t *manifest, const char *folder) {
    if (lock_text != NULL) {
        return yarn_is_modern_lockfile(lock_text);
    }
    const char *field = aember_json_get_string(manifest, "packageManager");
    if (field != NULL && aember_has_prefix(field, "yarn@")) {
        return !aember_has_prefix(field, "yarn@1.");
    }
    char *path = aember_path_join(folder, ".yarnrc.yml");
    bool found = path != NULL && aember_exists(call, path);
    free(path);
    return found;
}

bool yarn_is_modern(aember_call_t *call, const char *folder) {
    char *lock_path = aember_path_join(folder, "yarn.lock");
    char *manifest_path = aember_path_join(folder, "package.json");
    char *lock_text = lock_path != NULL ? aember_read_file(call, lock_path, NULL) : NULL;
    aember_json_t *manifest = manifest_path != NULL ? node_read_object(call, manifest_path, NULL) : NULL;
    bool modern = is_modern(call, lock_text, manifest, folder);
    aember_json_free(manifest);
    free(lock_text);
    free(manifest_path);
    free(lock_path);
    return modern;
}

char *yarn_name_of_descriptor(const char *descriptor) {
    const char *at = descriptor[0] != '\0' ? strchr(descriptor + 1, '@') : NULL;
    return aember_copy(descriptor, at != NULL ? (size_t)(at - descriptor) : strlen(descriptor));
}

// MARK: - Maps

/// @brief One key's value, and when it was put.
typedef struct map_entry {
    char *key;
    char *value;
    size_t order;
} map_entry_t;

/// @brief Strings by string: put in any order, then sealed, after which
/// the last value put for a key is found by binary search.
typedef struct map {
    map_entry_t *items;
    size_t count;
    bool failed;
} map_t;

/// @brief Puts a copy of a key and value.
static void map_put(map_t *map, const char *key, const char *value) {
    map_entry_t *items = realloc(map->items, (map->count + 1) * sizeof(map_entry_t));
    if (items == NULL) {
        map->failed = true;
        return;
    }
    map->items = items;
    map_entry_t *entry = &map->items[map->count];
    entry->key = aember_copy(key, strlen(key));
    entry->value = aember_copy(value, strlen(value));
    entry->order = map->count;
    if (entry->key == NULL || entry->value == NULL) {
        free(entry->key);
        free(entry->value);
        map->failed = true;
        return;
    }
    map->count++;
}

/// @brief Orders entries by key, then by when they were put.
static int compare_entries(const void *a, const void *b) {
    const map_entry_t *left = a;
    const map_entry_t *right = b;
    int order = strcmp(left->key, right->key);
    if (order != 0) {
        return order;
    }
    return left->order < right->order ? -1 : (left->order > right->order ? 1 : 0);
}

/// @brief Sorts the entries, keeping each key's last.
static void map_seal(map_t *map) {
    if (map->count < 2) {
        return;
    }
    qsort(map->items, map->count, sizeof(map_entry_t), compare_entries);
    size_t kept = 0;
    for (size_t index = 0; index < map->count; index++) {
        if (index + 1 < map->count && strcmp(map->items[index].key, map->items[index + 1].key) == 0) {
            free(map->items[index].key);
            free(map->items[index].value);
            continue;
        }
        map->items[kept++] = map->items[index];
    }
    map->count = kept;
}

/// @brief The first entry whose key isn't before a text, in a sealed map.
static size_t map_lower_bound(const map_t *map, const char *key) {
    size_t low = 0;
    size_t high = map->count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (strcmp(map->items[middle].key, key) < 0) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low;
}

/// @brief A key's value in a sealed map.
static const char *map_get(const map_t *map, const char *key) {
    if (key == NULL) {
        return NULL;
    }
    size_t index = map_lower_bound(map, key);
    return index < map->count && strcmp(map->items[index].key, key) == 0 ? map->items[index].value : NULL;
}

/// @brief Frees a map.
static void map_free(map_t *map) {
    for (size_t index = 0; index < map->count; index++) {
        free(map->items[index].key);
        free(map->items[index].value);
    }
    free(map->items);
    memset(map, 0, sizeof(*map));
}

// MARK: - yarn.lock

/// @brief What a lockfile gives, before checkouts and package.json.
typedef struct lock_graph {
    /// The packages, in the graph
    node_packages_t *packages;
    /// The id each direct dependency resolved to, by name
    map_t direct_ids;
    /// Each member's dependencies' ids, by name, in the members' order
    map_t *member_ids;
    /// Each member's own package id, or NULL, in the members' order
    char **member_package_ids;
    size_t member_count;
    /// Descriptors' keys, and keys' ids
    map_t key_of_descriptor;
    map_t id_of_key;
    bool failed;
} lock_graph_t;

/// @brief Frees what a lock graph holds but its packages.
static void lock_graph_free(lock_graph_t *lock_graph) {
    map_free(&lock_graph->direct_ids);
    for (size_t index = 0; index < lock_graph->member_count; index++) {
        map_free(&lock_graph->member_ids[index]);
        free(lock_graph->member_package_ids[index]);
    }
    free(lock_graph->member_ids);
    free(lock_graph->member_package_ids);
    map_free(&lock_graph->key_of_descriptor);
    map_free(&lock_graph->id_of_key);
}

/// @brief A descriptor's id: its key's.
static const char *lookup_descriptor(const lock_graph_t *lock_graph, const char *descriptor) {
    return map_get(&lock_graph->id_of_key, map_get(&lock_graph->key_of_descriptor, descriptor));
}

/// @brief Yarn 2+'s lookup: name@range, name@npm:range, or the first
/// descriptor starting name@range::.
static const char *lookup_modern(const lock_graph_t *lock_graph, const char *name, const char *range) {
    char *candidates[2] = {aember_format("%s@%s", name, range), aember_format("%s@npm:%s", name, range)};
    const char *found = NULL;
    bool tried = false;
    for (size_t index = 0; index < 2; index++) {
        const char *key = candidates[index] != NULL ? map_get(&lock_graph->key_of_descriptor, candidates[index]) : NULL;
        if (key != NULL && !tried) {
            found = map_get(&lock_graph->id_of_key, key);
            tried = true;
        }
        free(candidates[index]);
    }
    if (tried) {
        return found;
    }
    char *prefix = aember_format("%s@%s::", name, range);
    if (prefix == NULL) {
        return NULL;
    }
    size_t index = map_lower_bound(&lock_graph->key_of_descriptor, prefix);
    if (index < lock_graph->key_of_descriptor.count && aember_has_prefix(lock_graph->key_of_descriptor.items[index].key, prefix)) {
        found = map_get(&lock_graph->id_of_key, lock_graph->key_of_descriptor.items[index].value);
    }
    free(prefix);
    return found;
}

/// @brief Puts the ids of a manifest's direct dependencies into a map.
/// @param lock_graph The lock graph
/// @param manifest package.json's object
/// @param ranges The workspace's lock entry's dependencies, for Yarn 2+;
/// NULL for none
/// @param modern Whether the lockfile is Yarn 2+'s
/// @param ids Gets the ids
static void map_requirements(const lock_graph_t *lock_graph, const aember_json_t *manifest, const aember_json_t *ranges, bool modern, map_t *ids) {
    aember_strings_t names;
    aember_strings_t requirements;
    aember_strings_init(&names);
    aember_strings_init(&requirements);
    if (!node_requirements(manifest, &names, &requirements)) {
        ids->failed = true;
    }
    for (size_t index = 0; index < names.count && index < requirements.count; index++) {
        const char *id = NULL;
        if (modern) {
            const char *range = aember_json_get_string(ranges, names.items[index]);
            id = lookup_modern(lock_graph, names.items[index], range != NULL ? range : requirements.items[index]);
        } else {
            char *descriptor = aember_format("%s@%s", names.items[index], requirements.items[index]);
            id = descriptor != NULL ? lookup_descriptor(lock_graph, descriptor) : NULL;
            free(descriptor);
        }
        if (id != NULL) {
            map_put(ids, names.items[index], id);
        }
    }
    map_seal(ids);
    aember_strings_free(&names);
    aember_strings_free(&requirements);
}

/// @brief Puts a lockfile key's descriptors in the map.
/// @return The first descriptor, allocated, or NULL when the key has none
static char *put_descriptors(lock_graph_t *lock_graph, const char *key) {
    aember_strings_t descriptors;
    aember_strings_init(&descriptors);
    if (!lockfile_descriptors(key, &descriptors)) {
        lock_graph->failed = true;
    }
    for (size_t index = 0; index < descriptors.count; index++) {
        map_put(&lock_graph->key_of_descriptor, descriptors.items[index], key);
    }
    char *first = descriptors.count > 0 ? aember_copy(descriptors.items[0], strlen(descriptors.items[0])) : NULL;
    aember_strings_free(&descriptors);
    return first;
}

/// @brief Reads Yarn 1's lockfile.
/// @details
/// Each entry is one package, name@version; its key lists the
/// descriptors (name@range) it satisfies, which its dependents' and
/// package.json's ranges look up.
static void classic_graph(lock_graph_t *lock_graph, const aember_json_t *lock, const aember_json_t *manifest, const node_member_reads_t *members) {
    aember_strings_t keys;
    aember_strings_init(&keys);
    aember_strings_t seen;
    aember_strings_init(&seen);
    if (!node_sorted_keys(lock, &keys)) {
        lock_graph->failed = true;
    }
    for (size_t index = 0; index < keys.count; index++) {
        const char *key = keys.items[index];
        const aember_json_t *entry = aember_json_get(lock, key);
        if (aember_json_type(entry) != AEMBER_JSON_OBJECT) {
            continue;
        }
        char *first = put_descriptors(lock_graph, key);
        if (first == NULL) {
            continue;
        }
        char *name = yarn_name_of_descriptor(first);
        const char *range = name != NULL && strlen(first) > strlen(name) ? first + strlen(name) + 1 : "";
        const char *version = aember_json_get_string(entry, "version");
        char *id = name != NULL ? aember_format("%s@%s", name, version != NULL ? version : range) : NULL;
        if (id == NULL) {
            lock_graph->failed = true;
            free(name);
            free(first);
            continue;
        }
        map_put(&lock_graph->id_of_key, key, id);
        if (!aember_strings_contains(&seen, id)) {
            aember_strings_add(&seen, id);
            node_package_t *package = node_packages_add(lock_graph->packages, id, name);
            if (package == NULL || !node_set(&package->version, version)) {
                lock_graph->failed = true;
            } else {
                const char *resolved = aember_json_get_string(entry, "resolved");
                if (resolved == NULL) {
                    resolved = "";
                }
                const char *path = node_path_of_requirement(range);
                if (path != NULL) {
                    package->source_type = "path";
                    package->source_value = aember_copy(path, strlen(path));
                } else if (aember_has_prefix(resolved, "git") || strstr(resolved, "codeload.github.com") != NULL || aember_has_prefix(range, "github:") || aember_has_prefix(range, "git")) {
                    // As Swift's split at the first "#", which leaves out
                    // empty parts
                    const char *hash = strchr(resolved, '#');
                    size_t before = hash != NULL ? (size_t)(hash - resolved) : strlen(resolved);
                    const char *after = hash != NULL ? hash + 1 : "";
                    package->source_type = "git";
                    if (before > 0) {
                        package->source_value = aember_copy(resolved, before);
                        if (hash != NULL && after[0] != '\0') {
                            package->revision = aember_copy(after, strlen(after));
                        }
                    } else {
                        package->source_value = aember_copy(hash != NULL && after[0] != '\0' ? after : resolved, strlen(hash != NULL && after[0] != '\0' ? after : resolved));
                    }
                } else {
                    package->source_type = "registry";
                }
            }
        }
        free(id);
        free(name);
        free(first);
    }
    map_seal(&lock_graph->key_of_descriptor);
    map_seal(&lock_graph->id_of_key);
    for (size_t index = 0; index < keys.count; index++) {
        const char *key = keys.items[index];
        const aember_json_t *entry = aember_json_get(lock, key);
        const char *id = map_get(&lock_graph->id_of_key, key);
        long found = id != NULL && aember_json_type(entry) == AEMBER_JSON_OBJECT ? node_packages_find(lock_graph->packages, id) : -1;
        if (found < 0 || lock_graph->packages->items[found].dependencies.count > 0) {
            continue;
        }
        node_package_t *package = &lock_graph->packages->items[found];
        static const char *const child_sections[] = {"dependencies", "optionalDependencies", NULL};
        for (size_t section = 0; child_sections[section] != NULL; section++) {
            const aember_json_t *entries = aember_json_get(entry, child_sections[section]);
            aember_strings_t names;
            aember_strings_init(&names);
            node_sorted_keys(entries, &names);
            for (size_t child = 0; child < names.count; child++) {
                const char *range = aember_json_get_string(entries, names.items[child]);
                char *descriptor = range != NULL ? aember_format("%s@%s", names.items[child], range) : NULL;
                const char *child_id = descriptor != NULL ? lookup_descriptor(lock_graph, descriptor) : NULL;
                if (child_id != NULL) {
                    aember_strings_add(&package->dependencies, child_id);
                }
                free(descriptor);
            }
            aember_strings_free(&names);
        }
    }
    map_requirements(lock_graph, manifest, NULL, false, &lock_graph->direct_ids);
    for (size_t index = 0; index < members->count; index++) {
        map_requirements(lock_graph, members->items[index].manifest, NULL, false, &lock_graph->member_ids[index]);
    }
    if (keys.failed || seen.failed) {
        lock_graph->failed = true;
    }
    aember_strings_free(&seen);
    aember_strings_free(&keys);
}

/// @brief Reads Yarn 2+'s lockfile.
/// @details
/// Each entry but __metadata and the workspaces is one package, whose
/// resolution is its id. Descriptors carry a protocol (npm:, file:, a
/// link's ::locator=), so a range looks up as written, with npm: before
/// it, or as the start of a descriptor followed by "::". The root
/// workspace's dependencies give the direct ones' descriptors; without
/// it, package.json's ranges are looked up.
static void modern_graph(lock_graph_t *lock_graph, const aember_json_t *lock, const aember_json_t *manifest, const node_member_reads_t *members) {
    aember_strings_t keys;
    aember_strings_init(&keys);
    if (!node_sorted_keys(lock, &keys)) {
        lock_graph->failed = true;
    }
    const aember_json_t *root_dependencies = NULL;
    // The workspaces' paths, their lock entries' dependencies and ids
    aember_strings_t workspace_paths;
    aember_strings_t workspace_ids;
    aember_strings_init(&workspace_paths);
    aember_strings_init(&workspace_ids);
    const aember_json_t **workspace_dependencies = NULL;
    for (size_t index = 0; index < keys.count; index++) {
        const char *key = keys.items[index];
        const aember_json_t *entry = aember_json_get(lock, key);
        if (strcmp(key, "__metadata") == 0 || aember_json_type(entry) != AEMBER_JSON_OBJECT) {
            continue;
        }
        char *first = put_descriptors(lock_graph, key);
        const char *resolution = aember_json_get_string(entry, "resolution");
        if (resolution == NULL) {
            resolution = first != NULL ? first : key;
        }
        map_put(&lock_graph->id_of_key, key, resolution);
        const char *workspace = strstr(resolution, "@workspace:");
        const aember_json_t *dependencies = aember_json_get(entry, "dependencies");
        if (aember_json_type(dependencies) != AEMBER_JSON_OBJECT) {
            dependencies = NULL;
        }
        if (workspace != NULL) {
            const char *path = workspace + strlen("@workspace:");
            if (strcmp(path, ".") == 0) {
                root_dependencies = dependencies;
                free(first);
                continue;
            }
            // Another workspace: a member, and a package others use
            const aember_json_t **grown = realloc(workspace_dependencies, (workspace_paths.count + 1) * sizeof(aember_json_t *));
            if (grown == NULL) {
                lock_graph->failed = true;
                free(first);
                continue;
            }
            workspace_dependencies = grown;
            workspace_dependencies[workspace_paths.count] = dependencies;
            aember_strings_add(&workspace_paths, path);
            aember_strings_add(&workspace_ids, resolution);
            char *name = aember_copy(resolution, (size_t)(workspace - resolution));
            node_package_t *package = name != NULL ? node_packages_add(lock_graph->packages, resolution, name) : NULL;
            if (package == NULL || !node_set(&package->version, aember_json_get_string(entry, "version"))) {
                lock_graph->failed = true;
            } else {
                package->source_type = "path";
                package->source_value = aember_copy(path, strlen(path));
            }
            free(name);
            free(first);
            continue;
        }
        char *name = yarn_name_of_descriptor(resolution);
        const char *reference = name != NULL && strlen(resolution) > strlen(name) ? resolution + strlen(name) + 1 : "";
        node_package_t *package = name != NULL ? node_packages_add(lock_graph->packages, resolution, name) : NULL;
        free(name);
        if (package == NULL || !node_set(&package->version, aember_json_get_string(entry, "version"))) {
            lock_graph->failed = true;
            free(first);
            continue;
        }
        static const char *const path_protocols[] = {"file:", "portal:", "link:", NULL};
        const char *path = NULL;
        for (size_t protocol = 0; path_protocols[protocol] != NULL && path == NULL; protocol++) {
            if (aember_has_prefix(reference, path_protocols[protocol])) {
                path = reference + strlen(path_protocols[protocol]);
            }
        }
        if (aember_has_prefix(reference, "npm:")) {
            package->source_type = "registry";
        } else if (path != NULL) {
            package->source_type = "path";
            package->source_value = aember_copy(path, strcspn(path, "#:"));
        } else if (strstr(reference, "#commit=") != NULL || aember_has_prefix(reference, "https://") || aember_has_prefix(reference, "git")) {
            const char *commit = strstr(reference, "#commit=");
            size_t repository_length = commit != NULL ? (size_t)(commit - reference) : strlen(reference);
            const char *hash = memchr(reference, '#', repository_length);
            package->source_type = "git";
            package->source_value = aember_copy(reference, hash != NULL ? (size_t)(hash - reference) : repository_length);
            if (commit != NULL) {
                const char *revision = commit + strlen("#commit=");
                const char *next = strstr(revision, "#commit=");
                package->revision = aember_copy(revision, next != NULL ? (size_t)(next - revision) : strlen(revision));
            }
        } else {
            package->source_type = "unknown";
        }
        free(first);
    }
    map_seal(&lock_graph->key_of_descriptor);
    map_seal(&lock_graph->id_of_key);
    for (size_t index = 0; index < keys.count; index++) {
        const char *key = keys.items[index];
        const aember_json_t *entry = aember_json_get(lock, key);
        const char *id = map_get(&lock_graph->id_of_key, key);
        if (strcmp(key, "__metadata") == 0 || id == NULL || aember_json_type(entry) != AEMBER_JSON_OBJECT) {
            continue;
        }
        long found = node_packages_find(lock_graph->packages, id);
        if (found < 0 || lock_graph->packages->items[found].dependencies.count > 0) {
            continue;
        }
        node_package_t *package = &lock_graph->packages->items[found];
        const aember_json_t *entries = aember_json_get(entry, "dependencies");
        aember_strings_t names;
        aember_strings_init(&names);
        node_sorted_keys(entries, &names);
        for (size_t child = 0; child < names.count; child++) {
            const char *range = aember_json_get_string(entries, names.items[child]);
            const char *child_id = range != NULL ? lookup_modern(lock_graph, names.items[child], range) : NULL;
            if (child_id != NULL) {
                aember_strings_add(&package->dependencies, child_id);
            }
        }
        aember_strings_free(&names);
    }
    map_requirements(lock_graph, manifest, root_dependencies, true, &lock_graph->direct_ids);
    for (size_t index = 0; index < members->count; index++) {
        const aember_json_t *ranges = NULL;
        for (size_t workspace = 0; workspace < workspace_paths.count; workspace++) {
            if (strcmp(workspace_paths.items[workspace], members->items[index].path) == 0) {
                ranges = workspace_dependencies[workspace];
                node_set(&lock_graph->member_package_ids[index], workspace_ids.items[workspace]);
            }
        }
        map_requirements(lock_graph, members->items[index].manifest, ranges, true, &lock_graph->member_ids[index]);
    }
    if (keys.failed || workspace_paths.failed || workspace_ids.failed) {
        lock_graph->failed = true;
    }
    free(workspace_dependencies);
    aember_strings_free(&workspace_paths);
    aember_strings_free(&workspace_ids);
    aember_strings_free(&keys);
}

/// @brief The package of a sibling member a dependency names.
static const char *member_package(const node_member_reads_t *reads, const lock_graph_t *lock_graph, const char *name) {
    for (size_t index = 0; lock_graph != NULL && index < reads->count; index++) {
        if (strcmp(reads->items[index].name, name) == 0) {
            return lock_graph->member_package_ids[index];
        }
    }
    return NULL;
}

/// @brief Adds the members, their dependencies resolved through a lock
/// graph, or not resolved without one.
static void add_members(node_graph_t *graph, const node_member_reads_t *reads, const lock_graph_t *lock_graph) {
    for (size_t index = 0; index < reads->count; index++) {
        const node_member_read_t *read = &reads->items[index];
        node_member_t member = {0};
        member.has_name = read->has_name;
        node_dependencies_of(read->manifest, &member.dependencies);
        for (size_t dependency = 0; lock_graph != NULL && dependency < member.dependencies.count; dependency++) {
            const char *name = member.dependencies.items[dependency].name;
            const char *id = map_get(&lock_graph->member_ids[index], name);
            if (id == NULL) {
                id = member_package(reads, lock_graph, name);
            }
            node_set(&member.dependencies.items[dependency].resolved_id, id);
        }
        const char *package_id = lock_graph != NULL ? lock_graph->member_package_ids[index] : NULL;
        if (!node_set(&member.name, read->name) || !node_set(&member.path, read->path) || !node_set(&member.manifest, read->manifest_path) || !node_set(&member.package_id, package_id) || member.dependencies.failed) {
            graph->failed = true;
        }
        node_graph_add_member(graph, &member);
    }
}

/// @brief The version a package.json says, read through the host.
/// @return It, allocated, or NULL
static char *installed_version(aember_call_t *call, const char *folder) {
    char *path = aember_path_join(folder, "package.json");
    aember_json_t *object = path != NULL ? node_read_object(call, path, NULL) : NULL;
    const char *version = aember_json_get_string(object, "version");
    char *copy = version != NULL ? aember_copy(version, strlen(version)) : NULL;
    aember_json_free(object);
    free(path);
    return copy;
}

void yarn_graph(aember_call_t *call, const aember_json_t *manifest, const char *lock_text, const char *folder, node_graph_t *graph) {
    node_graph_init(graph);
    const char *root_name = aember_json_get_string(manifest, "name");
    graph->root_name = root_name != NULL ? aember_copy(root_name, strlen(root_name)) : node_last_component(folder);
    if (graph->root_name == NULL) {
        graph->failed = true;
    }
    node_dependencies_of(manifest, &graph->dependencies);
    aember_strings_t patterns;
    aember_strings_init(&patterns);
    node_member_reads_t reads = {0};
    if (!node_workspace_patterns(manifest, &patterns) || !node_workspace_members(call, &patterns, folder, &reads)) {
        graph->failed = true;
    }
    aember_strings_free(&patterns);
    if (lock_text == NULL) {
        add_members(graph, &reads, NULL);
        node_member_reads_free(&reads);
        return;
    }
    bool modern = yarn_is_modern_lockfile(lock_text);
    aember_json_t *lock = lockfile_parse(lock_text, modern ? LOCKFILE_YAML : LOCKFILE_YARN_CLASSIC);
    lock_graph_t lock_graph = {0};
    lock_graph.packages = &graph->packages;
    lock_graph.member_count = reads.count;
    lock_graph.member_ids = reads.count > 0 ? calloc(reads.count, sizeof(map_t)) : NULL;
    lock_graph.member_package_ids = reads.count > 0 ? calloc(reads.count, sizeof(char *)) : NULL;
    if (lock == NULL || (reads.count > 0 && (lock_graph.member_ids == NULL || lock_graph.member_package_ids == NULL))) {
        graph->failed = true;
        lock_graph.member_count = 0;
    } else if (modern) {
        modern_graph(&lock_graph, lock, manifest, &reads);
    } else {
        classic_graph(&lock_graph, lock, manifest, &reads);
        // Yarn 1's lockfile leaves workspaces out: their package.json
        // makes them packages
        for (size_t index = 0; index < reads.count; index++) {
            const node_member_read_t *read = &reads.items[index];
            char *id = aember_format("%s@workspace:%s", read->name, read->path);
            node_package_t *package = id != NULL ? node_packages_add(&graph->packages, id, read->name) : NULL;
            if (package == NULL || !node_set(&package->version, aember_json_get_string(read->manifest, "version")) || !node_set(&package->source_value, read->path)) {
                graph->failed = true;
            } else {
                package->source_type = "path";
            }
            lock_graph.member_package_ids[index] = id;
        }
    }
    if (lock_graph.failed) {
        graph->failed = true;
    }
    // A folder package's checkout is its folder; another's only the copy
    // hoisted to the top, when it is this version
    for (size_t index = 0; index < graph->packages.count; index++) {
        node_package_t *package = &graph->packages.items[index];
        if (strcmp(package->source_type, "path") == 0) {
            char *joined = aember_path_join(folder, package->source_value != NULL ? package->source_value : "");
            char *target = joined != NULL ? node_standardized(joined) : NULL;
            free(joined);
            if (target != NULL && aember_exists(call, target)) {
                package->checkout = target;
            } else {
                free(target);
            }
            continue;
        }
        char *top = aember_format("%s/node_modules/%s", folder, package->name);
        char *version = top != NULL ? installed_version(call, top) : NULL;
        if (version != NULL && package->version != NULL && strcmp(version, package->version) == 0) {
            package->checkout = top;
            top = NULL;
        }
        free(version);
        free(top);
    }
    for (size_t index = 0; index < graph->dependencies.count; index++) {
        node_dependency_t *dependency = &graph->dependencies.items[index];
        const char *id = map_get(&lock_graph.direct_ids, dependency->name);
        if (id == NULL) {
            id = member_package(&reads, &lock_graph, dependency->name);
        }
        node_set(&dependency->resolved_id, id);
    }
    graph->is_resolved = true;
    graph->has_edges = true;
    add_members(graph, &reads, lock_graph.member_count == reads.count ? &lock_graph : NULL);
    lock_graph_free(&lock_graph);
    aember_json_free(lock);
    node_member_reads_free(&reads);
}

aember_status_t yarn_read_graph(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *manifest_path = aember_json_get_string(input, "manifest");
    if (manifest_path == NULL) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "unreadable", "No manifest was given.");
    }
    char *folder = node_folder_of(manifest_path);
    char *name = node_last_component(manifest_path);
    char *lock_path = folder != NULL ? aember_path_join(folder, "yarn.lock") : NULL;
    aember_json_t *manifest = node_read_object(call, manifest_path, NULL);
    char *lock_text = manifest != NULL && lock_path != NULL ? aember_read_file(call, lock_path, NULL) : NULL;
    aember_status_t status;
    if (folder == NULL || name == NULL || lock_path == NULL) {
        status = aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    } else if (manifest == NULL) {
        status = node_reply_unreadable(call, name);
    } else {
        node_graph_t graph;
        yarn_graph(call, manifest, lock_text, folder, &graph);
        status = node_graph_reply(call, &graph);
        node_graph_free(&graph);
    }
    free(lock_text);
    aember_json_free(manifest);
    free(lock_path);
    free(name);
    free(folder);
    aember_json_free(input);
    return status;
}

// MARK: - Changes

aember_status_t yarn_reply_command(aember_call_t *call, const aember_json_t *change, const aember_json_t *graph, const aember_json_t *member, bool modern) {
    const char *type = aember_json_get_string(change, "type");
    const char *kind = aember_json_get_string(change, "kind");
    if (kind == NULL) {
        kind = "normal";
    }
    if (type == NULL) {
        return node_reply_cannot_make(call, change, "Yarn");
    }
    aember_strings_t workspace;
    aember_strings_init(&workspace);
    node_arguments_t arguments;
    node_arguments_init(&arguments);
    bool acts_on_member = strcmp(type, "add") == 0 || strcmp(type, "remove") == 0 || strcmp(type, "changeRule") == 0;
    bool made = true;
    if (acts_on_member && !aember_json_is_null(member)) {
        const char *name = aember_json_get_string(member, "name");
        if (!aember_json_bool(aember_json_get(member, "hasName"), true)) {
            made = node_arguments_cannot_make(&arguments);
        } else if (node_is_invalid_argument(name)) {
            made = node_arguments_add_checked(&arguments, name);
        } else {
            aember_strings_add(&workspace, "workspace");
            aember_strings_add(&workspace, name);
        }
    }
    const char *path_prefix = modern ? "" : "file:";
    if (!made) {
        // The error is set
    } else if (strcmp(type, "add") == 0) {
        const aember_json_t *spec = aember_json_get(change, "spec");
        aember_strings_add(&arguments.list, "add");
        node_add_arguments(&arguments, aember_json_get_string(spec, "name"), aember_json_get(spec, "rule"), kind, &node_yarn_flags, path_prefix);
    } else if (strcmp(type, "remove") == 0) {
        aember_strings_add(&arguments.list, "remove");
        node_arguments_add_checked(&arguments, aember_json_get_string(change, "name"));
    } else if (strcmp(type, "update") == 0) {
        const aember_json_t *names = aember_json_get(change, "names");
        if (modern) {
            aember_strings_add(&arguments.list, "up");
            aember_strings_add(&arguments.list, "-R");
        } else {
            aember_strings_add(&arguments.list, "upgrade");
        }
        bool checked = true;
        for (size_t index = 0; checked && index < aember_json_count(names); index++) {
            checked = node_arguments_add_checked(&arguments, aember_json_string(aember_json_at(names, index)));
        }
        if (checked && modern && aember_json_count(names) == 0) {
            aember_strings_add(&arguments.list, "*");
        }
    } else if (strcmp(type, "changeRule") == 0) {
        const char *name = aember_json_get_string(change, "name");
        const aember_json_t *rule = aember_json_get(change, "rule");
        const aember_json_t *dependency = node_find_dependency(graph, member, name, kind);
        const char *current = aember_json_get_string(aember_json_get(dependency, "rule"), "type");
        char *requirement = node_requirement_string(rule);
        if (dependency == NULL || (current != NULL && strcmp(current, "path") == 0) || requirement == NULL) {
            node_arguments_cannot_make(&arguments);
        } else {
            aember_strings_add(&arguments.list, "add");
            node_add_arguments(&arguments, name, rule, kind, &node_yarn_flags, path_prefix);
        }
        free(requirement);
    } else if (strcmp(type, "resolve") == 0) {
        aember_strings_add(&arguments.list, "install");
    } else {
        node_arguments_cannot_make(&arguments);
    }
    aember_status_t status = node_reply_command(call, change, "yarn", "Yarn", &workspace, &arguments, NULL);
    node_arguments_free(&arguments);
    aember_strings_free(&workspace);
    return status;
}

aember_status_t yarn_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *manifest = aember_json_get_string(input, "manifest");
    char *folder = manifest != NULL ? node_folder_of(manifest) : NULL;
    bool modern = folder != NULL && yarn_is_modern(call, folder);
    aember_status_t status = yarn_reply_command(call, aember_json_get(input, "change"), aember_json_get(input, "graph"), aember_json_get(input, "member"), modern);
    free(folder);
    aember_json_free(input);
    return status;
}

const char *const *yarn_audit_arguments(bool modern) {
    static const char *const modern_arguments[] = {"npm", "audit", "--all", "--recursive", "--json", NULL};
    static const char *const classic_arguments[] = {"audit", "--json", NULL};
    return modern ? modern_arguments : classic_arguments;
}
