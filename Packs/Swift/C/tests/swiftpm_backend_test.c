/**
    @file swiftpm_backend_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for swiftpm_backend.c's reading of Swift packages'
    dependencies.
    @details
    The cases of the Swift pack's SwiftPMBackendTests that need no host,
    with the same fixtures: dump-package's dependency forms as rules,
    Package.resolved versions 1, 2 and 3, show-dependencies' tree, the
    graph from pins alone, with the tree and for path dependencies only,
    finding a dependency's declaration in Package.swift, string literals
    and identities. The graph's helpers the Swift tests used (package,
    children, requiredBy) are written here over the graph's JSON. Reading
    the graph through the host is in swift_pack_test.c.
*/

#define _POSIX_C_SOURCE 200809L

#include "swiftpm_backend.h"
#include "swift_common.h"
#include "test_support.h"

static const char folder[] = "/work/Forms";

// MARK: - Helpers

/// @brief Reads a dump-package fixture.
static void dump_of(const char *fixture, const char *manifest_folder, swiftpm_dump_t *dump) {
    size_t length = 0;
    char *text = read_fixture(fixture, &length);
    CHECK(swiftpm_parse_dump(text, length, manifest_folder, dump));
    free(text);
}

/// @brief Reads a Package.resolved fixture.
static void pins_of(const char *fixture, swiftpm_pins_t *pins) {
    size_t length = 0;
    char *text = read_fixture(fixture, &length);
    CHECK(swiftpm_parse_resolved(text, length, pins));
    free(text);
}

/// @brief Reads the show-dependencies fixture.
static void tree_of(swiftpm_node_t *tree) {
    size_t length = 0;
    char *text = read_fixture("swiftpm-show-dependencies.json", &length);
    CHECK(swiftpm_parse_show_dependencies(text, length, tree));
    free(text);
}

/// @brief Whether a rule is the expected one.
static bool rule_is(const swiftpm_rule_t *rule, const char *type, const char *value, const char *upper) {
    return same(rule->type, type) && same(rule->value, value) && (upper == NULL ? rule->upper == NULL : same(rule->upper, upper));
}

/// @brief The graph's JSON.
static aember_json_t *graph_of(const swiftpm_dump_t *dump, const swiftpm_pins_t *pins, const swiftpm_node_t *tree) {
    aember_strings_t checked_out;
    aember_strings_init(&checked_out);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    swiftpm_write_graph(dump, pins, tree, "/nonexistent", &checked_out, NULL, &writer);
    aember_strings_free(&checked_out);
    aember_json_t *graph = written(&writer);
    CHECK(graph != NULL);
    return graph;
}

/// @brief A graph's package of an id, or NULL.
static const aember_json_t *package(const aember_json_t *graph, const char *id) {
    return find_by(aember_json_get(graph, "packages"), "id", id);
}

/// @brief Whether a package's source is a type and value (NULL for none).
static bool source_is(const aember_json_t *graph, const char *id, const char *type, const char *value) {
    const aember_json_t *source = aember_json_get(package(graph, id), "source");
    const char *found = aember_json_get_string(source, "value");
    return same(aember_json_get_string(source, "type"), type) && (value == NULL ? found == NULL : same(found, value));
}

/// @brief Whether a graph's packages other than direct dependencies are
/// none.
static bool no_indirect_packages(const aember_json_t *graph) {
    const aember_json_t *packages = aember_json_get(graph, "packages");
    const aember_json_t *direct = aember_json_get(graph, "dependencies");
    for (size_t i = 0; i < aember_json_count(packages); i++) {
        if (find_by(direct, "resolvedID", aember_json_get_string(aember_json_at(packages, i), "id")) == NULL) {
            return false;
        }
    }
    return true;
}

/// @brief Whether what requires a package is exactly the NULL-ended
/// names: the root, when a direct dependency, then packages in order.
static bool required_by(const aember_json_t *graph, const char *id, const char *const *expected) {
    const char *found[16];
    size_t count = 0;
    if (find_by(aember_json_get(graph, "dependencies"), "resolvedID", id) != NULL) {
        found[count++] = aember_json_get_string(graph, "rootName");
    }
    const aember_json_t *packages = aember_json_get(graph, "packages");
    for (size_t i = 0; i < aember_json_count(packages) && count < 16; i++) {
        const aember_json_t *dependencies = aember_json_get(aember_json_at(packages, i), "dependencies");
        for (size_t j = 0; j < aember_json_count(dependencies); j++) {
            if (same(aember_json_string(aember_json_at(dependencies, j)), id)) {
                found[count++] = aember_json_get_string(aember_json_at(packages, i), "id");
                break;
            }
        }
    }
    size_t expected_count = 0;
    while (expected[expected_count] != NULL) {
        expected_count++;
    }
    if (count != expected_count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!same(found[i], expected[i])) {
            return false;
        }
    }
    return true;
}

// MARK: - Tests

/// @brief dump-package's every dependency form.
static void test_dump_reads_every_form(void) {
    swiftpm_dump_t dump;
    dump_of("swiftpm-dump-forms.json", folder, &dump);
    CHECK(same(dump.name, "Forms"));
    static const char *const names[] = {"swift-collections", "swift-nio", "swift-argument-parser", "swift-algorithms", "swift-atomics", "swift-numerics", "mona.LinkedList", "leaf"};
    CHECK(dump.count == 8);
    for (size_t i = 0; i < dump.count && i < 8; i++) {
        CHECK(same(dump.dependencies[i].name, names[i]));
    }
    if (dump.count == 8) {
        CHECK(rule_is(&dump.dependencies[0].rule, "upToNextMajor", "1.1.0", NULL));
        CHECK(rule_is(&dump.dependencies[1].rule, "upToNextMinor", "2.65.0", NULL));
        CHECK(rule_is(&dump.dependencies[2].rule, "exact", "1.5.0", NULL));
        CHECK(rule_is(&dump.dependencies[3].rule, "branch", "main", NULL));
        CHECK(rule_is(&dump.dependencies[4].rule, "revision", "abcdef0123456789abcdef0123456789abcdef01", NULL));
        CHECK(rule_is(&dump.dependencies[5].rule, "range", "1.0.0", "1.2.0"));
        CHECK(rule_is(&dump.dependencies[6].rule, "upToNextMajor", "1.2.0", NULL));
        CHECK(rule_is(&dump.dependencies[7].rule, "path", "../Leaf", NULL));
        CHECK(same(dump.dependencies[0].location, "https://github.com/apple/swift-collections.git"));
        CHECK(same(dump.dependencies[6].location, "mona.LinkedList"));
        CHECK(same(dump.dependencies[7].location, "/work/Leaf"));
    }
    swiftpm_dump_free(&dump);
}

/// @brief Other JSON isn't a dump.
static void test_dump_rejects_other_json(void) {
    swiftpm_dump_t dump;
    CHECK(!swiftpm_parse_dump("{\"x\": 1}", 8, folder, &dump));
    CHECK(!swiftpm_parse_dump("not json", 8, folder, &dump));
}

/// @brief The next major and minor versions.
static void test_next_versions(void) {
    char *major = swiftpm_next_version("1.2.3", true);
    char *minor = swiftpm_next_version("1.2.3", false);
    char *none = swiftpm_next_version("main", true);
    CHECK(same(major, "2.0.0"));
    CHECK(same(minor, "1.3.0"));
    CHECK(none == NULL);
    free(major);
    free(minor);
    free(none);
}

/// @brief Package.resolved version 3: version, branch and registry pins.
static void test_resolved_version_3(void) {
    swiftpm_pins_t pins;
    pins_of("swiftpm-resolved-forms.json", &pins);
    CHECK(pins.count == 3);
    if (pins.count == 3) {
        CHECK(same(pins.items[0].identity, "mona.linkedlist"));
        CHECK(same(pins.items[1].identity, "swift-algorithms"));
        CHECK(same(pins.items[2].identity, "swift-collections"));
        CHECK(same(pins.items[0].kind, "registry"));
        CHECK(same(pins.items[0].version, "1.2.3"));
        CHECK(same(pins.items[1].branch, "main"));
        CHECK(pins.items[1].version == NULL);
        CHECK(same(pins.items[2].version, "1.1.4"));
    }
    swiftpm_pins_free(&pins);
    swiftpm_pins_t real;
    pins_of("swiftpm-resolved-v3.json", &real);
    CHECK(real.count > 0);
    for (size_t i = 0; i < real.count; i++) {
        CHECK(same(real.items[i].kind, "remoteSourceControl") && real.items[i].version != NULL);
    }
    swiftpm_pins_free(&real);
}

/// @brief Package.resolved version 2.
static void test_resolved_version_2(void) {
    swiftpm_pins_t pins;
    pins_of("swiftpm-resolved-v2.json", &pins);
    CHECK(pins.count == 1);
    if (pins.count == 1) {
        const swiftpm_pin_t *pin = &pins.items[0];
        CHECK(same(pin->identity, "tree-sitter"));
        CHECK(same(pin->kind, "remoteSourceControl"));
        CHECK(same(pin->location, "https://github.com/tree-sitter/tree-sitter"));
        CHECK(same(pin->version, "0.25.10"));
        CHECK(same(pin->revision, "da6fe9beb4f7f67beb75914ca8e0d48ae48d6406"));
        CHECK(pin->branch == NULL);
    }
    swiftpm_pins_free(&pins);
}

/// @brief Package.resolved version 1.
static void test_resolved_version_1(void) {
    swiftpm_pins_t pins;
    pins_of("swiftpm-resolved-v1.json", &pins);
    CHECK(pins.count == 1 && same(pins.items[0].identity, "swift-argument-parser"));
    CHECK(pins.count == 1 && same(pins.items[0].version, "1.0.2"));
    swiftpm_pins_free(&pins);
    CHECK(!swiftpm_parse_resolved("{}", 2, &pins));
}

/// @brief show-dependencies' tree.
static void test_show_dependencies_tree(void) {
    swiftpm_node_t tree;
    tree_of(&tree);
    CHECK(same(tree.identity, "app"));
    CHECK(tree.count == 2);
    if (tree.count == 2) {
        CHECK(same(tree.dependencies[0].identity, "mid"));
        CHECK(same(tree.dependencies[1].identity, "leaf"));
        CHECK(tree.dependencies[0].count == 1 && same(tree.dependencies[0].dependencies[0].identity, "leaf"));
        CHECK(same(tree.dependencies[0].path, "/work/Mid"));
    }
    swiftpm_node_free(&tree);
}

/// @brief The graph from pins alone.
static void test_graph_from_pins_alone(void) {
    swiftpm_dump_t dump;
    dump_of("swiftpm-dump-forms.json", folder, &dump);
    swiftpm_pins_t pins;
    pins_of("swiftpm-resolved-forms.json", &pins);
    aember_json_t *graph = graph_of(&dump, &pins, NULL);
    CHECK(aember_json_bool(aember_json_get(graph, "isResolved"), false));
    CHECK(!aember_json_bool(aember_json_get(graph, "hasEdges"), true));
    // Collections, algorithms and the registry package pinned (its
    // identity in another case), the leaf by path; the rest aren't in
    // this Package.resolved
    CHECK(fields_are(aember_json_get(graph, "dependencies"), "resolvedID", (const char *[]){"swift-collections", "(null)", "(null)", "swift-algorithms", "(null)", "(null)", "mona.linkedlist", "leaf", NULL}));
    CHECK(source_is(graph, "leaf", "path", "/work/Leaf"));
    CHECK(source_is(graph, "swift-collections", "git", "https://github.com/apple/swift-collections.git"));
    CHECK(source_is(graph, "mona.linkedlist", "registry", NULL));
    CHECK(no_indirect_packages(graph));
    aember_json_free(graph);
    swiftpm_pins_free(&pins);
    swiftpm_dump_free(&dump);
}

/// @brief The graph with show-dependencies' tree.
static void test_graph_with_the_tree(void) {
    swiftpm_dump_t dump;
    dump_of("swiftpm-dump-app.json", "/work/App", &dump);
    swiftpm_node_t tree;
    tree_of(&tree);
    aember_json_t *graph = graph_of(&dump, NULL, &tree);
    CHECK(aember_json_bool(aember_json_get(graph, "isResolved"), false));
    CHECK(aember_json_bool(aember_json_get(graph, "hasEdges"), false));
    const aember_json_t *dependencies = aember_json_get(graph, "dependencies");
    CHECK(aember_json_count(dependencies) == 2);
    CHECK(same(aember_json_get_string(aember_json_get(aember_json_at(dependencies, 0), "rule"), "type"), "path"));
    CHECK(same(aember_json_get_string(aember_json_get(aember_json_at(dependencies, 0), "rule"), "value"), "../Mid"));
    CHECK(same(aember_json_get_string(aember_json_get(aember_json_at(dependencies, 1), "rule"), "value"), "../Leaf"));
    CHECK(fields_are(dependencies, "resolvedID", (const char *[]){"mid", "leaf", NULL}));
    CHECK(strings_are(aember_json_get(package(graph, "mid"), "dependencies"), (const char *[]){"leaf", NULL}));
    CHECK(required_by(graph, "leaf", (const char *[]){"App", "mid", NULL}));
    CHECK(same(aember_json_get_string(package(graph, "mid"), "checkout"), "/work/Mid"));
    aember_json_free(graph);
    swiftpm_node_free(&tree);
    swiftpm_dump_free(&dump);
}

/// @brief Path dependencies need no Package.resolved.
static void test_path_dependencies_need_no_resolved_file(void) {
    swiftpm_dump_t dump;
    dump_of("swiftpm-dump-app.json", "/work/App", &dump);
    aember_json_t *graph = graph_of(&dump, NULL, NULL);
    CHECK(aember_json_bool(aember_json_get(graph, "isResolved"), false));
    const aember_json_t *dependencies = aember_json_get(graph, "dependencies");
    for (size_t i = 0; i < aember_json_count(dependencies); i++) {
        CHECK(aember_json_get_string(aember_json_at(dependencies, i), "resolvedID") != NULL);
    }
    aember_json_free(graph);
    swiftpm_dump_free(&dump);
    swiftpm_dump_t forms;
    dump_of("swiftpm-dump-forms.json", folder, &forms);
    graph = graph_of(&forms, NULL, NULL);
    CHECK(!aember_json_bool(aember_json_get(graph, "isResolved"), true));
    aember_json_free(graph);
    swiftpm_dump_free(&forms);
}

static const char manifest[] = "// swift-tools-version: 6.0\nimport PackageDescription\nlet package = Package(\n    name: \"Forms\",\n    dependencies: [\n        // .package(url: \"https://github.com/apple/swift-nio\", from: \"2.0.0\"),\n        .package(url: \"https://github.com/apple/swift-collections.git\", from: \"1.1.0\"),\n        .package(\n            url: \"https://github.com/apple/swift-nio\",\n            .upToNextMinor(from: \"2.65.0\")\n        ),\n        .package(id: \"mona.LinkedList\", from: \"1.2.0\"),\n        .package(path: \"../Leaf\"),\n    ],\n    targets: [.target(name: \"Forms\")]\n)";

/// @brief A dependency's declaration line.
static long line_of(const swiftpm_dump_t *dump, const char *name) {
    for (size_t i = 0; i < dump->count; i++) {
        const swiftpm_dependency_t *dependency = &dump->dependencies[i];
        if (same(dependency->name, name)) {
            return swiftpm_declaration_line(dependency->location, same(dependency->rule.type, "path"), manifest, folder);
        }
    }
    return -1;
}

/// @brief The declaration found by URL, registry identity and path.
static void test_declaration_by_url_identity_and_path(void) {
    swiftpm_dump_t dump;
    dump_of("swiftpm-dump-forms.json", folder, &dump);
    CHECK(line_of(&dump, "swift-collections") == 7);
    CHECK(line_of(&dump, "swift-nio") == 9);
    CHECK(line_of(&dump, "mona.LinkedList") == 12);
    CHECK(line_of(&dump, "leaf") == 13);
    CHECK(line_of(&dump, "swift-algorithms") == 0);
    swiftpm_dump_free(&dump);
}

/// @brief Whether a line's string literals are the NULL-ended ones.
static bool literals_are(const char *line, const char *const *expected) {
    aember_strings_t literals;
    aember_strings_init(&literals);
    swiftpm_string_literals(line, strlen(line), &literals);
    size_t count = 0;
    while (expected[count] != NULL) {
        count++;
    }
    bool equal = literals.count == count;
    for (size_t i = 0; equal && i < count; i++) {
        equal = same(literals.items[i], expected[i]);
    }
    aember_strings_free(&literals);
    return equal;
}

/// @brief String literals skip escapes and line comments.
static void test_string_literals_skip_escapes(void) {
    CHECK(literals_are("a \"one\" b \"t\\\"wo\" c", (const char *[]){"one", "t\"wo", NULL}));
    CHECK(literals_are("none", (const char *[]){NULL}));
    CHECK(literals_are("\"https://a/b\" // \"comment\"", (const char *[]){"https://a/b", NULL}));
    CHECK(literals_are("// .package(url: \"x\")", (const char *[]){NULL}));
}

/// @brief A location's identity.
static void test_identity_of_location(void) {
    char *nio = sw_package_identity("https://github.com/Apple/Swift-NIO.git");
    char *leaf = sw_package_identity("/work/Leaf");
    CHECK(same(nio, "swift-nio"));
    CHECK(same(leaf, "leaf"));
    free(nio);
    free(leaf);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_dump_reads_every_form();
    test_dump_rejects_other_json();
    test_next_versions();
    test_resolved_version_3();
    test_resolved_version_2();
    test_resolved_version_1();
    test_show_dependencies_tree();
    test_graph_from_pins_alone();
    test_graph_with_the_tree();
    test_path_dependencies_need_no_resolved_file();
    test_declaration_by_url_identity_and_path();
    test_string_literals_skip_escapes();
    test_identity_of_location();
    return finish("swiftpm_backend_test");
}
