/**
    @file swiftpm_manifest_editor_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for swiftpm_manifest_editor.c, which removes dependencies
    from Package.swift.
    @details
    The cases of the Swift pack's SwiftPMManifestEditorTests, with the same
    manifests: removing a URL, path or registry dependency with its
    products' uses, a rule change that removes only the declaration, an
    element in the middle of a line, a target's own name kept, a computed
    list, a product outside an array and an unknown dependency refused, and
    merging and applying ranges. The manifests are parsed with the pack's
    grammar.
*/

#define _POSIX_C_SOURCE 200809L

#include "swiftpm_manifest_editor.h"
#include "test_support.h"

static const char folder[] = "/work/App";

static const char manifest[] = "// swift-tools-version: 5.9\nimport PackageDescription\n\nlet package = Package(\n    name: \"App\",\n    dependencies: [\n        .package(url: \"https://github.com/apple/swift-nio.git\", from: \"2.65.0\"), // nio\n        .package(path: \"../Kit\"),\n        .package(id: \"scope.name\", exact: \"1.0.0\")\n    ],\n    targets: [\n        .target(name: \"App\", dependencies: [\n            .product(name: \"NIO\", package: \"swift-nio\"),\n            \"Kit\",\n            .product(name: \"Name\", package: \"scope.name\"),\n        ]),\n        .testTarget(name: \"AppTests\", dependencies: [\"App\", .product(name: \"NIOCore\", package: \"swift-nio\")]),\n    ]\n)\n";

static const swiftpm_removal_t nio = {"swift-nio", "https://github.com/apple/swift-nio.git", false};
static const swiftpm_removal_t kit = {"kit", "/work/Kit", true};
static const swiftpm_removal_t registry = {"scope.name", "scope.name", false};

/// @brief The text without a dependency, or NULL.
static char *removing(const swiftpm_removal_t *dependency, const char *text, bool products) {
    return swiftpm_manifest_removing(dependency, text, strlen(text), folder, products);
}

/// @brief Removes a URL dependency and its products.
static void test_removes_url_dependency_and_its_products(void) {
    char *result = removing(&nio, manifest, true);
    CHECK(same(result, "// swift-tools-version: 5.9\nimport PackageDescription\n\nlet package = Package(\n    name: \"App\",\n    dependencies: [\n        .package(path: \"../Kit\"),\n        .package(id: \"scope.name\", exact: \"1.0.0\")\n    ],\n    targets: [\n        .target(name: \"App\", dependencies: [\n            \"Kit\",\n            .product(name: \"Name\", package: \"scope.name\"),\n        ]),\n        .testTarget(name: \"AppTests\", dependencies: [\"App\"]),\n    ]\n)\n"));
    free(result);
}

/// @brief Removes a path dependency and its bare name.
static void test_removes_path_dependency_and_its_bare_name(void) {
    char *result = removing(&kit, manifest, true);
    CHECK(result != NULL);
    if (result != NULL) {
        CHECK(strstr(result, "../Kit") == NULL);
        CHECK(strstr(result, "\"Kit\"") == NULL);
        CHECK(strstr(result, ".product(name: \"NIO\", package: \"swift-nio\"),") != NULL);
        // The target named App keeps its bare "App" dependency
        CHECK(strstr(result, "dependencies: [\"App\", .product") != NULL);
    }
    free(result);
}

/// @brief A registry dependency, last in its list, takes the comma
/// before it.
static void test_removes_registry_dependency_taking_the_comma_before(void) {
    char *result = removing(&registry, manifest, true);
    CHECK(result != NULL);
    if (result != NULL) {
        CHECK(strstr(result, "        .package(path: \"../Kit\")\n    ],\n") != NULL);
        CHECK(strstr(result, "scope.name") == NULL);
    }
    free(result);
}

/// @brief A rule change removes the declaration only.
static void test_rule_change_removes_the_declaration_only(void) {
    char *result = removing(&nio, manifest, false);
    CHECK(result != NULL);
    if (result != NULL) {
        CHECK(strstr(result, "swift-nio.git") == NULL);
        CHECK(strstr(result, ".product(name: \"NIO\", package: \"swift-nio\")") != NULL);
    }
    free(result);
}

/// @brief An element in the middle of a line takes the space after its
/// comma.
static void test_mid_line_element_takes_the_space_after_its_comma(void) {
    const char *text = "let package = Package(\n    name: \"A\",\n    dependencies: [.package(url: \"https://x/a.git\", from: \"1.0.0\"), .package(url: \"https://x/b.git\", from: \"1.0.0\")]\n)";
    const swiftpm_removal_t a = {"a", "https://x/a.git", false};
    char *result = removing(&a, text, true);
    CHECK(result != NULL && strstr(result, "dependencies: [.package(url: \"https://x/b.git\", from: \"1.0.0\")]") != NULL);
    free(result);
}

/// @brief The bare name of a target is kept.
static void test_bare_name_of_a_target_is_kept(void) {
    const char *text = "let package = Package(\n    name: \"A\",\n    dependencies: [\n        .package(path: \"../Kit\"),\n    ],\n    targets: [\n        .target(name: \"Kit\"),\n        .target(name: \"A\", dependencies: [\"Kit\"]),\n    ]\n)";
    char *result = removing(&kit, text, true);
    CHECK(result != NULL);
    if (result != NULL) {
        CHECK(strstr(result, "dependencies: [\"Kit\"]") != NULL);
        CHECK(strstr(result, "../Kit") == NULL);
    }
    free(result);
}

/// @brief A computed list is refused.
static void test_computed_list_is_refused(void) {
    const char *text = "let deps: [Package.Dependency] = [.package(url: \"https://github.com/apple/swift-nio.git\", from: \"2.65.0\")]\nlet package = Package(name: \"A\", dependencies: deps)";
    char *result = removing(&nio, text, true);
    CHECK(result == NULL);
    free(result);
}

/// @brief A product outside an array is refused, unless only the
/// declaration goes.
static void test_product_outside_an_array_is_refused(void) {
    const char *text = "var uses: [Target.Dependency] = []\nuses.append(.product(name: \"NIO\", package: \"swift-nio\"))\nlet package = Package(\n    name: \"A\",\n    dependencies: [\n        .package(url: \"https://github.com/apple/swift-nio.git\", from: \"2.65.0\"),\n    ],\n    targets: [.target(name: \"A\", dependencies: uses)]\n)";
    char *result = removing(&nio, text, true);
    CHECK(result == NULL);
    free(result);
    // A rule change doesn't touch the products, so it can go ahead
    result = removing(&nio, text, false);
    CHECK(result != NULL);
    free(result);
}

/// @brief An unknown dependency is refused.
static void test_unknown_dependency_is_refused(void) {
    const swiftpm_removal_t other = {"other", "https://x/other.git", false};
    char *result = removing(&other, manifest, true);
    CHECK(result == NULL);
    free(result);
}

/// @brief Merging joins overlapping ranges; applying deletes them.
static void test_merged_joins_overlapping_ranges(void) {
    swiftpm_ranges_t ranges;
    memset(&ranges, 0, sizeof(ranges));
    swiftpm_ranges_add(&ranges, 10, 15);
    swiftpm_ranges_add(&ranges, 0, 3);
    swiftpm_ranges_add(&ranges, 12, 18);
    swiftpm_ranges_merge(&ranges);
    CHECK(ranges.count == 2);
    CHECK(ranges.count == 2 && ranges.items[0].start == 0 && ranges.items[0].end == 3 && ranges.items[1].start == 10 && ranges.items[1].end == 18);
    const char *text = "abcdefghijklmnopqrstu";
    char *applied = swiftpm_ranges_apply(&ranges, text, strlen(text));
    CHECK(same(applied, "defghijstu"));
    free(applied);
    swiftpm_ranges_free(&ranges);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_removes_url_dependency_and_its_products();
    test_removes_path_dependency_and_its_bare_name();
    test_removes_registry_dependency_taking_the_comma_before();
    test_rule_change_removes_the_declaration_only();
    test_mid_line_element_takes_the_space_after_its_comma();
    test_bare_name_of_a_target_is_kept();
    test_computed_list_is_refused();
    test_product_outside_an_array_is_refused();
    test_unknown_dependency_is_refused();
    test_merged_joins_overlapping_ranges();
    return finish("swiftpm_manifest_editor_test");
}
