/**
    @file node_version_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for node_version.c: version order, npm ranges and updates.
    @details
    The SDK's PackageVersion, NPMVersionRange and PackageUpdate are tested
    in the SDK; these are the cases the pack's checks lean on, so the
    port's copy of them is checked where the pack uses it.
*/

#include "node_version.h"
#include "test_support.h"

/// @brief Whether a range allows a version.
static bool allows(const char *range, const char *version) {
    node_range_t *parsed = node_range_parse(range);
    bool allowed = parsed != NULL && node_range_allows(parsed, version);
    node_range_free(parsed);
    return allowed;
}

/// @brief Versions ordered newest first, without repeats.
static void test_order(void) {
    CHECK(node_version_is_older("1.2.3", "1.10.0"));
    CHECK(node_version_is_older("1.0.0-beta.2", "1.0.0-beta.10"));
    CHECK(node_version_is_older("1.0.0-alpha", "1.0.0"));
    CHECK(node_version_is_older("1.0.0-alpha.1", "1.0.0-alpha.beta"));
    CHECK(!node_version_is_older("2.0.0", "2.0.0"));
    CHECK(node_version_is_release("1.2.3"));
    CHECK(!node_version_is_release("1.2.3-rc.1"));
    aember_strings_t versions;
    aember_strings_init(&versions);
    const char *const input[] = {"1.0.0", "3.0.0-beta.1", "2.0.0", "1.0.0", "10.0.0", NULL};
    for (size_t i = 0; input[i] != NULL; i++) {
        aember_strings_add(&versions, input[i]);
    }
    CHECK(node_version_newest_first(&versions));
    CHECK(list_is(&versions, (const char *const[]){"10.0.0", "3.0.0-beta.1", "2.0.0", "1.0.0", NULL}));
    aember_strings_free(&versions);
}

/// @brief npm's range forms.
static void test_ranges(void) {
    CHECK(allows("^19.0.0", "19.3.0"));
    CHECK(!allows("^19.0.0", "20.0.0"));
    CHECK(!allows("^19.0.0", "20.0.0-rc.1"));
    CHECK(allows("^0.2.3", "0.2.9"));
    CHECK(!allows("^0.2.3", "0.3.0"));
    CHECK(allows("~1.2.0", "1.2.9"));
    CHECK(!allows("~1.2.0", "1.3.0"));
    CHECK(allows(">=1 <2", "1.9.9"));
    CHECK(!allows(">=1 <2", "2.0.0"));
    CHECK(allows("1.x || 3", "3.4.0"));
    CHECK(!allows("1.x || 3", "2.0.0"));
    CHECK(allows("1 - 2", "2.9.0"));
    CHECK(allows("*", "5.0.0"));
    CHECK(allows("4.17.15", "4.17.15"));
    CHECK(!allows("4.17.15", "4.17.21"));
    CHECK(node_range_is_valid("^1.2.0"));
    // "latest" allows every release, as the Swift range does
    CHECK(node_range_is_valid("latest"));
    CHECK(!node_range_is_valid("next"));
    CHECK(!node_range_is_valid("file:../kit"));
    CHECK(!node_range_is_valid("github:a/b"));
}

/// @brief Updates from a package's versions and its rule.
static void test_updates(void) {
    aember_strings_t versions;
    aember_strings_init(&versions);
    const char *const input[] = {"19.2.4", "19.2.5", "20.1.0", "21.0.0-rc.1", NULL};
    for (size_t i = 0; input[i] != NULL; i++) {
        aember_strings_add(&versions, input[i]);
    }
    aember_json_t *rule = json("{\"type\": \"requirement\", \"value\": \"^19.0.0\"}");
    node_update_t update;
    CHECK(node_update_from("19.2.4", &versions, "20.1.0", rule, &update));
    CHECK(same(update.compatible, "19.2.5"));
    CHECK(same(update.latest, "20.1.0"));
    free(update.compatible);
    free(update.latest);
    // Without the latest tag, the newest release
    CHECK(node_update_from("19.2.4", &versions, NULL, NULL, &update));
    CHECK(update.compatible == NULL);
    CHECK(same(update.latest, "20.1.0"));
    free(update.compatible);
    free(update.latest);
    // A rule outside of which the current version is
    aember_json_t *outside = json("{\"type\": \"requirement\", \"value\": \"4.17.15\"}");
    CHECK(node_rule_allows(outside, "4.17.15") == 1);
    CHECK(node_rule_allows(outside, "4.17.21") == 0);
    // Nothing newer
    CHECK(!node_update_from("20.1.0", &versions, "20.1.0", rule, &update));
    aember_json_t *major = json("{\"type\": \"upToNextMajor\", \"value\": \"19.0.0\"}");
    CHECK(node_rule_allows(major, "19.9.0") == 1);
    CHECK(node_rule_allows(major, "20.0.0") == 0);
    aember_json_t *branch = json("{\"type\": \"branch\", \"value\": \"main\"}");
    CHECK(node_rule_allows(branch, "1.0.0") == -1);
    aember_json_free(branch);
    aember_json_free(major);
    aember_json_free(outside);
    aember_json_free(rule);
    aember_strings_free(&versions);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_order();
    test_ranges();
    test_updates();
    return finish("node_version_test");
}
