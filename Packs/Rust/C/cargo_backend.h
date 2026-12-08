/**
    @file cargo_backend.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief What Cargo's package backend reads and makes, apart from the
    host.
    @details
    The parts of ../Sources/CargoBackend.swift, CargoChecks.swift and
    CratesIOSearch.swift that only read text and JSON and write JSON:
    `cargo metadata`'s packages, Cargo.lock, the graph they make with the
    folders Cargo keeps sources in, the line declaring a dependency in
    Cargo.toml, the command for each change, `cargo update --dry-run`'s
    and `cargo audit`'s reports, and crates.io's answers. rust_pack.c runs
    the tools and reads the files through the host and hands their output
    here; the tests feed these saved output.
*/

#ifndef CARGO_BACKEND_H
#define CARGO_BACKEND_H

#include "aember_json.h"
#include "aember_util.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// MARK: - Errors

/// @brief An error to reply: the ABI's code, its message, and what goes
/// with it.
typedef struct cargo_error {
    /// The code ("invalidArgument", "cannotMake", "unreadable"); NULL for
    /// none
    const char *code;
    /// For the user, English; the error's allocation
    char *message;
    /// A key that goes with the code ("value", "command", "tool"), or NULL
    const char *extra_key;
    /// Its value; the error's allocation
    char *extra_value;
    /// For cannotMake: the change, borrowed from the input
    const aember_json_t *change;
} cargo_error_t;

/// @brief Frees what an error holds, leaving it empty.
void cargo_error_free(cargo_error_t *error);

/// @brief Writes an error as the ABI's error object.
/// @param writer The writer
/// @param error The error
void cargo_error_write(aember_json_writer_t *writer, const cargo_error_t *error);

/// @brief Sets an error.
/// @param error The error, freed first
/// @param code Its code
/// @param message Its message, copied; NULL for "Out of memory."
/// @param extra_key A key that goes with it, or NULL
/// @param extra_value Its value, copied
void cargo_error_set(cargo_error_t *error, const char *code, const char *message, const char *extra_key, const char *extra_value);

// MARK: - cargo metadata

/// @brief One direct dependency, as cargo metadata gives it.
typedef struct cargo_dependency {
    /// Its key in Cargo.toml (the rename, if any)
    char *name;
    /// The crate's name
    char *crate;
    /// "normal", "dev", "build" or "optional"
    const char *kind;
    /// "requirement" or "path"
    const char *rule_type;
    /// The requirement, or the path as the navigator shows it
    char *rule_value;
    /// A path dependency's folder, else its source; NULL for none
    char *location;
} cargo_dependency_t;

/// @brief A package's direct dependencies, in manifest order.
typedef struct cargo_dependencies {
    cargo_dependency_t *items;
    size_t count;
    size_t capacity;
    bool failed;
} cargo_dependencies_t;

/// @brief The crate a dependency's key names: the last read for it.
/// @param dependencies The dependencies
/// @param name The key
/// @return The crate, or NULL when no dependency has the key
const char *cargo_crate_name(const cargo_dependencies_t *dependencies, const char *name);

/// @brief One workspace member.
typedef struct cargo_member {
    /// The crate's name
    char *name;
    /// Its version
    char *version;
    /// Its folder, relative to the root's
    char *path;
    /// Its Cargo.toml
    char *manifest;
    /// Its dependencies
    cargo_dependencies_t dependencies;
} cargo_member_t;

/// @brief The root package and the workspace's members, as cargo
/// metadata --no-deps says.
typedef struct cargo_metadata {
    /// The root package's name, or a virtual workspace's folder's
    char *name;
    /// The root package as Cargo.lock names it ("name version"); NULL for
    /// a virtual workspace
    char *root;
    /// The root's dependencies
    cargo_dependencies_t dependencies;
    /// Whether the manifest has no package of its own
    bool is_virtual;
    /// The workspace's other packages, sorted by path
    cargo_member_t *members;
    size_t member_count;
} cargo_metadata_t;

/// @brief Reads cargo metadata's JSON for the package at a manifest.
/// @param json The JSON
/// @param length Its length
/// @param manifest The Cargo.toml, as given
/// @param real_manifest Its real path, links resolved, or NULL for the
/// manifest
/// @param metadata Set to the root package and the members
/// @param error Set to "unreadable" when it isn't cargo metadata's
/// @return true when read
bool cargo_parse_metadata(const char *json, size_t length, const char *manifest, const char *real_manifest, cargo_metadata_t *metadata, cargo_error_t *error);

/// @brief Frees what metadata holds.
void cargo_metadata_free(cargo_metadata_t *metadata);

/// @brief A path as the navigator shows it beside a dependency: relative
/// to a folder when below or beside it (../kit), else absolute.
/// @param path The path
/// @param folder The folder
/// @return The path, or NULL out of memory
char *cargo_display_path(const char *path, const char *folder);

// MARK: - Cargo.lock

/// @brief One [[package]] in Cargo.lock.
typedef struct cargo_lock_package {
    char *name;
    char *version;
    /// NULL for a package of the workspace's
    char *source;
    /// As written: "name", "name version" or "name version (source)"
    aember_strings_t dependencies;
    /// "name version", unique in a lockfile
    char *id;
} cargo_lock_package_t;

/// @brief Cargo.lock's packages, in order.
typedef struct cargo_lock {
    cargo_lock_package_t *items;
    size_t count;
} cargo_lock_t;

/// @brief Reads Cargo.lock's packages.
/// @param text The file
/// @param lock Set to its packages
/// @return false out of memory
bool cargo_parse_lock(const char *text, cargo_lock_t *lock);

/// @brief Frees what a lock holds.
void cargo_lock_free(cargo_lock_t *lock);

// MARK: - Checkouts

/// @brief A folder Cargo keeps sources in, and the folders in it.
typedef struct cargo_folder {
    char *path;
    aember_strings_t names;
} cargo_folder_t;

/// @brief The folders Cargo keeps crates' sources in, as listed.
typedef struct cargo_checkouts {
    /// Each registry's source folder (registry/src/<index>) with the
    /// names of the crates' folders in it ("serde-1.0.200")
    cargo_folder_t *registry;
    size_t registry_count;
    /// Each repository's checkout folder (git/checkouts/<name>-<hash>)
    /// with the names of the revisions' folders in it
    cargo_folder_t *git;
    size_t git_count;
} cargo_checkouts_t;

/// @brief Adds a folder to a list of them.
/// @param folders The list
/// @param count Its count
/// @param path The folder's path, copied
/// @return The folder added, or NULL out of memory
cargo_folder_t *cargo_checkouts_add(cargo_folder_t **folders, size_t *count, const char *path);

/// @brief Frees what checkouts hold.
void cargo_checkouts_free(cargo_checkouts_t *checkouts);

// MARK: - The Graph

/// @brief Writes the graph: the root's dependencies and Cargo.lock put
/// together.
/// @param writer The writer
/// @param metadata The root package and members
/// @param lock Cargo.lock's packages, or NULL without the file
/// @param checkouts Cargo's source folders, for finding sources
void cargo_write_graph(aember_json_writer_t *writer, const cargo_metadata_t *metadata, const cargo_lock_t *lock, const cargo_checkouts_t *checkouts);

/// @brief A git source's repository and revision.
/// @param source "git+https://host/repo?branch=main#0123abc"
/// @param revision Set to the revision, or NULL without one; the
/// caller's to free
/// @return The URL without query and revision, the caller's to free
char *cargo_git_source(const char *source, char **revision);

// MARK: - The Declaration

/// @brief The line declaring a dependency in Cargo.toml.
/// @param name The dependency's key
/// @param kind Its kind
/// @param manifest Cargo.toml's text
/// @return The 1-based line, or 0 when it isn't written literally
int64_t cargo_declaration_line(const char *name, const char *kind, const char *manifest);

// MARK: - Changes

/// What a backend can change; flags
enum {
    CARGO_CAN_ADD = 1 << 0,
    CARGO_CAN_REMOVE = 1 << 1,
    CARGO_CAN_UPDATE = 1 << 2,
    CARGO_CAN_CHANGE_RULE = 1 << 3,
    CARGO_CAN_RESOLVE = 1 << 4,
    CARGO_CAN_ALL = 31
};

/// @brief What can be changed in a graph: everything, but only updating
/// and resolving in a virtual workspace's root; a member can change
/// everything.
/// @param graph The graph, or NULL before one is read
/// @param member A member's path, or NULL for the root
/// @return CARGO_CAN_ flags
unsigned cargo_capabilities(const aember_json_t *graph, const char *member);

/// @brief Writes the command for a change: {"manifestText": null,
/// "steps": [...]}.
/// @param writer The writer
/// @param change The change
/// @param graph The graph last read
/// @param member The member changed, or NULL for the root
/// @param error Set when the change can't be made: invalidArgument or
/// cannotMake
/// @return true when written
bool cargo_write_command(aember_json_writer_t *writer, const aember_json_t *change, const aember_json_t *graph, const aember_json_t *member, cargo_error_t *error);

// MARK: - Checks

/// @brief Writes the updates `cargo update --dry-run --verbose` reports,
/// into an open array.
/// @param writer The writer
/// @param text What the dry run printed (its standard error)
/// @param graph The graph, whose packages they match by name and version
void cargo_write_dry_run(aember_json_writer_t *writer, const char *text, const aember_json_t *graph);

/// @brief Writes the advisories `cargo audit --json` reports for packages
/// in the graph, into an open array.
/// @param writer The writer
/// @param report The report
/// @param graph The graph
void cargo_write_audit(aember_json_writer_t *writer, const aember_json_t *report, const aember_json_t *graph);

/// @brief What a failed tool said, as a line for the user: its first line
/// that isn't blank, else "<command> failed".
/// @param command The command
/// @param message What it printed on its standard error
/// @return The line, the caller's to free; NULL out of memory
char *cargo_tool_problem(const char *command, const char *message);

// MARK: - crates.io

/// @brief Writes a crates.io search's results: {"results": [...],
/// "listDate": null, "listNotice": null}.
/// @param writer The writer
/// @param answer The answer
/// @return false when it has no crates list
bool cratesio_write_search(aember_json_writer_t *writer, const aember_json_t *answer);

/// @brief Reads a crate's versions that aren't yanked, newest first.
/// @param answer The answer
/// @param versions Gets the versions
/// @return false when it has no versions list
bool cratesio_versions(const aember_json_t *answer, aember_strings_t *versions);

/// @brief Percent-encodes text for a URL's query or path.
/// @param text The text
/// @return The encoding, the caller's to free; NULL out of memory
char *cratesio_url_component(const char *text);

/// @brief Whether one version comes before another, as package managers
/// order them.
bool package_version_is_older(const char *lhs, const char *rhs);

/// @brief Sorts versions newest first, without duplicates.
/// @param versions The versions
void package_versions_newest_first(aember_strings_t *versions);

#endif
