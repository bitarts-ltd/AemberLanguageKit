/**
    @file swift_common.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief What the Swift pack's files share: text, paths, URLs, SHA-256,
    and the versions package managers order.
    @details
    Plain C for what the Swift pack did with Foundation: trimming as
    CharacterSet.whitespaces does, standardizing a path as URL's
    standardizedFileURL does, a URL's host and path, percent-encoding,
    an English list ("a, b, and c") as ListFormatter gives it, and
    SHA-256 for CryptoKit's. The versions are AemberLanguageKit's
    PackageVersion: parts, ordering (numbers by value, a pre-release
    before its release), newest first, and which a SwiftPM rule allows.
*/

#ifndef SWIFT_COMMON_H
#define SWIFT_COMMON_H

#include "aember_util.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// MARK: - Text

/// @brief Whether a byte is ASCII white space, as a regular expression's
/// \s matches it.
bool sw_is_space(unsigned char c);

/// @brief The length of a Unicode space (CharacterSet.whitespaces: tab,
/// space and the Zs characters) at text, or 0 when none is there.
size_t sw_whitespace_length(const char *text, size_t length);

/// @brief Text with CharacterSet.whitespaces trimmed from both ends, and
/// newlines too when asked (whitespacesAndNewlines).
/// @param text The text
/// @param length Its length
/// @param newlines Whether line breaks are trimmed as well
/// @return The trimmed copy, or NULL out of memory
char *sw_trim(const char *text, size_t length, bool newlines);

/// @brief A copy with ASCII letters lowercased.
/// @return The copy, or NULL out of memory
char *sw_lowercase(const char *text);

/// @brief Whether text contains a substring.
bool sw_contains(const char *text, const char *part);

/// @brief Whether two strings are equal, NULL equal only to NULL.
bool sw_same(const char *a, const char *b);

/// @brief Parses a whole string as a decimal integer, as Swift's Int()
/// does: an optional sign and digits, nothing else.
/// @param text The text
/// @param length Its length
/// @param value Set to the number
/// @return false when it isn't one, or doesn't fit
bool sw_parse_int(const char *text, size_t length, long long *value);

/// @brief Parses a whole string as a number, as Swift's Double() does.
/// @return false when it isn't one
bool sw_parse_double(const char *text, size_t length, double *value);

/// @brief Sorts strings in place, stably, by a comparison.
void sw_sort(char **items, size_t count, int (*compare)(const char *, const char *, void *), void *context);

/// @brief strcmp's order, for sw_sort.
int sw_compare_text(const char *a, const char *b, void *context);

/// @brief Names joined as an English list: "a", "a and b", "a, b, and c".
/// @return The list, or NULL out of memory
char *sw_english_list(const char *const *names, size_t count);

// MARK: - Paths

/// @brief A path standardized: repeated slashes, "." and ".." resolved,
/// no trailing slash, as URL's standardizedFileURL.path.
/// @return The path, or NULL out of memory
char *sw_standardize_path(const char *path);

/// @brief A path's last component, as URL's lastPathComponent: trailing
/// slashes ignored, "/" for the root.
/// @return The component, or NULL out of memory
char *sw_last_component(const char *path);

/// @brief A file name's extension after its last dot, as NSString's
/// pathExtension: "" when it has none.
const char *sw_path_extension(const char *name);

/// @brief A file name without its extension, as NSString's
/// deletingPathExtension.
/// @return The name, or NULL out of memory
char *sw_delete_extension(const char *name);

/// @brief A path's folder, as deletingLastPathComponent.
/// @return The folder, or NULL out of memory
char *sw_parent_folder(const char *path);

/// @brief The name a package at a location is known by, as SwiftPM
/// derives it: the last path component, lowercased, without .git.
/// @param location A URL, path or name
/// @return The identity, or NULL out of memory
char *sw_package_identity(const char *location);

// MARK: - URLs

/// @brief A URL's host, as URL's host: between "://" (and any user
/// information) and the port or path.
/// @return The host, or NULL when the URL has none or out of memory
char *sw_url_host(const char *url);

/// @brief A path component percent-encoded: every byte but letters,
/// digits and -._~.
/// @return The text, or NULL out of memory
char *sw_percent_encode(const char *text);

/// @brief Percent-escapes decoded.
/// @return The text, or NULL out of memory
char *sw_percent_decode(const char *text, size_t length);

/// @brief A URL and path components joined, as appendingPathComponent:
/// one slash between each.
/// @return The URL, or NULL out of memory
char *sw_url_append(const char *base, const char *const *components);

// MARK: - SHA-256

/// @brief The SHA-256 of bytes.
/// @param data The bytes
/// @param length Their length
/// @param digest Set to the 32-byte digest
void sw_sha256(const void *data, size_t length, uint8_t digest[32]);

// MARK: - Versions

/// @brief A version's numbers and pre-release, as PackageVersion.parts:
/// a leading v dropped, build metadata after + ignored.
typedef struct sw_version_parts {
    long long *numbers;
    size_t count;
    /// The pre-release after the first "-", or NULL
    char *prerelease;
} sw_version_parts_t;

/// @brief Reads a version's parts.
/// @param text The version (1.2.3, v2.0.0-beta.1)
/// @param parts Set to its parts, which sw_version_parts_free() frees
/// @return false when it doesn't read as a version
bool sw_version_parts(const char *text, sw_version_parts_t *parts);

/// @brief Frees a version's parts.
void sw_version_parts_free(sw_version_parts_t *parts);

/// @brief Whether a version is a release: it reads, without a pre-release.
bool sw_version_is_release(const char *text);

/// @brief Whether one version comes before another, as
/// PackageVersion.isOlder.
bool sw_version_is_older(const char *lhs, const char *rhs);

/// @brief Versions newest first, without duplicates.
/// @param versions The versions
/// @param count How many
/// @param sorted Gets them, after what it holds
/// @return false out of memory
bool sw_versions_newest_first(const char *const *versions, size_t count, aember_strings_t *sorted);

/// @brief The newest release among versions, else the newest version.
/// @return The version, the caller's, or NULL for none or out of memory
char *sw_versions_latest(const char *const *versions, size_t count);

/// @brief Whether a version is at or above lower and below upper.
bool sw_version_is_within(const char *version, const char *lower, const char *upper);

/// @brief Whether a SwiftPM rule allows a version, as VersionRule.allows.
/// @param type The rule's type ("upToNextMajor", "exact", ...)
/// @param value Its version
/// @param upper A range's end
/// @param version The version
/// @param allowed Set to whether it is allowed
/// @return false when the rule can't say (a branch, a revision, a path,
/// a bound that isn't a version, or a requirement string)
bool sw_rule_allows(const char *type, const char *value, const char *upper, const char *version, bool *allowed);

#endif
