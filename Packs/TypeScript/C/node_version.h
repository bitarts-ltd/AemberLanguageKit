/**
    @file node_version.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Version strings ordered as package managers order them, npm's
    version ranges, and the updates a package's versions offer.
    @details
    The port of the SDK's PackageVersion (PackageSearch.swift), and
    NPMVersionRange, VersionRule.allows and PackageUpdate.from
    (PackageCheck.swift), which the npm, pnpm and Yarn checks use.
*/

#ifndef NODE_VERSION_H
#define NODE_VERSION_H

#include "aember_json.h"
#include "aember_util.h"

#include <stdbool.h>
#include <stddef.h>

/// @brief Whether a text starts with a number once a leading "v" is
/// dropped, and its dot-separated numbers are all whole: a version.
/// @param text The version (1.2.3, v2.0.0-beta.1)
/// @return true for a version
bool node_version_is_version(const char *text);

/// @brief Whether a version is a plain release (no pre-release).
/// @param text The version
/// @return true for 1.2.3, false for 1.2.3-beta or not a version
bool node_version_is_release(const char *text);

/// @brief How many numbers a version has before its pre-release.
/// @param text The version
/// @return The count, 0 when it isn't a version
size_t node_version_number_count(const char *text);

/// @brief A version's number at an index.
/// @param text The version
/// @param index The index
/// @return The number, 0 past the end or when it isn't a version
long long node_version_number(const char *text, size_t index);

/// @brief Whether one version comes before another.
/// @details
/// Numbers compare by value, a missing one as 0; at equal numbers a
/// pre-release comes before the release, and pre-releases compare by
/// their dot-separated identifiers (numbers by value, before words).
/// Strings that aren't versions come before every version, in text
/// order.
/// @param lhs A version
/// @param rhs Another
/// @return true if lhs is older
bool node_version_is_older(const char *lhs, const char *rhs);

/// @brief Sorts versions newest first, without duplicates.
/// @param versions The versions, sorted in place
/// @return false out of memory
bool node_version_newest_first(aember_strings_t *versions);

/// @brief An npm version range (^1.2.0, ~1.2, >=1 <2, 1.x || 2, 1 - 2);
/// opaque.
typedef struct node_range node_range_t;

/// @brief Reads a range.
/// @param text The range, as package.json writes it
/// @return The range, which node_range_free() frees, or NULL for what
/// isn't a version range (a tag, a URL, a file: or git: dependency) or
/// out of memory
node_range_t *node_range_parse(const char *text);

/// @brief Whether a range allows a version.
/// @param range The range
/// @param version The version
/// @return true if one of its sets allows it
bool node_range_allows(const node_range_t *range, const char *version);

/// @brief Frees a range.
/// @param range The range; NULL does nothing
void node_range_free(node_range_t *range);

/// @brief Whether a text is an npm version range.
/// @param text The text
/// @return true when node_range_parse() reads it
bool node_range_is_valid(const char *text);

/// @brief Whether a version rule allows a version.
/// @details
/// Up to the next major or minor and ranges by their bounds, exact by
/// equality, a requirement as an npm range; branches, revisions, paths
/// and ranges that don't read can't say.
/// @param rule The rule: {"type", "value", "upper"}
/// @param version The version
/// @return 1 when allowed, 0 when not, -1 when the rule can't say
int node_rule_allows(const aember_json_t *rule, const char *version);

/// @brief Newer versions of one package.
typedef struct node_update {
    /// The newest version the rule allows, when newer; NULL for none
    char *compatible;
    /// The newest version there is, when newer; NULL for none
    char *latest;
} node_update_t;

/// @brief An update from a package's versions, as PackageUpdate.from.
/// @details
/// Pre-releases count only when the current version is one.
/// @param current The resolved version
/// @param versions The versions, in any order
/// @param latest The newest release as the registry tags it, or NULL to
/// take the newest of versions
/// @param rule The dependency's rule, or NULL when it isn't known; a
/// rule that can't say of current isn't used
/// @param update Set to the update; free its strings
/// @return true when something is newer, false when nothing is or out
/// of memory
bool node_update_from(const char *current, const aember_strings_t *versions, const char *latest, const aember_json_t *rule, node_update_t *update);

#endif
