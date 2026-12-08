/**
    @file swift_package_search.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Finding Swift packages and their versions: git tags, the Swift
    Package Index's list and collections, registry releases.
    @details
    The port of the reading and ranking in
    ../Sources/SwiftPackageSearch.swift and ../Sources/SwiftPMChecks.swift,
    with PackageUpdate.from from the SDK's checks: version tags from `git
    ls-remote --tags --refs`, the Swift Package Index's packages.json
    searched by owner and repository name, a package's summary, versions
    and products from its owner's collection.json (SE-0291), a registry
    package's releases, and the update a package's versions give.
    Downloading, caching and running git are swift_pack.c's, through the
    host.
*/

#ifndef SWIFT_PACKAGE_SEARCH_H
#define SWIFT_PACKAGE_SEARCH_H

#include "aember_json.h"
#include "aember_util.h"

#include <stdbool.h>
#include <stddef.h>

/// The most results a search returns
#define SWIFT_SEARCH_RESULT_LIMIT 50

/// @brief Reads ls-remote's output: lines of "<hash>\trefs/tags/<tag>".
/// @param output The output
/// @param versions Gets the tags that are versions, without a leading
/// "v", newest first
void swift_git_tags(const char *output, aember_strings_t *versions);

/// @brief A git URL's owner and repository.
/// @param url The URL (https://github.com/apple/swift-nio.git)
/// @param owner Set to the owner, the caller's
/// @param repository Set to the repository without .git, the caller's
/// @return false when it has none
bool swift_owner_and_repository(const char *url, char **owner, char **repository);

/// @brief Whether search text is a git URL to add as it is.
bool swift_is_url(const char *text);

/// @brief Writes the search result for a URL typed in: {"name":
/// "owner/repository" or the URL, "location": the URL}.
void swift_write_url_result(const char *url, aember_json_writer_t *writer);

/// @brief Reads packages.json: an array of strings.
/// @return false when it isn't one
bool swift_parse_list(const char *text, size_t length, aember_strings_t *urls);

/// @brief Searches the list.
/// @details
/// Ignoring case: the repository named as typed first, then one starting
/// with it, then one with a word (between -, _ and .) starting with it,
/// then the owner's packages, then a repository containing it.
/// "owner/repo" text matches the start of both. Equal matches go shorter
/// name first, then by name.
/// @param urls The list
/// @param count How many
/// @param query What was typed, trimmed
/// @param writer Gets an array of the best results, up to
/// SWIFT_SEARCH_RESULT_LIMIT
void swift_rank(const char *const *urls, size_t count, const char *query, aember_json_writer_t *writer);

/// @brief A package's details.
typedef struct swift_details {
    /// Its summary, or NULL
    char *summary;
    /// Its versions, newest first
    aember_strings_t versions;
    /// Its newest release's products
    aember_strings_t products;
} swift_details_t;

/// @brief Frees details.
void swift_details_free(swift_details_t *details);

/// @brief A package's summary, versions and products from its owner's
/// collection. URLs match without case and .git. The products are the
/// newest release's (else the newest version's), from its default tools
/// version's manifest.
/// @param url The package's URL
/// @param collection The collection
/// @param details Set to the details, which swift_details_free() frees
/// @return false when the collection hasn't the package
bool swift_collection_details(const char *url, const aember_json_t *collection, swift_details_t *details);

/// @brief Reads a registry's release list: "releases" maps each version
/// to its metadata; one with a "problem" (withdrawn) is left out.
/// @param object The answer
/// @param versions Gets the versions, newest first
/// @return false without releases
bool swift_parse_releases(const aember_json_t *object, aember_strings_t *versions);

/// @brief Writes the update a package's versions give, as
/// PackageUpdate.from: the newest version newer than the current one,
/// and the newest its rule allows; pre-releases only when the current
/// version is one.
/// @param package_id The package
/// @param current Its version
/// @param versions Its versions
/// @param count How many
/// @param rule The direct dependency's rule ({"type", "value",
/// "upper"}), or NULL
/// @param writer Gets {"packageID", "current", "compatible", "latest"}
/// @return false, writing nothing, when there is no update
bool swift_write_update(const char *package_id, const char *current, const char *const *versions, size_t count, const aember_json_t *rule, aember_json_writer_t *writer);

#endif
