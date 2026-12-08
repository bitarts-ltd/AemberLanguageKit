/**
    @file swift_package_search_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for swift_package_search.c and the registries of
    swiftpm_backend.c: finding Swift packages and their versions.
    @details
    The cases of the Swift pack's SwiftPackageSearchTests and
    SwiftPMChecksTests that need no host, with the same fixtures: git
    tags as versions, owners and repositories, URLs as results of their
    own, ranking the Swift Package Index's list, a package's details from
    its owner's collection, registry configurations (the project's over
    the user's, a scope's over the default), a registry's release list,
    registry pins' sources, dump-package's targets, and the update a
    package's versions give. Downloading, caching, and running git are in
    swift_pack_test.c.
*/

#define _POSIX_C_SOURCE 200809L

#include "swift_package_search.h"
#include "swiftpm_backend.h"
#include "test_support.h"

#include <strings.h>

// MARK: - Helpers

/// @brief Whether a list is exactly the NULL-ended strings.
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

/// @brief Ranks a list for a query.
static aember_json_t *ranked(const aember_strings_t *list, const char *query) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    swift_rank(aember_strings_list(list), list->count, query, &writer);
    aember_json_t *results = written(&writer);
    CHECK(results != NULL);
    return results;
}

/// @brief The first result's name, or NULL.
static const char *first_name(const aember_json_t *results) {
    return aember_json_get_string(aember_json_at(results, 0), "name");
}

// MARK: - Git Tags

/// @brief Tags that are versions, newest first.
static void test_tags_become_versions(void) {
    aember_strings_t versions;
    aember_strings_init(&versions);
    swift_git_tags("1111111\trefs/tags/1.0.0\n2222222\trefs/tags/v1.2.0\n3333333\trefs/tags/v1.2.0^{}\n4444444\trefs/tags/latest\n5555555\trefs/tags/2.0.0-beta.1\n6666666\trefs/tags/release-3\n7777777\trefs/tags/7\n8888888\trefs/tags/1.10.0\n", &versions);
    CHECK(list_is(&versions, (const char *[]){"2.0.0-beta.1", "1.10.0", "1.2.0", "1.0.0", NULL}));
    aember_strings_free(&versions);
}

// MARK: - The List

/// @brief Owners and repositories of URLs, and what is a URL.
static void test_owners_and_repositories(void) {
    char *owner = NULL;
    char *repository = NULL;
    CHECK(swift_owner_and_repository("https://github.com/apple/swift-nio.git", &owner, &repository));
    CHECK(same(owner, "apple") && same(repository, "swift-nio"));
    free(owner);
    free(repository);
    CHECK(swift_owner_and_repository("git@github.com:vapor/vapor.git", &owner, &repository));
    CHECK(same(owner, "vapor") && same(repository, "vapor"));
    free(owner);
    free(repository);
    CHECK(!swift_owner_and_repository("kit", &owner, &repository));
    CHECK(swift_is_url("https://x/y"));
    CHECK(swift_is_url("git@github.com:a/b.git"));
    CHECK(!swift_is_url("swift-nio"));
}

/// @brief A URL typed in is a result of its own.
static void test_urls_are_results_of_their_own(void) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    swift_write_url_result("https://example.com/team/kit.git", &writer);
    aember_json_t *result = written(&writer);
    CHECK(same(aember_json_get_string(result, "name"), "team/kit"));
    CHECK(same(aember_json_get_string(result, "location"), "https://example.com/team/kit.git"));
    aember_json_free(result);
}

/// @brief The list ranks names first.
static void test_list_ranks_names_first(void) {
    size_t length = 0;
    char *text = read_fixture("spi-packages.json", &length);
    aember_strings_t list;
    aember_strings_init(&list);
    CHECK(swift_parse_list(text, length, &list));
    free(text);
    CHECK(list.count > 20);

    aember_json_t *nio = ranked(&list, "swift-nio");
    CHECK(same(first_name(nio), "apple/swift-nio"));
    const char *location = aember_json_get_string(aember_json_at(nio, 0), "location");
    CHECK(location != NULL && strcasecmp(location, "https://github.com/apple/swift-nio.git") == 0);
    aember_json_free(nio);
    // A word of the name: swift-collections for "collections"
    aember_json_t *collections = ranked(&list, "Collections");
    CHECK(same(first_name(collections), "apple/swift-collections"));
    aember_json_free(collections);
    // An owner's packages after names
    aember_json_t *vapor = ranked(&list, "vapor");
    CHECK(same(first_name(vapor), "vapor/vapor"));
    aember_json_free(vapor);
    // owner/repository
    aember_json_t *algorithms = ranked(&list, "apple/swift-alg");
    CHECK(fields_are(algorithms, "name", (const char *[]){"apple/swift-algorithms", NULL}));
    aember_json_free(algorithms);
    aember_json_t *nothing = ranked(&list, "zzzz-nothing");
    CHECK(aember_json_count(nothing) == 0);
    aember_json_free(nothing);
    aember_strings_free(&list);

    aember_strings_t many;
    aember_strings_init(&many);
    for (int i = 0; i < 200; i++) {
        char url[64];
        snprintf(url, sizeof(url), "https://github.com/o/kit%d.git", i);
        aember_strings_add(&many, url);
    }
    aember_json_t *kits = ranked(&many, "kit");
    CHECK(aember_json_count(kits) == SWIFT_SEARCH_RESULT_LIMIT);
    CHECK(same(first_name(kits), "o/kit0"));
    aember_json_free(kits);
    aember_strings_free(&many);

    aember_strings_t none;
    aember_strings_init(&none);
    CHECK(!swift_parse_list("{\"not\": \"a list\"}", 17, &none));
    aember_strings_free(&none);
}

/// @brief A collection gives a package's details.
static void test_collection_gives_details(void) {
    aember_json_t *collection = fixture_json("spi-collection-vapor.json");
    swift_details_t details;
    CHECK(swift_collection_details("https://github.com/Vapor/vapor", collection, &details));
    CHECK(details.versions.count > 0 && same(details.versions.items[0], "5.0.0-beta.4"));
    CHECK(aember_strings_contains(&details.versions, "4.122.4"));
    CHECK(aember_strings_contains(&details.products, "Vapor"));
    CHECK(details.summary != NULL && details.summary[0] != '\0');
    swift_details_free(&details);
    CHECK(swift_collection_details("https://github.com/vapor/apns.git", collection, &details));
    CHECK(list_is(&details.products, (const char *[]){"VaporAPNS", NULL}));
    swift_details_free(&details);
    CHECK(!swift_collection_details("https://github.com/vapor/other.git", collection, &details));
    aember_json_free(collection);
}

// MARK: - Registries

/// @brief The project's registries over the user's; a scope's over the
/// default.
static void test_registry_configuration(void) {
    const char *home = "{\"registries\": {\"[default]\": {\"url\": \"https://user.test\"}, \"acme\": {\"url\": \"https://acme-user.test\"}, \"tools\": {\"url\": \"https://tools.test\"}}, \"version\": 1}";
    const char *project = "{\"registries\": {\"Acme\": {\"url\": \"https://acme.test/swift\"}}, \"version\": 1}";
    swiftpm_registries_t user;
    swiftpm_registries_t mine;
    swiftpm_registries_init(&user);
    swiftpm_registries_init(&mine);
    swiftpm_registries_parse(home, strlen(home), &user);
    swiftpm_registries_parse(project, strlen(project), &mine);
    // Only the project's: no default
    CHECK(swiftpm_registry_for(&mine, "other.thing") == NULL);
    CHECK(swiftpm_registry_for(&mine, "acme.Kit") != NULL);
    swiftpm_registries_over(&mine, &user);
    CHECK(!swiftpm_registries_empty(&user));
    CHECK(same(swiftpm_registry_for(&user, "acme.Kit"), "https://acme.test/swift"));
    CHECK(same(swiftpm_registry_for(&user, "tools.lint"), "https://tools.test"));
    CHECK(same(swiftpm_registry_for(&user, "other.thing"), "https://user.test"));
    swiftpm_registries_free(&user);
    swiftpm_registries_free(&mine);

    swiftpm_registries_t nonsense;
    swiftpm_registries_init(&nonsense);
    swiftpm_registries_parse("nonsense", 8, &nonsense);
    CHECK(swiftpm_registries_empty(&nonsense));
    swiftpm_registries_free(&nonsense);
}

/// @brief A registry's releases, without withdrawn ones, newest first.
static void test_registry_releases(void) {
    aember_json_t *answer = json("{\"releases\": {\"1.0.0\": {\"url\": \"x\"}, \"1.1.0\": {\"url\": \"y\"}, \"1.2.0\": {\"url\": \"z\", \"problem\": {\"status\": 410}}}}");
    aember_strings_t versions;
    aember_strings_init(&versions);
    CHECK(swift_parse_releases(answer, &versions));
    CHECK(list_is(&versions, (const char *[]){"1.1.0", "1.0.0", NULL}));
    aember_strings_free(&versions);
    aember_json_free(answer);
    aember_json_t *empty = json("{}");
    aember_strings_init(&versions);
    CHECK(!swift_parse_releases(empty, &versions));
    aember_strings_free(&versions);
    aember_json_free(empty);
}

/// @brief Registry pins say their registry.
static void test_registry_pins_say_their_registry(void) {
    const char *dump_text = "{\"name\": \"App\", \"dependencies\": [{\"registry\": [{\"identity\": \"acme.Kit\", \"requirement\": {\"range\": [{\"lowerBound\": \"1.0.0\", \"upperBound\": \"2.0.0\"}]}}]}], \"targets\": []}";
    swiftpm_dump_t dump;
    CHECK(swiftpm_parse_dump(dump_text, strlen(dump_text), "/work/App", &dump));
    const char *resolved = "{\"pins\": [{\"identity\": \"acme.kit\", \"kind\": \"registry\", \"location\": \"\", \"state\": {\"version\": \"1.1.0\"}}], \"version\": 2}";
    swiftpm_pins_t pins;
    CHECK(swiftpm_parse_resolved(resolved, strlen(resolved), &pins));
    swiftpm_registries_t registries;
    swiftpm_registries_init(&registries);
    const char *configuration = "{\"registries\": {\"acme\": {\"url\": \"https://registry.test/swift\"}}, \"version\": 1}";
    swiftpm_registries_parse(configuration, strlen(configuration), &registries);
    aember_strings_t checked_out;
    aember_strings_init(&checked_out);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    swiftpm_write_graph(&dump, &pins, NULL, "/nonexistent", &checked_out, &registries, &writer);
    aember_json_t *graph = written(&writer);
    const aember_json_t *source = aember_json_get(find_by(aember_json_get(graph, "packages"), "id", "acme.kit"), "source");
    CHECK(same(aember_json_get_string(source, "type"), "registry"));
    CHECK(same(aember_json_get_string(source, "value"), "https://registry.test/swift"));
    CHECK(same(aember_json_get_string(aember_json_at(aember_json_get(graph, "dependencies"), 0), "resolvedID"), "acme.kit"));
    aember_json_free(graph);
    aember_strings_free(&checked_out);
    swiftpm_registries_free(&registries);
    swiftpm_pins_free(&pins);
    swiftpm_dump_free(&dump);
}

/// @brief dump-package lists the targets a product can be added to.
static void test_dump_lists_targets(void) {
    size_t length = 0;
    char *text = read_fixture("swiftpm-dump-app.json", &length);
    swiftpm_dump_t dump;
    CHECK(swiftpm_parse_dump(text, length, "/work/app", &dump));
    free(text);
    CHECK(list_is(&dump.targets, (const char *[]){"App", "AppTests", NULL}));
    aember_strings_t checked_out;
    aember_strings_init(&checked_out);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    swiftpm_write_graph(&dump, NULL, NULL, "/nonexistent", &checked_out, NULL, &writer);
    aember_json_t *graph = written(&writer);
    CHECK(strings_are(aember_json_get(graph, "targets"), (const char *[]){"App", "AppTests", NULL}));
    aember_json_free(graph);
    aember_strings_free(&checked_out);
    swiftpm_dump_free(&dump);

    const char *plugins_text = "{\"name\": \"P\", \"dependencies\": [], \"targets\": [{\"name\": \"Lib\", \"type\": \"regular\"}, {\"name\": \"Gen\", \"type\": \"plugin\"}, {\"name\": \"Sys\", \"type\": \"system\"}, {\"name\": \"Tool\", \"type\": \"executable\"}]}";
    swiftpm_dump_t plugins;
    CHECK(swiftpm_parse_dump(plugins_text, strlen(plugins_text), "/work", &plugins));
    CHECK(list_is(&plugins.targets, (const char *[]){"Lib", "Tool", NULL}));
    swiftpm_dump_free(&plugins);
}

// MARK: - Checks

/// @brief The update swift-nio's tags give, and none for an up-to-date
/// package.
static void test_check_updates(void) {
    aember_strings_t versions;
    aember_strings_init(&versions);
    swift_git_tags("abc\trefs/tags/2.70.0\nabc\trefs/tags/2.72.0\nabc\trefs/tags/3.0.0\nabc\trefs/tags/3.1.0-beta.1", &versions);
    aember_json_t *rule = json("{\"type\": \"upToNextMajor\", \"value\": \"2.65.0\"}");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    CHECK(swift_write_update("swift-nio", "2.70.0", aember_strings_list(&versions), versions.count, rule, &writer));
    aember_json_t *update = written(&writer);
    CHECK(same(aember_json_get_string(update, "packageID"), "swift-nio"));
    CHECK(same(aember_json_get_string(update, "current"), "2.70.0"));
    CHECK(same(aember_json_get_string(update, "compatible"), "2.72.0"));
    CHECK(same(aember_json_get_string(update, "latest"), "3.0.0"));
    aember_json_free(update);
    aember_json_free(rule);
    aember_strings_free(&versions);

    aember_strings_t atomics;
    aember_strings_init(&atomics);
    swift_git_tags("abc\trefs/tags/1.2.0\n", &atomics);
    aember_json_writer_init(&writer);
    CHECK(!swift_write_update("swift-atomics", "1.2.0", aember_strings_list(&atomics), atomics.count, NULL, &writer));
    aember_json_writer_free(&writer);
    aember_strings_free(&atomics);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_tags_become_versions();
    test_owners_and_repositories();
    test_urls_are_results_of_their_own();
    test_list_ranks_names_first();
    test_collection_gives_details();
    test_registry_configuration();
    test_registry_releases();
    test_registry_pins_say_their_registry();
    test_dump_lists_targets();
    test_check_updates();
    return finish("swift_package_search_test");
}
