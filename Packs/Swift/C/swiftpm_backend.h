/**
    @file swiftpm_backend.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Swift Package Manager's dependencies, read and changed.
    @details
    The port of what ../Sources/SwiftPMBackend.swift does without its
    tool: reading `swift package dump-package`'s JSON, Package.resolved
    (versions 1 to 3) and `swift package show-dependencies --format
    json`, putting them together as the ABI's graph, finding a
    dependency's line in Package.swift, and making the command for a
    change (`swift package add-dependency` and add-target-dependency,
    `update`, `resolve`, and for remove and rule changes the manifest
    edited by swiftpm_manifest_editor.c), and the registries SwiftPM is
    set up with (registries.json). Running the tool and reading files is
    swift_pack.c's, through the host.

    Errors are written as the ABI's error objects ({"error", "message",
    ...}), with the keys the editor reads back: "command" for toolFailed,
    "name" for notWrittenLiterally, "value" for invalidArgument, "change"
    and "tool" for cannotMake.
*/

#ifndef SWIFTPM_BACKEND_H
#define SWIFTPM_BACKEND_H

#include "aember_json.h"
#include "aember_util.h"

#include <stdbool.h>
#include <stddef.h>

// MARK: - Errors

/// @brief Writes an error object.
/// @param writer Gets {"error": code, "message": message, key: value...}
/// @param code The ABI's code
/// @param message The message, in English
/// @param key A further key, or NULL
/// @param value Its value
void swiftpm_write_error(aember_json_writer_t *writer, const char *code, const char *message, const char *key, const char *value);

// MARK: - dump-package

/// @brief A version rule; type NULL for none.
typedef struct swiftpm_rule {
    char *type;
    char *value;
    char *upper;
} swiftpm_rule_t;

/// @brief A direct dependency, as dump-package gives it.
typedef struct swiftpm_dependency {
    /// Its identity
    char *name;
    swiftpm_rule_t rule;
    /// Its URL, path or registry identity; NULL for none
    char *location;
} swiftpm_dependency_t;

/// @brief What dump-package says of a manifest.
typedef struct swiftpm_dump {
    /// The package's name
    char *name;
    /// Its dependencies, in manifest order
    swiftpm_dependency_t *dependencies;
    size_t count;
    /// Its targets a product can be added to (regular, executable, test
    /// and macro targets), in manifest order
    aember_strings_t targets;
} swiftpm_dump_t;

/// @brief The next major or minor version, as SwiftPM writes the upper
/// bound of from: and upToNextMinor.
/// @param version A semantic version (1.2.3)
/// @param major Whether the next major, else the next minor
/// @return The version (2.0.0, 1.3.0), or NULL when it isn't semantic
char *swiftpm_next_version(const char *version, bool major);

/// @brief A path as shown beside a dependency: relative to a folder when
/// below or beside it (../Kit), else absolute.
/// @return The path, or NULL out of memory
char *swiftpm_display_path(const char *path, const char *folder);

/// @brief Reads dump-package's JSON.
/// @param text The JSON
/// @param length Its length
/// @param folder The manifest's folder, for paths shown
/// @param dump Set to what it says, which swiftpm_dump_free() frees
/// @return false when it isn't dump-package's (unreadable "dump-package")
bool swiftpm_parse_dump(const char *text, size_t length, const char *folder, swiftpm_dump_t *dump);

/// @brief Frees a dump.
void swiftpm_dump_free(swiftpm_dump_t *dump);

/// @brief Frees a rule.
void swiftpm_rule_free(swiftpm_rule_t *rule);

// MARK: - Package.resolved

/// @brief One pin in Package.resolved.
typedef struct swiftpm_pin {
    char *identity;
    char *kind;
    char *location;
    char *version;
    char *revision;
    char *branch;
} swiftpm_pin_t;

/// @brief Package.resolved's pins.
typedef struct swiftpm_pins {
    swiftpm_pin_t *items;
    size_t count;
} swiftpm_pins_t;

/// @brief Reads Package.resolved, versions 1 to 3.
/// @return false when it isn't Package.resolved (unreadable
/// "Package.resolved")
bool swiftpm_parse_resolved(const char *text, size_t length, swiftpm_pins_t *pins);

/// @brief Frees pins.
void swiftpm_pins_free(swiftpm_pins_t *pins);

// MARK: - show-dependencies

/// @brief One package in show-dependencies' tree.
typedef struct swiftpm_node {
    char *identity;
    char *name;
    char *url;
    char *version;
    char *path;
    struct swiftpm_node *dependencies;
    size_t count;
} swiftpm_node_t;

/// @brief Reads show-dependencies' JSON tree.
/// @return false when it isn't the tree (unreadable "show-dependencies")
bool swiftpm_parse_show_dependencies(const char *text, size_t length, swiftpm_node_t *root);

/// @brief Frees a tree.
void swiftpm_node_free(swiftpm_node_t *node);

// MARK: - Registries

/// @brief The Swift package registries SwiftPM is set up with.
typedef struct swiftpm_registries {
    /// The registry for scopes without their own, or NULL
    char *default_registry;
    /// Scopes, lowercased, and their registries, at the same indexes
    aember_strings_t scopes;
    aember_strings_t urls;
} swiftpm_registries_t;

/// @brief Starts an empty configuration.
void swiftpm_registries_init(swiftpm_registries_t *registries);

/// @brief Reads a registries.json: "registries" maps "[default]" or a
/// scope to {"url": ...}. One that doesn't read adds nothing.
/// @param text The file
/// @param length Its length
/// @param registries Gets its registries over what it holds
void swiftpm_registries_parse(const char *text, size_t length, swiftpm_registries_t *registries);

/// @brief Puts a configuration's entries over another's.
/// @param mine The configuration whose entries win
/// @param other The other, which gets the result
void swiftpm_registries_over(const swiftpm_registries_t *mine, swiftpm_registries_t *other);

/// @brief Whether any registry is set up.
bool swiftpm_registries_empty(const swiftpm_registries_t *registries);

/// @brief The registry serving a package identity's scope: its own, else
/// the default.
/// @param identity scope.name
/// @return The registry's URL, the configuration's, or NULL
const char *swiftpm_registry_for(const swiftpm_registries_t *registries, const char *identity);

/// @brief Frees a configuration.
void swiftpm_registries_free(swiftpm_registries_t *registries);

// MARK: - The Graph

/// @brief Writes the ABI's graph from dump-package, the pins and the
/// tree.
/// @details
/// Every pin is a package. With the tree, its nodes add the edges, the
/// checkouts, and the path dependencies, which aren't pinned; without
/// it, path dependencies are packages without edges, and a pin's
/// checkout is its folder in .build/checkouts if there.
/// @param dump The manifest's dependencies
/// @param pins Package.resolved's pins, NULL without the file
/// @param tree show-dependencies' tree, NULL when not run
/// @param checkouts The .build/checkouts folder
/// @param checked_out The names of the folders in it
/// @param registries The registries, for registry pins' sources
/// @param writer Gets the graph
void swiftpm_write_graph(const swiftpm_dump_t *dump, const swiftpm_pins_t *pins, const swiftpm_node_t *tree, const char *checkouts, const aember_strings_t *checked_out, const swiftpm_registries_t *registries, aember_json_writer_t *writer);

// MARK: - The Declaration

/// @brief The contents of the double-quoted string literals in a line of
/// Swift, without escapes, up to a line comment.
/// @param line The line
/// @param length Its length
/// @param literals Gets them, in order
void swiftpm_string_literals(const char *line, size_t length, aember_strings_t *literals);

/// @brief The line of a dependency's .package(...) in Package.swift: the
/// first, outside a line comment, with a string literal naming it (its
/// URL as written, its registry identity, or a path that is its folder).
/// @param location The dependency's location
/// @param is_path Whether its rule is a path
/// @param manifest Package.swift's text
/// @param folder The manifest's folder, for relative paths
/// @return The 1-based line, or 0 for none
long swiftpm_declaration_line(const char *location, bool is_path, const char *manifest, const char *folder);

// MARK: - Changes

/// @brief What add-dependency's --type is for a package to add: a folder
/// (a path rule, or a path), a registry identity (scope.name, no
/// slashes), else a URL.
/// @param name The package's location
/// @param rule_type Its rule's type, or NULL
/// @return "path", "registry" or "url"
const char *swiftpm_source_type(const char *name, const char *rule_type);

/// @brief The command for a change.
/// @param input The package backend command's input: {"manifest",
/// "change", "graph", "manifestText", "member"}
/// @param folder The manifest's folder
/// @param writer Gets the command, or the error
/// @return AEMBER_OK, or AEMBER_FAILED with an error written
aember_status_t swiftpm_command(const aember_json_t *input, const char *folder, aember_json_writer_t *writer);

#endif
