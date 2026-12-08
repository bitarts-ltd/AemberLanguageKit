/**
    @file swift_package_search.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Finding Swift packages and their versions: git tags, the Swift
    Package Index's list and collections, registry releases.
    @details
    The port of GitTags.parse, SwiftPackageIndexSearch's
    ownerAndRepository, isURL, result(forURL:), parseList, rank and
    details(of:in:), SwiftRegistrySearch.parseReleases, and
    PackageUpdate.from; see swift_package_search.h. Case is ignored for
    ASCII letters, and names are measured in bytes where the Swift
    counted Characters.
*/

#include "swift_package_search.h"
#include "swift_common.h"

#include <stdlib.h>
#include <string.h>

// MARK: - Git Tags

void swift_git_tags(const char *output, aember_strings_t *versions) {
    aember_strings_t tags;
    aember_strings_init(&tags);
    const char *line = output;
    while (*line != '\0') {
        size_t length = strcspn(line, "\r\n");
        // The last piece between tabs, empty pieces left out
        size_t end = length;
        while (end > 0 && line[end - 1] == '\t') {
            end--;
        }
        size_t start = end;
        while (start > 0 && line[start - 1] != '\t') {
            start--;
        }
        static const char prefix[] = "refs/tags/";
        size_t prefix_length = sizeof(prefix) - 1;
        if (end > start && end - start >= prefix_length && strncmp(line + start, prefix, prefix_length) == 0) {
            char *tag = aember_copy(line + start + prefix_length, end - start - prefix_length);
            if (tag != NULL && aember_has_suffix(tag, "^{}")) {
                tag[strlen(tag) - 3] = '\0';
            }
            sw_version_parts_t parts;
            if (tag != NULL && sw_version_parts(tag, &parts)) {
                if (parts.count >= 2) {
                    aember_strings_add(&tags, tag[0] == 'v' || tag[0] == 'V' ? tag + 1 : tag);
                }
                sw_version_parts_free(&parts);
            }
            free(tag);
        }
        line += length;
        while (*line == '\r' || *line == '\n') {
            line++;
        }
    }
    sw_versions_newest_first(aember_strings_list(&tags), tags.count, versions);
    aember_strings_free(&tags);
}

// MARK: - The List

bool swift_owner_and_repository(const char *url, char **owner, char **repository) {
    *owner = NULL;
    *repository = NULL;
    // The pieces between slashes, empty ones left out
    aember_strings_t parts;
    aember_strings_init(&parts);
    const char *cursor = url;
    while (*cursor != '\0') {
        if (*cursor == '/') {
            cursor++;
            continue;
        }
        size_t length = strcspn(cursor, "/");
        aember_strings_add_owned(&parts, aember_copy(cursor, length));
        cursor += length;
    }
    if (parts.failed || parts.count < 2) {
        aember_strings_free(&parts);
        return false;
    }
    char *repo = parts.items[parts.count - 1];
    if (aember_has_suffix(repo, ".git")) {
        repo[strlen(repo) - 4] = '\0';
    }
    // The owner's piece after its last colon (git@host:owner)
    const char *piece = parts.items[parts.count - 2];
    size_t end = strlen(piece);
    while (end > 0 && piece[end - 1] == ':') {
        end--;
    }
    size_t start = end;
    while (start > 0 && piece[start - 1] != ':') {
        start--;
    }
    if (end == start || repo[0] == '\0') {
        aember_strings_free(&parts);
        return false;
    }
    *owner = aember_copy(piece + start, end - start);
    *repository = aember_copy(repo, strlen(repo));
    aember_strings_free(&parts);
    if (*owner == NULL || *repository == NULL) {
        free(*owner);
        free(*repository);
        *owner = NULL;
        *repository = NULL;
        return false;
    }
    return true;
}

bool swift_is_url(const char *text) {
    return strstr(text, "://") != NULL || aember_has_prefix(text, "git@");
}

void swift_write_url_result(const char *url, aember_json_writer_t *writer) {
    char *owner = NULL;
    char *repository = NULL;
    char *name = NULL;
    if (swift_owner_and_repository(url, &owner, &repository)) {
        name = aember_format("%s/%s", owner, repository);
    }
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "name", name != NULL ? name : url);
    aember_json_field_string(writer, "location", url);
    aember_json_end_object(writer);
    free(owner);
    free(repository);
    free(name);
}

bool swift_parse_list(const char *text, size_t length, aember_strings_t *urls) {
    aember_json_t *list = aember_json_parse(text, length);
    bool read = aember_json_type(list) == AEMBER_JSON_ARRAY;
    for (size_t index = 0; read && index < aember_json_count(list); index++) {
        read = aember_json_type(aember_json_at(list, index)) == AEMBER_JSON_STRING;
    }
    for (size_t index = 0; read && index < aember_json_count(list); index++) {
        aember_strings_add(urls, aember_json_string(aember_json_at(list, index)));
    }
    aember_json_free(list);
    return read;
}

// MARK: - Ranking

/// @brief One match of a search.
typedef struct scored {
    int score;
    char *owner;
    char *repository;
    /// lowercased owner/repository, to order equal matches
    char *key;
    const char *url;
} scored_t;

/// @brief Whether one of a name's words (between -, _ and .) starts with
/// text.
static bool word_starts_with(const char *name, const char *text) {
    const char *cursor = name;
    while (*cursor != '\0') {
        if (*cursor == '-' || *cursor == '_' || *cursor == '.') {
            cursor++;
            continue;
        }
        size_t length = strcspn(cursor, "-_.");
        size_t wanted = strlen(text);
        if (length >= wanted && strncmp(cursor, text, wanted) == 0) {
            return true;
        }
        cursor += length;
    }
    return false;
}

/// @brief Orders matches: score, then shorter repository, then name.
static int compare_scored(const void *a, const void *b) {
    const scored_t *left = a;
    const scored_t *right = b;
    if (left->score != right->score) {
        return left->score < right->score ? -1 : 1;
    }
    size_t left_length = strlen(left->repository);
    size_t right_length = strlen(right->repository);
    if (left_length != right_length) {
        return left_length < right_length ? -1 : 1;
    }
    return strcmp(left->key, right->key);
}

/// @brief A URL's score for a query, -1 for no match.
static int score_of(const char *owner, const char *repository, const char *text) {
    const char *slash = strchr(text, '/');
    if (slash != NULL) {
        size_t owner_length = (size_t)(slash - text);
        const char *wanted = slash + 1;
        if (strlen(owner) == owner_length && strncmp(owner, text, owner_length) == 0 && aember_has_prefix(repository, wanted)) {
            return strcmp(repository, wanted) == 0 ? 0 : 1;
        }
        return -1;
    }
    if (strcmp(repository, text) == 0) {
        return 0;
    }
    if (aember_has_prefix(repository, text)) {
        return 1;
    }
    if (word_starts_with(repository, text)) {
        return 2;
    }
    if (aember_has_prefix(owner, text)) {
        return 3;
    }
    if (strstr(repository, text) != NULL) {
        return 4;
    }
    return -1;
}

void swift_rank(const char *const *urls, size_t count, const char *query, aember_json_writer_t *writer) {
    char *text = sw_lowercase(query);
    scored_t *scored = count > 0 ? calloc(count, sizeof(scored_t)) : NULL;
    size_t found = 0;
    for (size_t index = 0; text != NULL && scored != NULL && index < count; index++) {
        char *owner = NULL;
        char *repository = NULL;
        if (!swift_owner_and_repository(urls[index], &owner, &repository)) {
            continue;
        }
        char *o = sw_lowercase(owner);
        char *r = sw_lowercase(repository);
        int score = o != NULL && r != NULL ? score_of(o, r, text) : -1;
        char *key = score >= 0 ? aember_format("%s/%s", o, r) : NULL;
        free(o);
        free(r);
        if (score < 0 || key == NULL) {
            free(owner);
            free(repository);
            free(key);
            continue;
        }
        scored[found].score = score;
        scored[found].owner = owner;
        scored[found].repository = repository;
        scored[found].key = key;
        scored[found].url = urls[index];
        found++;
    }
    if (found > 1) {
        qsort(scored, found, sizeof(scored_t), compare_scored);
    }
    aember_json_begin_array(writer);
    for (size_t index = 0; index < found && index < SWIFT_SEARCH_RESULT_LIMIT; index++) {
        char *name = aember_format("%s/%s", scored[index].owner, scored[index].repository);
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "name", name != NULL ? name : "");
        aember_json_field_string(writer, "location", scored[index].url);
        aember_json_end_object(writer);
        free(name);
    }
    aember_json_end_array(writer);
    for (size_t index = 0; index < found; index++) {
        free(scored[index].owner);
        free(scored[index].repository);
        free(scored[index].key);
    }
    free(scored);
    free(text);
}

// MARK: - Collections

void swift_details_free(swift_details_t *details) {
    free(details->summary);
    details->summary = NULL;
    aember_strings_free(&details->versions);
    aember_strings_free(&details->products);
}

/// @brief A URL as collections are matched: lowercased, without .git.
static char *url_key(const char *url) {
    char *key = sw_lowercase(url);
    if (key != NULL && aember_has_suffix(key, ".git")) {
        key[strlen(key) - 4] = '\0';
    }
    return key;
}

/// @brief Whether a value is an array whose items are all objects.
static bool is_object_array(const aember_json_t *value) {
    if (aember_json_type(value) != AEMBER_JSON_ARRAY) {
        return false;
    }
    for (size_t index = 0; index < aember_json_count(value); index++) {
        if (aember_json_type(aember_json_at(value, index)) != AEMBER_JSON_OBJECT) {
            return false;
        }
    }
    return true;
}

/// @brief The products of a version's manifest: its default tools
/// version's, else the first.
static void read_products(const aember_json_t *version, aember_strings_t *products) {
    const aember_json_t *manifests = aember_json_get(version, "manifests");
    if (aember_json_type(manifests) != AEMBER_JSON_OBJECT) {
        return;
    }
    const char *tools = aember_json_get_string(version, "defaultToolsVersion");
    const aember_json_t *manifest = tools != NULL ? aember_json_get(manifests, tools) : NULL;
    if (manifest == NULL && aember_json_count(manifests) > 0) {
        manifest = aember_json_at(manifests, 0);
    }
    const aember_json_t *list = aember_json_type(manifest) == AEMBER_JSON_OBJECT ? aember_json_get(manifest, "products") : NULL;
    if (!is_object_array(list)) {
        return;
    }
    for (size_t index = 0; index < aember_json_count(list); index++) {
        const char *name = aember_json_get_string(aember_json_at(list, index), "name");
        if (name != NULL) {
            aember_strings_add(products, name);
        }
    }
}

bool swift_collection_details(const char *url, const aember_json_t *collection, swift_details_t *details) {
    memset(details, 0, sizeof(*details));
    aember_strings_init(&details->versions);
    aember_strings_init(&details->products);
    char *wanted = url_key(url);
    const aember_json_t *packages = aember_json_get(collection, "packages");
    const aember_json_t *package = NULL;
    for (size_t index = 0; wanted != NULL && is_object_array(packages) && index < aember_json_count(packages) && package == NULL; index++) {
        const char *found = aember_json_get_string(aember_json_at(packages, index), "url");
        char *key = found != NULL ? url_key(found) : NULL;
        if (key != NULL && strcmp(key, wanted) == 0) {
            package = aember_json_at(packages, index);
        }
        free(key);
    }
    free(wanted);
    if (package == NULL) {
        return false;
    }
    const aember_json_t *versions = aember_json_get(package, "versions");
    if (!is_object_array(versions)) {
        versions = NULL;
    }
    aember_strings_t names;
    aember_strings_init(&names);
    for (size_t index = 0; index < aember_json_count(versions); index++) {
        const char *name = aember_json_get_string(aember_json_at(versions, index), "version");
        if (name != NULL) {
            aember_strings_add(&names, name);
        }
    }
    sw_versions_newest_first(aember_strings_list(&names), names.count, &details->versions);
    aember_strings_free(&names);
    char *newest = sw_versions_latest(aember_strings_list(&details->versions), details->versions.count);
    for (size_t index = 0; newest != NULL && index < aember_json_count(versions); index++) {
        const aember_json_t *version = aember_json_at(versions, index);
        const char *name = aember_json_get_string(version, "version");
        if (name != NULL && strcmp(name, newest) == 0) {
            read_products(version, &details->products);
            break;
        }
    }
    free(newest);
    const char *summary = aember_json_get_string(package, "summary");
    if (summary != NULL) {
        details->summary = sw_trim(summary, strlen(summary), true);
        if (details->summary != NULL && details->summary[0] == '\0') {
            free(details->summary);
            details->summary = NULL;
        }
    }
    return true;
}

// MARK: - Registries

bool swift_parse_releases(const aember_json_t *object, aember_strings_t *versions) {
    const aember_json_t *releases = aember_json_get(object, "releases");
    if (aember_json_type(releases) != AEMBER_JSON_OBJECT) {
        return false;
    }
    aember_strings_t names;
    aember_strings_init(&names);
    for (size_t index = 0; index < aember_json_count(releases); index++) {
        const aember_json_t *value = aember_json_at(releases, index);
        bool withdrawn = aember_json_type(value) == AEMBER_JSON_OBJECT && aember_json_get(value, "problem") != NULL;
        if (!withdrawn) {
            aember_strings_add(&names, aember_json_key_at(releases, index));
        }
    }
    sw_versions_newest_first(aember_strings_list(&names), names.count, versions);
    aember_strings_free(&names);
    return true;
}

// MARK: - Updates

bool swift_write_update(const char *package_id, const char *current, const char *const *versions, size_t count, const aember_json_t *rule, aember_json_writer_t *writer) {
    sw_version_parts_t parts;
    bool reads = sw_version_parts(current, &parts);
    if (reads) {
        sw_version_parts_free(&parts);
    }
    bool takes_prereleases = !sw_version_is_release(current) && reads;
    aember_strings_t candidates;
    aember_strings_init(&candidates);
    for (size_t index = 0; index < count; index++) {
        if ((takes_prereleases || sw_version_is_release(versions[index])) && sw_version_is_older(current, versions[index])) {
            aember_strings_add(&candidates, versions[index]);
        }
    }
    aember_strings_t newer;
    aember_strings_init(&newer);
    sw_versions_newest_first(aember_strings_list(&candidates), candidates.count, &newer);
    aember_strings_free(&candidates);
    const char *newest = newer.count > 0 ? newer.items[0] : NULL;
    // A rule that can't say whether it allows the current version allows
    // nothing to compare
    const char *type = aember_json_get_string(rule, "type");
    const char *value = aember_json_get_string(rule, "value");
    const char *upper = aember_json_get_string(rule, "upper");
    const char *compatible = NULL;
    bool allowed = false;
    if (rule != NULL && sw_rule_allows(type, value, upper, current, &allowed)) {
        for (size_t index = 0; index < newer.count && compatible == NULL; index++) {
            if (sw_rule_allows(type, value, upper, newer.items[index], &allowed) && allowed) {
                compatible = newer.items[index];
            }
        }
    }
    bool found = newest != NULL || compatible != NULL;
    if (found) {
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "packageID", package_id);
        aember_json_field_string(writer, "current", current);
        if (compatible != NULL) {
            aember_json_field_string(writer, "compatible", compatible);
        }
        if (newest != NULL) {
            aember_json_field_string(writer, "latest", newest);
        }
        aember_json_end_object(writer);
    }
    aember_strings_free(&newer);
    return found;
}
