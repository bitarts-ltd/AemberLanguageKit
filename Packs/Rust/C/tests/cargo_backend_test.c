/**
    @file cargo_backend_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for cargo_backend.c: reading Cargo's output and files,
    the graph, the declaration, the commands, the checks and crates.io's
    answers.
    @details
    The cases of the Swift pack's CargoBackendTests, CargoCommandTests,
    CargoChecksTests and CratesIOSearchTests that need no host, with the
    same inputs and expectations: cargo metadata --no-deps for the root
    package and for workspace members, Cargo.lock's packages, the graph
    with two versions of one crate, git revisions, registry sources and
    without a lockfile, finding a dependency in Cargo.toml, the commands
    for every change, the dry run's and cargo audit's reports, and
    crates.io's searches and versions. What reads through the host
    (finding Cargo's folders, running cargo, asking crates.io) is in
    rust_pack_test.c. The graph's helpers the Swift tests used
    (indirectPackages, requiredBy, children) are written here over the
    graph's JSON.
*/

#define _POSIX_C_SOURCE 200809L

#include "cargo_backend.h"
#include "test_support.h"

#include <strings.h>

// MARK: - Helpers

/// @brief Reads a fixture as cargo metadata for a manifest.
static bool metadata_of(const char *fixture, const char *manifest, cargo_metadata_t *metadata) {
    size_t length = 0;
    char *text = read_fixture(fixture, &length);
    cargo_error_t error;
    memset(&error, 0, sizeof(error));
    bool parsed = cargo_parse_metadata(text, length, manifest, NULL, metadata, &error);
    cargo_error_free(&error);
    free(text);
    return parsed;
}

/// @brief Reads a fixture as Cargo.lock.
static void lock_of(const char *fixture, cargo_lock_t *lock) {
    char *text = read_fixture(fixture, NULL);
    CHECK(cargo_parse_lock(text, lock));
    free(text);
}

/// @brief Whether dependencies' names are exactly the NULL-ended ones.
static bool names_are(const cargo_dependencies_t *dependencies, const char *const *expected) {
    size_t count = 0;
    while (expected[count] != NULL) {
        count++;
    }
    if (dependencies->count != count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!same(dependencies->items[i].name, expected[i])) {
            return false;
        }
    }
    return true;
}

/// @brief Whether dependencies' kinds are exactly the NULL-ended ones.
static bool kinds_are(const cargo_dependencies_t *dependencies, const char *const *expected) {
    size_t count = 0;
    while (expected[count] != NULL) {
        count++;
    }
    if (dependencies->count != count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!same(dependencies->items[i].kind, expected[i])) {
            return false;
        }
    }
    return true;
}

/// @brief A lock's package by id, or NULL.
static const cargo_lock_package_t *lock_package(const cargo_lock_t *lock, const char *id) {
    for (size_t i = 0; i < lock->count; i++) {
        if (same(lock->items[i].id, id)) {
            return &lock->items[i];
        }
    }
    return NULL;
}

/// @brief Whether a string list is exactly the NULL-ended strings.
static bool list_is(const aember_strings_t *list, const char *const *expected) {
    size_t count = 0;
    while (expected[count] != NULL) {
        count++;
    }
    if (list->count != count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!same(list->items[i], expected[i])) {
            return false;
        }
    }
    return true;
}

/// @brief Writes the graph and parses it back.
static aember_json_t *graph_of(const cargo_metadata_t *metadata, const cargo_lock_t *lock, const cargo_checkouts_t *checkouts) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    cargo_write_graph(&writer, metadata, lock, checkouts);
    return written(&writer);
}

/// @brief Whether an id is a direct dependency of the root, of a member,
/// or a member, as PackageGraph.workspaceIDs.
static bool is_workspace_id(const aember_json_t *graph, const char *id) {
    if (find_by(aember_json_get(graph, "dependencies"), "resolvedID", id) != NULL) {
        return true;
    }
    const aember_json_t *members = aember_json_get(graph, "members");
    for (size_t i = 0; i < aember_json_count(members); i++) {
        const aember_json_t *member = aember_json_at(members, i);
        if (same(aember_json_get_string(member, "packageID"), id) || find_by(aember_json_get(member, "dependencies"), "resolvedID", id) != NULL) {
            return true;
        }
    }
    return false;
}

/// @brief Whether the indirect packages' ids (those no direct dependency
/// or member is) are exactly the NULL-ended ones, sorted by name.
static bool indirect_are(const aember_json_t *graph, const char *const *expected) {
    const aember_json_t *packages = aember_json_get(graph, "packages");
    const char *ids[64];
    const char *names[64];
    size_t count = 0;
    for (size_t i = 0; i < aember_json_count(packages) && count < 64; i++) {
        const aember_json_t *package = aember_json_at(packages, i);
        const char *id = aember_json_get_string(package, "id");
        if (!is_workspace_id(graph, id)) {
            size_t j = count++;
            const char *name = aember_json_get_string(package, "name");
            while (j > 0 && strcasecmp(names[j - 1], name) > 0) {
                ids[j] = ids[j - 1];
                names[j] = names[j - 1];
                j--;
            }
            ids[j] = id;
            names[j] = name;
        }
    }
    size_t expected_count = 0;
    while (expected[expected_count] != NULL) {
        expected_count++;
    }
    if (count != expected_count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!same(ids[i], expected[i])) {
            return false;
        }
    }
    return true;
}

/// @brief Whether the names of what requires a package are exactly the
/// NULL-ended ones: the root first, then members and packages, sorted.
static bool required_by_is(const aember_json_t *graph, const char *id, const char *const *expected) {
    const char *names[64];
    size_t count = 0;
    if (find_by(aember_json_get(graph, "dependencies"), "resolvedID", id) != NULL) {
        names[count++] = aember_json_get_string(graph, "rootName");
    }
    size_t first_other = count;
    const aember_json_t *members = aember_json_get(graph, "members");
    const aember_json_t *packages = aember_json_get(graph, "packages");
    const char *others[64];
    size_t other_count = 0;
    for (size_t i = 0; i < aember_json_count(members) && other_count < 64; i++) {
        if (find_by(aember_json_get(aember_json_at(members, i), "dependencies"), "resolvedID", id) != NULL) {
            others[other_count++] = aember_json_get_string(aember_json_at(members, i), "name");
        }
    }
    for (size_t i = 0; aember_json_bool(aember_json_get(graph, "hasEdges"), false) && i < aember_json_count(packages) && other_count < 64; i++) {
        const aember_json_t *package = aember_json_at(packages, i);
        const aember_json_t *dependencies = aember_json_get(package, "dependencies");
        bool depends = false;
        for (size_t j = 0; j < aember_json_count(dependencies); j++) {
            depends = depends || same(aember_json_string(aember_json_at(dependencies, j)), id);
        }
        if (depends && find_by(members, "packageID", aember_json_get_string(package, "id")) == NULL) {
            others[other_count++] = aember_json_get_string(package, "name");
        }
    }
    for (size_t i = 0; i < other_count; i++) {
        bool seen = false;
        for (size_t j = 0; j < count; j++) {
            seen = seen || same(names[j], others[i]);
        }
        if (seen) {
            continue;
        }
        size_t j = count++;
        while (j > first_other && strcasecmp(names[j - 1], others[i]) > 0) {
            names[j] = names[j - 1];
            j--;
        }
        names[j] = others[i];
    }
    size_t expected_count = 0;
    while (expected[expected_count] != NULL) {
        expected_count++;
    }
    if (count != expected_count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!same(names[i], expected[i])) {
            return false;
        }
    }
    return true;
}

/// @brief Whether a rule is of a type and value.
static bool rule_is(const aember_json_t *rule, const char *type, const char *value) {
    return same(aember_json_get_string(rule, "type"), type) && same(aember_json_get_string(rule, "value"), value);
}

// MARK: - cargo metadata

/// @brief cargo metadata's root package: kinds, renames,
/// targets and path dependencies.
static void metadata_reads_the_roots_dependencies(void) {
    cargo_metadata_t metadata;
    CHECK(metadata_of("cargo-metadata-service.json", "/work/service/Cargo.toml", &metadata));
    CHECK(same(metadata.name, "service"));
    CHECK(same(metadata.root, "service 0.3.0"));
    // libc for two targets is one dependency
    CHECK(names_are(&metadata.dependencies, (const char *const[]){"serde", "tokio", "tls", "libc", "regex", "tempfile", "cc", "kit", NULL}));
    CHECK(kinds_are(&metadata.dependencies, (const char *const[]){"normal", "normal", "optional", "normal", "normal", "dev", "build", "normal", NULL}));
    if (metadata.dependencies.count == 8) {
        CHECK(same(metadata.dependencies.items[0].rule_type, "requirement") && same(metadata.dependencies.items[0].rule_value, "^1"));
        CHECK(same(metadata.dependencies.items[7].rule_type, "path") && same(metadata.dependencies.items[7].rule_value, "../kit"));
        CHECK(same(metadata.dependencies.items[7].location, "/work/kit"));
    }
    CHECK(same(cargo_crate_name(&metadata.dependencies, "tls"), "rustls"));
    cargo_metadata_free(&metadata);
}

/// @brief A real crate's metadata: a path dependency with a version
/// shows the version.
static void metadata_of_a_real_crate(void) {
    cargo_metadata_t metadata;
    CHECK(metadata_of("cargo-metadata-appy.json", "/work/appy/Cargo.toml", &metadata));
    CHECK(same(metadata.name, "appy"));
    CHECK(names_are(&metadata.dependencies, (const char *const[]){"midy", "leafy", NULL}));
    if (metadata.dependencies.count == 2) {
        // A path dependency with a version shows the version
        CHECK(same(metadata.dependencies.items[0].rule_type, "requirement") && same(metadata.dependencies.items[0].rule_value, "^0.1.0"));
        CHECK(same(metadata.dependencies.items[1].rule_type, "path") && same(metadata.dependencies.items[1].rule_value, "../leafy"));
        CHECK(same(metadata.dependencies.items[1].kind, "dev"));
    }
    cargo_metadata_free(&metadata);
}

/// @brief A virtual workspace has no dependencies of its own; its members
/// have theirs, resolved through the shared lock.
static void virtual_workspace_has_members(void) {
    cargo_metadata_t metadata;
    CHECK(metadata_of("cargo-metadata-service.json", "/work/Cargo.toml", &metadata));
    CHECK(same(metadata.name, "work"));
    CHECK(metadata.is_virtual);
    CHECK(metadata.root == NULL);
    CHECK(metadata.dependencies.count == 0);
    CHECK(metadata.member_count == 1 && same(metadata.members[0].path, "service"));
    CHECK(metadata.member_count == 1 && metadata.members[0].dependencies.count == 8);
    cargo_lock_t lock;
    lock_of("cargo-lock-service.lock", &lock);
    cargo_checkouts_t checkouts = {0};
    aember_json_t *graph = graph_of(&metadata, &lock, &checkouts);
    CHECK(same(aember_json_get_string(graph, "rootName"), "work"));
    CHECK(aember_json_bool(aember_json_get(graph, "isWorkspaceOnly"), false));
    const aember_json_t *member = find_by(aember_json_get(graph, "members"), "path", "service");
    CHECK(member != NULL);
    CHECK(same(aember_json_get_string(member, "name"), "service"));
    CHECK(same(aember_json_get_string(member, "manifest"), "/work/service/Cargo.toml"));
    CHECK(same(aember_json_get_string(member, "packageID"), "service 0.3.0"));
    const aember_json_t *dependencies = aember_json_get(member, "dependencies");
    bool all_resolved = aember_json_count(dependencies) == 8;
    for (size_t i = 0; i < aember_json_count(dependencies); i++) {
        all_resolved = all_resolved && aember_json_get_string(aember_json_at(dependencies, i), "resolvedID") != NULL;
    }
    CHECK(all_resolved);
    CHECK(rule_is(aember_json_get(find_by(aember_json_get(graph, "packages"), "id", "service 0.3.0"), "source"), "path", "service"));
    // Neither the member nor its dependencies are indirect
    CHECK(indirect_are(graph, (const char *const[]){"tokio 1.38.1", NULL}));
    const char *serde = aember_json_get_string(aember_json_at(dependencies, 0), "resolvedID");
    CHECK(serde != NULL && required_by_is(graph, serde, (const char *const[]){"service", "tokio", NULL}));
    aember_json_free(graph);
    cargo_lock_free(&lock);
    cargo_metadata_free(&metadata);
}

/// @brief The command for a change, parsed back, or NULL with the error's
/// code.
static aember_json_t *command_of(const char *change_text, const aember_json_t *graph, const aember_json_t *member, const char **code) {
    aember_json_t *change = json(change_text);
    cargo_error_t error;
    memset(&error, 0, sizeof(error));
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_t *command = NULL;
    *code = NULL;
    if (cargo_write_command(&writer, change, graph, member, &error)) {
        command = written(&writer);
    } else {
        aember_json_writer_free(&writer);
        *code = error.code;
        // The error's shape
        aember_json_writer_t error_writer;
        aember_json_writer_init(&error_writer);
        cargo_error_write(&error_writer, &error);
        aember_json_t *reply = written(&error_writer);
        CHECK(same(aember_json_get_string(reply, "error"), error.code));
        CHECK(aember_json_get_string(reply, "message") != NULL);
        if (same(error.code, "cannotMake")) {
            CHECK(same(aember_json_get_string(reply, "tool"), "Cargo"));
            CHECK(aember_json_equal(aember_json_get(reply, "change"), change));
        }
        aember_json_free(reply);
    }
    cargo_error_free(&error);
    aember_json_free(change);
    return command;
}

/// @brief Whether a change's command is one step of cargo with the
/// NULL-ended arguments.
static bool command_is(const char *change, const aember_json_t *graph, const aember_json_t *member, const char *const *arguments) {
    const char *code = NULL;
    aember_json_t *command = command_of(change, graph, member, &code);
    const aember_json_t *steps = aember_json_get(command, "steps");
    bool matches = aember_json_count(steps) == 1 && same(aember_json_get_string(aember_json_at(steps, 0), "executable"), "cargo") && strings_are(aember_json_get(aember_json_at(steps, 0), "arguments"), arguments) && aember_json_type(aember_json_get(command, "manifestText")) == AEMBER_JSON_NULL;
    aember_json_free(command);
    return matches;
}

/// @brief The error code a change's command fails with, or NULL.
static const char *command_error(const char *change, const aember_json_t *graph, const aember_json_t *member) {
    const char *code = NULL;
    aember_json_t *command = command_of(change, graph, member, &code);
    aember_json_free(command);
    return code;
}

/// @brief A member's add, remove and rule change take --package;
/// updating is the workspace's.
static void members_change_with_package(void) {
    cargo_metadata_t metadata;
    CHECK(metadata_of("cargo-metadata-service.json", "/work/Cargo.toml", &metadata));
    cargo_lock_t lock;
    lock_of("cargo-lock-service.lock", &lock);
    cargo_checkouts_t checkouts = {0};
    aember_json_t *graph = graph_of(&metadata, &lock, &checkouts);
    const aember_json_t *member = find_by(aember_json_get(graph, "members"), "path", "service");
    CHECK(command_is("{\"type\": \"add\", \"spec\": {\"name\": \"anyhow\", \"rule\": {\"type\": \"requirement\", \"value\": \"^1\"}}, \"kind\": \"normal\"}", graph, member, (const char *const[]){"add", "anyhow@^1", "--package", "service", NULL}));
    CHECK(command_is("{\"type\": \"remove\", \"name\": \"tempfile\", \"kind\": \"dev\"}", graph, member, (const char *const[]){"remove", "tempfile", "--dev", "--package", "service", NULL}));
    CHECK(command_is("{\"type\": \"changeRule\", \"name\": \"tls\", \"kind\": \"optional\", \"rule\": {\"type\": \"requirement\", \"value\": \"^0.23\"}}", graph, member, (const char *const[]){"add", "rustls@^0.23", "--rename", "tls", "--package", "service", NULL}));
    // The lock is shared: updating is the workspace's
    CHECK(command_is("{\"type\": \"update\", \"names\": []}", graph, member, (const char *const[]){"update", NULL}));
    // The virtual root itself can't add
    CHECK(same(command_error("{\"type\": \"add\", \"spec\": {\"name\": \"anyhow\", \"rule\": null}, \"kind\": \"normal\"}", graph, NULL), "cannotMake"));
    CHECK(cargo_capabilities(graph, NULL) == (CARGO_CAN_UPDATE | CARGO_CAN_RESOLVE));
    CHECK(cargo_capabilities(graph, "service") == CARGO_CAN_ALL);
    CHECK(cargo_capabilities(graph, "nowhere") == 0);
    CHECK(cargo_capabilities(NULL, NULL) == CARGO_CAN_RESOLVE);
    aember_json_free(graph);
    cargo_lock_free(&lock);
    cargo_metadata_free(&metadata);
}

/// @brief Workspace members, each with its own
/// dependencies.
static void workspace_members_have_their_own_dependencies(void) {
    const char *text = "{\"packages\": ["
        "{\"name\": \"a\", \"version\": \"0.1.0\", \"manifest_path\": \"/w/a/Cargo.toml\", \"dependencies\": ["
        "{\"name\": \"serde\", \"req\": \"^1\", \"kind\": null, \"rename\": null, \"optional\": false, \"source\": \"registry+x\"}]},"
        "{\"name\": \"b\", \"version\": \"0.2.0\", \"manifest_path\": \"/w/b/Cargo.toml\", \"dependencies\": ["
        "{\"name\": \"serde\", \"req\": \"^1\", \"kind\": null, \"rename\": null, \"optional\": false, \"source\": \"registry+x\"},"
        "{\"name\": \"a\", \"req\": \"*\", \"kind\": null, \"rename\": null, \"optional\": false, \"source\": null, \"path\": \"/w/a\"}]}"
        "]}";
    cargo_metadata_t metadata;
    cargo_error_t error;
    memset(&error, 0, sizeof(error));
    CHECK(cargo_parse_metadata(text, strlen(text), "/w/Cargo.toml", NULL, &metadata, &error));
    CHECK(metadata.root == NULL);
    CHECK(metadata.member_count == 2);
    if (metadata.member_count == 2) {
        CHECK(same(metadata.members[0].path, "a") && same(metadata.members[1].path, "b"));
        CHECK(same(metadata.members[0].version, "0.1.0") && same(metadata.members[1].version, "0.2.0"));
        const cargo_member_t *b = &metadata.members[1];
        CHECK(names_are(&b->dependencies, (const char *const[]){"serde", "a", NULL}));
        CHECK(b->dependencies.count == 2 && same(b->dependencies.items[1].rule_type, "path") && same(b->dependencies.items[1].rule_value, "../a"));
    }
    cargo_checkouts_t checkouts = {0};
    aember_json_t *graph = graph_of(&metadata, NULL, &checkouts);
    CHECK(!aember_json_bool(aember_json_get(graph, "isResolved"), true));
    CHECK(fields_are(aember_json_get(graph, "members"), "name", (const char *const[]){"a", "b", NULL}));
    aember_json_free(graph);
    cargo_metadata_free(&metadata);

    // Something that isn't cargo metadata's
    CHECK(!cargo_parse_metadata("{\"errors\": []}", 14, "/w/Cargo.toml", NULL, &metadata, &error));
    CHECK(same(error.code, "unreadable"));
    cargo_error_free(&error);
}

// MARK: - Cargo.lock

/// @brief Cargo.lock's packages, with dependencies by name, with a
/// version and inline.
static void lock_reads_packages(void) {
    cargo_lock_t lock;
    lock_of("cargo-lock-service.lock", &lock);
    CHECK(lock.count == 10);
    const cargo_lock_package_t *service = lock_package(&lock, "service 0.3.0");
    CHECK(service != NULL && service->source == NULL);
    CHECK(service != NULL && aember_strings_contains(&service->dependencies, "tokio 1.43.0"));
    const cargo_lock_package_t *tokio = lock_package(&lock, "tokio 1.43.0");
    // Written inline
    CHECK(tokio != NULL && list_is(&tokio->dependencies, (const char *const[]){"libc", "serde", NULL}));
    const cargo_lock_package_t *regex = lock_package(&lock, "regex 1.11.1");
    CHECK(regex != NULL && regex->source != NULL && strncmp(regex->source, "git+", 4) == 0);
    cargo_lock_free(&lock);

    cargo_lock_t real;
    lock_of("cargo-lock-appy.lock", &real);
    CHECK(real.count == 3);
    if (real.count == 3) {
        CHECK(same(real.items[0].name, "appy") && same(real.items[1].name, "leafy") && same(real.items[2].name, "midy"));
        CHECK(list_is(&real.items[0].dependencies, (const char *const[]){"leafy", "midy", NULL}));
    }
    cargo_lock_free(&real);
}

// MARK: - The Graph

/// @brief The graph with two versions of one crate, git
/// revisions and registry sources.
static void graph_resolves_versions_and_sources(void) {
    cargo_metadata_t metadata;
    CHECK(metadata_of("cargo-metadata-service.json", "/work/service/Cargo.toml", &metadata));
    cargo_lock_t lock;
    lock_of("cargo-lock-service.lock", &lock);
    cargo_checkouts_t checkouts = {0};
    cargo_folder_t *registry = cargo_checkouts_add(&checkouts.registry, &checkouts.registry_count, "/home/.cargo/registry/src/index.crates.io-1949cf8c6b5b557f");
    aember_strings_add(&registry->names, "serde-1.0.217");
    cargo_folder_t *git = cargo_checkouts_add(&checkouts.git, &checkouts.git_count, "/home/.cargo/git/checkouts/regex-0123456789abcdef");
    aember_strings_add(&git->names, "1a069b9");
    aember_json_t *graph = graph_of(&metadata, &lock, &checkouts);
    CHECK(same(aember_json_get_string(graph, "rootName"), "service"));
    CHECK(find_by(aember_json_get(graph, "packages"), "id", "service 0.3.0") == NULL);
    CHECK(fields_are(aember_json_get(graph, "dependencies"), "resolvedID", (const char *const[]){"serde 1.0.217", "tokio 1.43.0", "rustls 0.23.20", "libc 0.2.169", "regex 1.11.1", "tempfile 3.15.0", "cc 1.2.10", "kit 0.1.0", NULL}));
    CHECK(indirect_are(graph, (const char *const[]){"tokio 1.38.1", NULL}));
    CHECK(required_by_is(graph, "tokio 1.38.1", (const char *const[]){"tempfile", NULL}));
    CHECK(required_by_is(graph, "libc 0.2.169", (const char *const[]){"service", "kit", "tokio", NULL}));

    const aember_json_t *packages = aember_json_get(graph, "packages");
    const aember_json_t *serde = find_by(packages, "id", "serde 1.0.217");
    CHECK(rule_is(aember_json_get(serde, "source"), "registry", "https://github.com/rust-lang/crates.io-index"));
    CHECK(same(last_path_component(aember_json_get_string(serde, "checkout")), "serde-1.0.217"));
    const aember_json_t *regex = find_by(packages, "id", "regex 1.11.1");
    CHECK(rule_is(aember_json_get(regex, "source"), "git", "https://github.com/rust-lang/regex"));
    CHECK(same(aember_json_get_string(regex, "revision"), "1a069b9232c607b34c4937122361aa075ef573fa"));
    CHECK(same(last_path_component(aember_json_get_string(regex, "checkout")), "1a069b9"));
    CHECK(same(aember_json_get_string(regex, "checkout"), "/home/.cargo/git/checkouts/regex-0123456789abcdef/1a069b9"));
    const aember_json_t *kit = find_by(packages, "id", "kit 0.1.0");
    CHECK(rule_is(aember_json_get(kit, "source"), "path", "/work/kit"));
    CHECK(same(aember_json_get_string(kit, "checkout"), "/work/kit"));
    CHECK(aember_json_get(find_by(packages, "id", "tokio 1.43.0"), "checkout") == NULL);
    CHECK(strings_are(aember_json_get(find_by(packages, "id", "tempfile 3.15.0"), "dependencies"), (const char *const[]){"tokio 1.38.1", NULL}));
    aember_json_free(graph);
    cargo_checkouts_free(&checkouts);
    cargo_lock_free(&lock);
    cargo_metadata_free(&metadata);
}

/// @brief Without Cargo.lock the graph isn't resolved.
static void graph_without_a_lockfile(void) {
    cargo_metadata_t metadata;
    CHECK(metadata_of("cargo-metadata-service.json", "/work/service/Cargo.toml", &metadata));
    cargo_checkouts_t checkouts = {0};
    aember_json_t *graph = graph_of(&metadata, NULL, &checkouts);
    CHECK(!aember_json_bool(aember_json_get(graph, "isResolved"), true));
    CHECK(aember_json_type(aember_json_get(graph, "packages")) == AEMBER_JSON_ARRAY && aember_json_count(aember_json_get(graph, "packages")) == 0);
    CHECK(aember_json_count(aember_json_get(graph, "dependencies")) == 8);
    aember_json_free(graph);
    cargo_metadata_free(&metadata);
}

/// @brief A git source's repository and revision.
static void git_sources(void) {
    char *revision = NULL;
    char *url = cargo_git_source("git+https://github.com/a/b?branch=main#0123abc", &revision);
    CHECK(same(url, "https://github.com/a/b"));
    CHECK(same(revision, "0123abc"));
    free(url);
    free(revision);
    url = cargo_git_source("git+https://github.com/a/b", &revision);
    CHECK(revision == NULL);
    free(url);
}

/// @brief Path dependencies shown relative to the manifest's folder.
static void display_paths(void) {
    char *path = cargo_display_path("/work/kit", "/work/service");
    CHECK(same(path, "../kit"));
    free(path);
    path = cargo_display_path("/work/service/sub", "/work/service");
    CHECK(same(path, "sub"));
    free(path);
    path = cargo_display_path("/work/service", "/work/service");
    CHECK(same(path, "."));
    free(path);
    // Only the root in common: absolute reads better
    path = cargo_display_path("/opt/kit", "/work/service");
    CHECK(same(path, "/opt/kit"));
    free(path);
}

// MARK: - The Declaration

static const char toml[] =
    "[package]\n"
    "name = \"service\"\n"
    "\n"
    "[dependencies]\n"
    "serde = { version = \"1\", features = [\"derive\"] }\n"
    "tokio.version = \"1.40\"\n"
    "\"tls\" = { package = \"rustls\", version = \"0.23\", optional = true }\n"
    "\n"
    "[target.'cfg(unix)'.dependencies]\n"
    "libc = \"0.2\"\n"
    "\n"
    "[dev-dependencies]\n"
    "tempfile = \"3\"\n"
    "\n"
    "[build-dependencies.cc]\n"
    "version = \"1.0\"";

/// @brief A dependency found in Cargo.toml by key, quoted key,
/// dotted key and table header.
static void declaration_in_cargo_toml(void) {
    CHECK(cargo_declaration_line("serde", "normal", toml) == 5);
    CHECK(cargo_declaration_line("tokio", "normal", toml) == 6);
    CHECK(cargo_declaration_line("tls", "optional", toml) == 7);
    CHECK(cargo_declaration_line("libc", "normal", toml) == 10);
    CHECK(cargo_declaration_line("tempfile", "dev", toml) == 13);
    CHECK(cargo_declaration_line("cc", "build", toml) == 15);
    CHECK(cargo_declaration_line("tempfile", "normal", toml) == 0);
    CHECK(cargo_declaration_line("missing", "normal", toml) == 0);
}

// MARK: - Commands

static const char cargo_graph[] = "{\"rootName\": \"app\", \"dependencies\": ["
    "{\"name\": \"serde\", \"rule\": {\"type\": \"requirement\", \"value\": \"1.0\"}, \"kind\": \"normal\", \"resolvedID\": \"serde 1.0.200\"},"
    "{\"name\": \"json\", \"rule\": {\"type\": \"requirement\", \"value\": \"1\"}, \"kind\": \"normal\", \"resolvedID\": \"serde_json 1.0.100\"},"
    "{\"name\": \"tempfile\", \"rule\": {\"type\": \"requirement\", \"value\": \"3\"}, \"kind\": \"dev\"},"
    "{\"name\": \"local\", \"rule\": {\"type\": \"path\", \"value\": \"../local\"}, \"kind\": \"normal\", \"location\": \"/work/local\"}],"
    "\"packages\": [{\"id\": \"serde 1.0.200\", \"name\": \"serde\", \"version\": \"1.0.200\"}, {\"id\": \"serde_json 1.0.100\", \"name\": \"serde_json\", \"version\": \"1.0.100\"}],"
    "\"isResolved\": true, \"hasEdges\": true, \"isWorkspaceOnly\": false, \"members\": []}";

/// @brief cargo add with requirements, paths and git, and values refused.
static void cargo_adds(void) {
    aember_json_t *graph = json(cargo_graph);
    CHECK(command_is("{\"type\": \"add\", \"spec\": {\"name\": \"rand\"}, \"kind\": \"normal\"}", graph, NULL, (const char *const[]){"add", "rand", NULL}));
    CHECK(command_is("{\"type\": \"add\", \"spec\": {\"name\": \"rand\", \"rule\": {\"type\": \"requirement\", \"value\": \"0.8\"}}, \"kind\": \"normal\"}", graph, NULL, (const char *const[]){"add", "rand@0.8", NULL}));
    CHECK(command_is("{\"type\": \"add\", \"spec\": {\"name\": \"rand\", \"rule\": {\"type\": \"exact\", \"value\": \"0.8.5\"}}, \"kind\": \"dev\"}", graph, NULL, (const char *const[]){"add", "rand@=0.8.5", "--dev", NULL}));
    CHECK(command_is("{\"type\": \"add\", \"spec\": {\"name\": \"cc\", \"rule\": {\"type\": \"upToNextMajor\", \"value\": \"1.0\"}}, \"kind\": \"build\"}", graph, NULL, (const char *const[]){"add", "cc@^1.0", "--build", NULL}));
    CHECK(command_is("{\"type\": \"add\", \"spec\": {\"name\": \"log\"}, \"kind\": \"optional\"}", graph, NULL, (const char *const[]){"add", "log", "--optional", NULL}));
    CHECK(command_is("{\"type\": \"add\", \"spec\": {\"name\": \"tools\", \"rule\": {\"type\": \"path\", \"value\": \"../tools\"}}, \"kind\": \"normal\"}", graph, NULL, (const char *const[]){"add", "--path", "../tools", NULL}));
    CHECK(command_is("{\"type\": \"add\", \"spec\": {\"name\": \"https://x/y.git\", \"rule\": {\"type\": \"branch\", \"value\": \"main\"}}, \"kind\": \"normal\"}", graph, NULL, (const char *const[]){"add", "--git", "https://x/y.git", "--branch", "main", NULL}));
    CHECK(command_is("{\"type\": \"add\", \"spec\": {\"name\": \"https://x/y.git\", \"rule\": {\"type\": \"revision\", \"value\": \"abc\"}}, \"kind\": \"normal\"}", graph, NULL, (const char *const[]){"add", "--git", "https://x/y.git", "--rev", "abc", NULL}));
    CHECK(same(command_error("{\"type\": \"add\", \"spec\": {\"name\": \"rand\", \"rule\": {\"type\": \"range\", \"value\": \"1\", \"upper\": \"2\"}}, \"kind\": \"normal\"}", graph, NULL), "cannotMake"));
    // Values that would read as options
    CHECK(same(command_error("{\"type\": \"add\", \"spec\": {\"name\": \"--rand\"}, \"kind\": \"normal\"}", graph, NULL), "invalidArgument"));
    CHECK(same(command_error("{\"type\": \"add\", \"spec\": {\"name\": \"rand\", \"rule\": {\"type\": \"requirement\", \"value\": \"1\\n2\"}}, \"kind\": \"normal\"}", graph, NULL), "invalidArgument"));
    CHECK(same(command_error("{\"type\": \"remove\", \"name\": \"\", \"kind\": \"normal\"}", graph, NULL), "invalidArgument"));
    aember_json_free(graph);
}

/// @brief cargo remove, update by crate, and fetch.
static void cargo_removes_updates_and_fetches(void) {
    aember_json_t *graph = json(cargo_graph);
    CHECK(command_is("{\"type\": \"remove\", \"name\": \"serde\", \"kind\": \"normal\"}", graph, NULL, (const char *const[]){"remove", "serde", NULL}));
    CHECK(command_is("{\"type\": \"remove\", \"name\": \"tempfile\", \"kind\": \"dev\"}", graph, NULL, (const char *const[]){"remove", "tempfile", "--dev", NULL}));
    // Updated by crate, not by the renamed key
    CHECK(command_is("{\"type\": \"update\", \"names\": [\"json\", \"serde\"]}", graph, NULL, (const char *const[]){"update", "serde_json", "serde", NULL}));
    CHECK(command_is("{\"type\": \"update\", \"names\": []}", graph, NULL, (const char *const[]){"update", NULL}));
    CHECK(command_is("{\"type\": \"resolve\"}", graph, NULL, (const char *const[]){"fetch", NULL}));
    aember_json_free(graph);
}

/// @brief A rule change, a renamed dependency's, and a path one
/// refused.
static void cargo_changes_rules(void) {
    aember_json_t *graph = json(cargo_graph);
    CHECK(command_is("{\"type\": \"changeRule\", \"name\": \"serde\", \"kind\": \"normal\", \"rule\": {\"type\": \"requirement\", \"value\": \"1.0.210\"}}", graph, NULL, (const char *const[]){"add", "serde@1.0.210", NULL}));
    CHECK(command_is("{\"type\": \"changeRule\", \"name\": \"json\", \"kind\": \"normal\", \"rule\": {\"type\": \"requirement\", \"value\": \"1.0.120\"}}", graph, NULL, (const char *const[]){"add", "serde_json@1.0.120", "--rename", "json", NULL}));
    CHECK(command_is("{\"type\": \"changeRule\", \"name\": \"tempfile\", \"kind\": \"dev\", \"rule\": {\"type\": \"requirement\", \"value\": \"3.10\"}}", graph, NULL, (const char *const[]){"add", "tempfile@3.10", "--dev", NULL}));
    CHECK(same(command_error("{\"type\": \"changeRule\", \"name\": \"local\", \"kind\": \"normal\", \"rule\": {\"type\": \"requirement\", \"value\": \"1\"}}", graph, NULL), "cannotMake"));
    aember_json_free(graph);
}

/// @brief A virtual workspace's root only
/// updates and resolves.
static void cargo_virtual_workspace_only_updates_and_resolves(void) {
    aember_json_t *graph = json(cargo_graph);
    // The same graph, but a virtual workspace's
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    for (size_t i = 0; i < aember_json_count(graph); i++) {
        const char *key = aember_json_key_at(graph, i);
        aember_json_key(&writer, key);
        if (same(key, "isWorkspaceOnly")) {
            aember_json_bool_value(&writer, true);
        } else {
            aember_json_value(&writer, aember_json_at(graph, i));
        }
    }
    aember_json_end_object(&writer);
    aember_json_t *virtual_graph = written(&writer);
    CHECK(cargo_capabilities(virtual_graph, NULL) == (CARGO_CAN_UPDATE | CARGO_CAN_RESOLVE));
    CHECK(same(command_error("{\"type\": \"remove\", \"name\": \"serde\", \"kind\": \"normal\"}", virtual_graph, NULL), "cannotMake"));
    CHECK(command_is("{\"type\": \"update\", \"names\": []}", virtual_graph, NULL, (const char *const[]){"update", NULL}));
    aember_json_free(virtual_graph);
    aember_json_free(graph);
}

// MARK: - Checks

static const char checks_graph[] = "{\"rootName\": \"c4\", \"dependencies\": ["
    "{\"name\": \"anyhow\", \"rule\": {\"type\": \"requirement\", \"value\": \"=1.0.80\"}, \"kind\": \"normal\", \"resolvedID\": \"anyhow 1.0.80\"},"
    "{\"name\": \"rand\", \"rule\": {\"type\": \"requirement\", \"value\": \"0.7\"}, \"kind\": \"normal\", \"resolvedID\": \"rand 0.7.0\"}],"
    "\"packages\": [{\"id\": \"anyhow 1.0.80\", \"name\": \"anyhow\", \"version\": \"1.0.80\"}, {\"id\": \"rand 0.7.0\", \"name\": \"rand\", \"version\": \"0.7.0\"}, {\"id\": \"time 0.1.45\", \"name\": \"time\", \"version\": \"0.1.45\"}],"
    "\"isResolved\": true, \"hasEdges\": true, \"isWorkspaceOnly\": false, \"members\": []}";

/// @brief The updates a dry run's text gives, parsed back.
static aember_json_t *dry_run_of(const char *text, const aember_json_t *graph) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    cargo_write_dry_run(&writer, text, graph);
    aember_json_end_array(&writer);
    return written(&writer);
}

/// @brief The dry run's updates and cargo audit's advisories.
static void cargo_dry_run_and_audit(void) {
    aember_json_t *graph = json(checks_graph);
    char *text = read_fixture("cargo-update-dry-run.txt", NULL);
    aember_json_t *updates = dry_run_of(text, graph);
    free(text);
    CHECK(aember_json_count(updates) == 2);
    const aember_json_t *anyhow = aember_json_at(updates, 0);
    CHECK(same(aember_json_get_string(anyhow, "packageID"), "anyhow 1.0.80") && same(aember_json_get_string(anyhow, "current"), "1.0.80") && aember_json_get(anyhow, "compatible") == NULL && same(aember_json_get_string(anyhow, "latest"), "1.0.104"));
    const aember_json_t *rand = aember_json_at(updates, 1);
    CHECK(same(aember_json_get_string(rand, "packageID"), "rand 0.7.0") && same(aember_json_get_string(rand, "current"), "0.7.0") && same(aember_json_get_string(rand, "compatible"), "0.7.3") && same(aember_json_get_string(rand, "latest"), "0.10.4"));
    aember_json_free(updates);
    // An update without "available" is the newest there is
    updates = dry_run_of("    Updating rand v0.7.0 -> v0.7.3\n", graph);
    CHECK(same(aember_json_get_string(aember_json_at(updates, 0), "latest"), "0.7.3"));
    CHECK(same(aember_json_get_string(aember_json_at(updates, 0), "compatible"), "0.7.3"));
    aember_json_free(updates);
    // Packages the graph doesn't have, and other lines, are left out
    updates = dry_run_of("    Updating crates.io index\n    Updating gone v1.0.0 -> v1.0.1\n", graph);
    CHECK(aember_json_count(updates) == 0);
    aember_json_free(updates);

    aember_json_t *report = fixture_json("cargo-audit.json");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    cargo_write_audit(&writer, report, graph);
    aember_json_end_array(&writer);
    aember_json_t *advisories = written(&writer);
    CHECK(aember_json_count(advisories) == 1);
    const aember_json_t *advisory = aember_json_at(advisories, 0);
    CHECK(same(aember_json_get_string(advisory, "packageID"), "time 0.1.45"));
    CHECK(same(aember_json_get_string(advisory, "identifier"), "RUSTSEC-2020-0071"));
    CHECK(same(aember_json_get_string(advisory, "url"), "https://github.com/time-rs/time/issues/293"));
    CHECK(same(aember_json_get_string(advisory, "title"), "Potential segfault in the time crate"));
    CHECK(same(aember_json_get_string(advisory, "version"), "0.1.45"));
    aember_json_free(advisories);
    aember_json_free(report);

    // Without a URL, RustSec's page for the advisory
    report = json("{\"vulnerabilities\": {\"list\": [{\"advisory\": {\"id\": \"RUSTSEC-1\"}, \"package\": {\"name\": \"rand\"}}]}}");
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    cargo_write_audit(&writer, report, graph);
    aember_json_end_array(&writer);
    advisories = written(&writer);
    CHECK(same(aember_json_get_string(aember_json_at(advisories, 0), "url"), "https://rustsec.org/advisories/RUSTSEC-1"));
    CHECK(same(aember_json_get_string(aember_json_at(advisories, 0), "title"), "RUSTSEC-1"));
    aember_json_free(advisories);
    aember_json_free(report);
    aember_json_free(graph);

    char *problem = cargo_tool_problem("cargo update", "\n  \nerror: failed to get `rand` as a dependency\nmore\n");
    CHECK(same(problem, "error: failed to get `rand` as a dependency"));
    free(problem);
    problem = cargo_tool_problem("cargo update", "");
    CHECK(same(problem, "cargo update failed"));
    free(problem);
}

// MARK: - crates.io

/// @brief crates.io's search answer read into results.
static void crates_search_parses(void) {
    aember_json_t *answer = fixture_json("crates-search.json");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    CHECK(cratesio_write_search(&writer, answer));
    aember_json_t *reply = written(&writer);
    const aember_json_t *results = aember_json_get(reply, "results");
    CHECK(fields_are(results, "name", (const char *const[]){"serde", "serde-saphyr", "clickhouse", NULL}));
    CHECK(same(aember_json_get_string(aember_json_at(results, 0), "location"), "serde"));
    CHECK(same(aember_json_get_string(aember_json_at(results, 0), "summary"), "A generic serialization/deserialization framework"));
    // The newest stable version, not the release candidate
    CHECK(same(aember_json_get_string(aember_json_at(results, 1), "latestVersion"), "2.2.0"));
    CHECK(aember_json_type(aember_json_get(reply, "listDate")) == AEMBER_JSON_NULL);
    aember_json_free(reply);
    aember_json_free(answer);

    answer = json("{\"errors\": []}");
    aember_json_writer_init(&writer);
    CHECK(!cratesio_write_search(&writer, answer));
    aember_json_writer_free(&writer);
    aember_json_free(answer);
}

/// @brief A crate's versions, newest first, without yanked
/// ones.
static void crate_versions_leave_out_yanked(void) {
    aember_json_t *answer = fixture_json("crates-versions.json");
    aember_strings_t versions;
    aember_strings_init(&versions);
    CHECK(cratesio_versions(answer, &versions));
    CHECK(versions.count == 12 && same(versions.items[0], "1.0.19"));
    aember_strings_free(&versions);
    aember_json_free(answer);

    answer = json("{\"versions\": [{\"num\": \"0.9.0\", \"yanked\": false}, {\"num\": \"1.0.0\", \"yanked\": true}, {\"num\": \"0.10.0\", \"yanked\": false}]}");
    CHECK(cratesio_versions(answer, &versions));
    CHECK(list_is(&versions, (const char *const[]){"0.10.0", "0.9.0", NULL}));
    aember_strings_free(&versions);
    aember_json_free(answer);

    answer = json("{\"errors\": []}");
    CHECK(!cratesio_versions(answer, &versions));
    aember_strings_free(&versions);
    aember_json_free(answer);
}

/// @brief Versions ordered as package managers order
/// them, and URL encoding.
static void versions_order_as_package_managers_do(void) {
    CHECK(package_version_is_older("1.2.3", "1.10.0"));
    CHECK(package_version_is_older("1.0.0-beta", "1.0.0"));
    CHECK(!package_version_is_older("1.0.0", "1.0.0-beta"));
    CHECK(package_version_is_older("1.0.0-alpha.2", "1.0.0-alpha.10"));
    CHECK(package_version_is_older("1.0.0-2", "1.0.0-alpha"));
    CHECK(package_version_is_older("1.0.0-alpha", "1.0.0-alpha.1"));
    CHECK(package_version_is_older("v1.2", "1.2.1"));
    CHECK(!package_version_is_older("1.2.0", "1.2"));
    CHECK(package_version_is_older("main", "0.0.1"));
    CHECK(!package_version_is_older("0.0.1", "main"));
    aember_strings_t versions;
    aember_strings_init(&versions);
    const char *const given[] = {"1.0.0", "2.0.0-rc.1", "1.0.0", "0.9.9", "2.0.0", "10.0.0", NULL};
    for (size_t i = 0; given[i] != NULL; i++) {
        aember_strings_add(&versions, given[i]);
    }
    package_versions_newest_first(&versions);
    CHECK(list_is(&versions, (const char *const[]){"10.0.0", "2.0.0", "2.0.0-rc.1", "1.0.0", "0.9.9", NULL}));
    aember_strings_free(&versions);

    char *component = cratesio_url_component("serde json/ü");
    CHECK(same(component, "serde%20json%2F%C3%BC"));
    free(component);
}

/// @brief Runs the tests; the first argument is the Fixtures folder.
int main(int argc, char **argv) {
    use_arguments(argc, argv);
    metadata_reads_the_roots_dependencies();
    metadata_of_a_real_crate();
    virtual_workspace_has_members();
    members_change_with_package();
    workspace_members_have_their_own_dependencies();
    lock_reads_packages();
    graph_resolves_versions_and_sources();
    graph_without_a_lockfile();
    git_sources();
    display_paths();
    declaration_in_cargo_toml();
    cargo_adds();
    cargo_removes_updates_and_fetches();
    cargo_changes_rules();
    cargo_virtual_workspace_only_updates_and_resolves();
    cargo_dry_run_and_audit();
    crates_search_parses();
    crate_versions_leave_out_yanked();
    versions_order_as_package_managers_do();
    return finish("cargo_backend_test");
}
