/**
    @file swiftpm_manifest_editor.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Takes a dependency out of a Package.swift's text.
    @details
    The port of ../Sources/SwiftPMManifestEditor.swift. SwiftPM has no
    remove-dependency, so the pack removes a Swift package itself: this
    finds, with the Swift grammar and tree-sitter's runtime compiled into
    the pack (swift_syntax.h), the .package(...) in Package(dependencies:
    [...]) whose url:, path: or id: is the dependency's, and (for Remove,
    not for a rule change) every .product(name:, package:) naming it in
    an array, plus a bare "Name" string or .byName(name:) in a target's
    dependencies when the name is the package's and no target of the
    manifest has it. Each is removed with its comma, and with its line
    when it was alone on it (a trailing // comment goes with it).

    It edits only what it can match literally: a manifest that builds
    the dependencies list in code (a variable, +, a function), a
    .product outside an array literal, or one tree-sitter can't parse
    gives NULL, and the caller says the dependency isn't written
    literally. Ranges are byte offsets of the UTF-8 text, where the
    Swift's were UTF-16 units; they cut the same text.
*/

#ifndef SWIFTPM_MANIFEST_EDITOR_H
#define SWIFTPM_MANIFEST_EDITOR_H

#include <stdbool.h>
#include <stddef.h>

/// @brief A range of the text: [start, end).
typedef struct swiftpm_range {
    size_t start;
    size_t end;
} swiftpm_range_t;

/// @brief Ranges, growing.
typedef struct swiftpm_ranges {
    swiftpm_range_t *items;
    size_t count;
    size_t capacity;
    /// Set when an allocation failed
    bool failed;
} swiftpm_ranges_t;

/// @brief The dependency to remove, as dump-package gave it.
typedef struct swiftpm_removal {
    /// The package's identity
    const char *name;
    /// Its URL, path or registry identity; NULL when it has none
    const char *location;
    /// Whether its rule is a path
    bool is_path;
} swiftpm_removal_t;

/// @brief Adds a range.
void swiftpm_ranges_add(swiftpm_ranges_t *ranges, size_t start, size_t end);

/// @brief Frees ranges.
void swiftpm_ranges_free(swiftpm_ranges_t *ranges);

/// @brief Sorts ranges by start and joins overlapping or touching ones,
/// in place.
void swiftpm_ranges_merge(swiftpm_ranges_t *ranges);

/// @brief A text with ranges deleted.
/// @param ranges The ranges, not overlapping
/// @param text The text
/// @param length Its length
/// @return The text without them, or NULL out of memory
char *swiftpm_ranges_apply(const swiftpm_ranges_t *ranges, const char *text, size_t length);

/// @brief The ranges to delete to remove a dependency.
/// @param dependency The dependency
/// @param manifest Package.swift's text
/// @param length Its length
/// @param folder The manifest's folder, for relative paths
/// @param products Whether its products' uses go too (Remove), or only
/// its declaration (a rule change, which adds it again)
/// @param ranges Gets the ranges, sorted and merged
/// @return false when the dependency isn't written in a form this can
/// edit
bool swiftpm_removal_ranges(const swiftpm_removal_t *dependency, const char *manifest, size_t length, const char *folder, bool products, swiftpm_ranges_t *ranges);

/// @brief The manifest's text without a dependency.
/// @param dependency The dependency
/// @param manifest Package.swift's text
/// @param length Its length
/// @param folder The manifest's folder
/// @param products Whether its products' uses go too
/// @return The new text, or NULL when it isn't written in a form this
/// can edit
char *swiftpm_manifest_removing(const swiftpm_removal_t *dependency, const char *manifest, size_t length, const char *folder, bool products);

#endif
