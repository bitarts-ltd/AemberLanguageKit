/**
    @file swiftpm_command_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for swiftpm_command(), the commands that change a Swift
    package's dependencies.
    @details
    The cases of the Swift pack's SwiftPMCommandTests: adding by URL with
    each rule, by path and registry identity with products, refusing what
    can't be added, updating and resolving, removing by editing the
    manifest, a computed list refused as not written literally, a rule
    change that removes the declaration and adds it again (a registry
    keeping its type), source types, and option-like values refused. The
    Swift backend's capabilities have no place in the ABI, so they aren't
    tested.
*/

#define _POSIX_C_SOURCE 200809L

#include "swiftpm_backend.h"
#include "test_support.h"

static const char folder[] = "/work/App";

static const char manifest[] = "let package = Package(\n    name: \"App\",\n    dependencies: [\n        .package(url: \"https://github.com/apple/swift-nio.git\", from: \"2.65.0\"),\n    ],\n    targets: [\n        .target(name: \"App\", dependencies: [.product(name: \"NIO\", package: \"swift-nio\")]),\n    ]\n)";

static const char graph[] = "{\"rootName\": \"App\", \"dependencies\": [{\"name\": \"swift-nio\", \"rule\": {\"type\": \"upToNextMajor\", \"value\": \"2.65.0\"}, \"kind\": \"normal\", \"location\": \"https://github.com/apple/swift-nio.git\"}, {\"name\": \"kit\", \"rule\": {\"type\": \"path\", \"value\": \"../Kit\"}, \"kind\": \"normal\", \"location\": \"/work/Kit\"}], \"packages\": []}";

/// @brief The command for a change, or the error.
/// @param change The change's JSON
/// @param graph_json The graph's JSON
/// @param text The manifest's text
/// @param status Set to what swiftpm_command() returned
/// @return The command or the error, to free
static aember_json_t *command_for(const char *change, const char *graph_json, const char *text, aember_status_t *status) {
    aember_json_writer_t input_writer;
    aember_json_writer_init(&input_writer);
    aember_json_begin_object(&input_writer);
    aember_json_field_string(&input_writer, "manifest", "/work/App/Package.swift");
    aember_json_key(&input_writer, "change");
    aember_json_t *change_json = json(change);
    aember_json_value(&input_writer, change_json);
    aember_json_free(change_json);
    aember_json_key(&input_writer, "graph");
    aember_json_t *graph_value = json(graph_json);
    aember_json_value(&input_writer, graph_value);
    aember_json_free(graph_value);
    aember_json_field_string(&input_writer, "manifestText", text);
    aember_json_end_object(&input_writer);
    aember_json_t *input = written(&input_writer);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    *status = swiftpm_command(input, folder, &writer);
    aember_json_free(input);
    return written(&writer);
}

/// @brief Whether a command's step at an index runs swift with the
/// NULL-ended arguments.
static bool step_is(const aember_json_t *command, size_t index, const char *const *arguments) {
    const aember_json_t *step = aember_json_at(aember_json_get(command, "steps"), index);
    return same(aember_json_get_string(step, "executable"), "swift") && strings_are(aember_json_get(step, "arguments"), arguments);
}

/// @brief How many steps a command has.
static size_t step_count(const aember_json_t *command) {
    return aember_json_count(aember_json_get(command, "steps"));
}

/// @brief Whether a change is refused with an error.
static bool refused(const char *change, const char *code) {
    aember_status_t status;
    aember_json_t *error = command_for(change, graph, manifest, &status);
    bool is = status == AEMBER_FAILED && (code == NULL ? aember_json_get_string(error, "error") != NULL : same(aember_json_get_string(error, "error"), code));
    aember_json_free(error);
    return is;
}

/// @brief Adding by URL with each rule.
static void test_swift_adds_by_url_with_each_rule(void) {
    static const struct {
        const char *rule;
        const char *flags[5];
    } cases[] = {
        {"{\"type\": \"upToNextMajor\", \"value\": \"1.0.0\"}", {"--from", "1.0.0", NULL}},
        {"{\"type\": \"upToNextMinor\", \"value\": \"1.2.0\"}", {"--up-to-next-minor-from", "1.2.0", NULL}},
        {"{\"type\": \"exact\", \"value\": \"1.2.3\"}", {"--exact", "1.2.3", NULL}},
        {"{\"type\": \"range\", \"value\": \"1.0.0\", \"upper\": \"1.5.0\"}", {"--from", "1.0.0", "--to", "1.5.0", NULL}},
        {"{\"type\": \"branch\", \"value\": \"main\"}", {"--branch", "main", NULL}},
        {"{\"type\": \"revision\", \"value\": \"abc123\"}", {"--revision", "abc123", NULL}},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char change[512];
        snprintf(change, sizeof(change), "{\"type\": \"add\", \"kind\": \"normal\", \"spec\": {\"name\": \"https://github.com/apple/swift-algorithms.git\", \"rule\": %s, \"products\": []}}", cases[i].rule);
        aember_status_t status;
        aember_json_t *command = command_for(change, graph, manifest, &status);
        CHECK(status == AEMBER_OK);
        CHECK(aember_json_is_null(aember_json_get(command, "manifestText")));
        const char *expected[10] = {"package", "add-dependency", "https://github.com/apple/swift-algorithms.git"};
        size_t count = 3;
        for (size_t j = 0; cases[i].flags[j] != NULL; j++) {
            expected[count++] = cases[i].flags[j];
        }
        expected[count] = NULL;
        CHECK(step_count(command) == 2);
        CHECK(step_is(command, 0, expected));
        CHECK(step_is(command, 1, (const char *[]){"package", "resolve", NULL}));
        aember_json_free(command);
    }
}

/// @brief Adding by path and registry identity, with products.
static void test_swift_adds_path_registry_and_products(void) {
    aember_status_t status;
    aember_json_t *command = command_for("{\"type\": \"add\", \"kind\": \"normal\", \"spec\": {\"name\": \"../Tools\", \"rule\": {\"type\": \"path\", \"value\": \"../Tools\"}}}", graph, manifest, &status);
    CHECK(status == AEMBER_OK && step_is(command, 0, (const char *[]){"package", "add-dependency", "../Tools", "--type", "path", NULL}));
    aember_json_free(command);

    command = command_for("{\"type\": \"add\", \"kind\": \"normal\", \"spec\": {\"name\": \"Scope.Name\", \"rule\": {\"type\": \"upToNextMajor\", \"value\": \"1.0.0\"}, \"products\": [{\"product\": \"Name\", \"target\": \"App\"}]}}", graph, manifest, &status);
    CHECK(status == AEMBER_OK && step_count(command) == 3);
    CHECK(step_is(command, 0, (const char *[]){"package", "add-dependency", "Scope.Name", "--from", "1.0.0", "--type", "registry", NULL}));
    CHECK(step_is(command, 1, (const char *[]){"package", "add-target-dependency", "Name", "App", "--package", "scope.name", NULL}));
    CHECK(step_is(command, 2, (const char *[]){"package", "resolve", NULL}));
    aember_json_free(command);

    command = command_for("{\"type\": \"add\", \"kind\": \"normal\", \"spec\": {\"name\": \"https://github.com/apple/swift-algorithms.git\", \"rule\": {\"type\": \"exact\", \"value\": \"1.2.0\"}, \"products\": [{\"product\": \"Algorithms\", \"target\": \"App\"}]}}", graph, manifest, &status);
    CHECK(status == AEMBER_OK && step_is(command, 1, (const char *[]){"package", "add-target-dependency", "Algorithms", "App", "--package", "swift-algorithms", NULL}));
    aember_json_free(command);
}

/// @brief What can't be added is refused.
static void test_swift_refuses_what_it_cant_add(void) {
    CHECK(refused("{\"type\": \"add\", \"kind\": \"normal\", \"spec\": {\"name\": \"https://github.com/apple/swift-algorithms.git\", \"rule\": null}}", NULL));
    CHECK(refused("{\"type\": \"add\", \"kind\": \"dev\", \"spec\": {\"name\": \"https://x/y.git\", \"rule\": {\"type\": \"exact\", \"value\": \"1.0.0\"}}}", "cannotMake"));
    CHECK(refused("{\"type\": \"add\", \"kind\": \"normal\", \"spec\": {\"name\": \"https://x/y.git\", \"rule\": {\"type\": \"requirement\", \"value\": \"^1\"}}}", NULL));
    // cannotMake names the change and the tool
    aember_status_t status;
    aember_json_t *error = command_for("{\"type\": \"add\", \"kind\": \"dev\", \"spec\": {\"name\": \"https://x/y.git\", \"rule\": {\"type\": \"exact\", \"value\": \"1.0.0\"}}}", graph, manifest, &status);
    CHECK(same(aember_json_get_string(error, "tool"), "Swift"));
    CHECK(same(aember_json_get_string(aember_json_get(error, "change"), "type"), "add"));
    aember_json_free(error);
}

/// @brief Updating and resolving.
static void test_swift_updates_and_resolves(void) {
    aember_status_t status;
    aember_json_t *command = command_for("{\"type\": \"update\", \"names\": []}", graph, manifest, &status);
    CHECK(status == AEMBER_OK && step_count(command) == 1 && step_is(command, 0, (const char *[]){"package", "update", NULL}));
    aember_json_free(command);
    command = command_for("{\"type\": \"update\", \"names\": [\"swift-nio\"]}", graph, manifest, &status);
    CHECK(status == AEMBER_OK && step_count(command) == 1 && step_is(command, 0, (const char *[]){"package", "update", "swift-nio", NULL}));
    aember_json_free(command);
    command = command_for("{\"type\": \"resolve\"}", graph, manifest, &status);
    CHECK(status == AEMBER_OK && step_count(command) == 1 && step_is(command, 0, (const char *[]){"package", "resolve", NULL}));
    aember_json_free(command);
}

/// @brief Removing edits the manifest, then resolves.
static void test_swift_remove_edits_the_manifest_then_resolves(void) {
    aember_status_t status;
    aember_json_t *command = command_for("{\"type\": \"remove\", \"name\": \"swift-nio\", \"kind\": \"normal\"}", graph, manifest, &status);
    CHECK(status == AEMBER_OK && step_count(command) == 1 && step_is(command, 0, (const char *[]){"package", "resolve", NULL}));
    const char *text = aember_json_get_string(command, "manifestText");
    CHECK(text != NULL && strstr(text, "swift-nio") == NULL);
    CHECK(text != NULL && strstr(text, "dependencies: []") != NULL);
    aember_json_free(command);
}

/// @brief Removing from a computed list isn't written literally.
static void test_swift_remove_of_a_computed_list_is_not_written_literally(void) {
    aember_status_t status;
    aember_json_t *error = command_for("{\"type\": \"remove\", \"name\": \"swift-nio\", \"kind\": \"normal\"}", graph, "let package = Package(name: \"App\", dependencies: deps)", &status);
    CHECK(status == AEMBER_FAILED);
    CHECK(same(aember_json_get_string(error, "error"), "notWrittenLiterally"));
    CHECK(same(aember_json_get_string(error, "name"), "swift-nio"));
    aember_json_free(error);
}

/// @brief A rule change removes the declaration and adds it again.
static void test_swift_rule_change_removes_the_declaration_and_adds_it_again(void) {
    aember_status_t status;
    aember_json_t *command = command_for("{\"type\": \"changeRule\", \"name\": \"swift-nio\", \"kind\": \"normal\", \"rule\": {\"type\": \"exact\", \"value\": \"2.70.0\"}}", graph, manifest, &status);
    CHECK(status == AEMBER_OK && step_count(command) == 2);
    CHECK(step_is(command, 0, (const char *[]){"package", "add-dependency", "https://github.com/apple/swift-nio.git", "--exact", "2.70.0", NULL}));
    CHECK(step_is(command, 1, (const char *[]){"package", "resolve", NULL}));
    const char *text = aember_json_get_string(command, "manifestText");
    CHECK(text != NULL && strstr(text, "swift-nio.git") == NULL);
    CHECK(text != NULL && strstr(text, ".product(name: \"NIO\", package: \"swift-nio\")") != NULL);
    aember_json_free(command);
    // A path dependency has no rule to change
    CHECK(refused("{\"type\": \"changeRule\", \"name\": \"kit\", \"kind\": \"normal\", \"rule\": {\"type\": \"exact\", \"value\": \"1.0.0\"}}", "cannotMake"));
}

/// @brief A registry dependency's rule change keeps its type.
static void test_swift_registry_rule_change_keeps_its_type(void) {
    const char *registry_graph = "{\"rootName\": \"App\", \"dependencies\": [{\"name\": \"scope.name\", \"rule\": {\"type\": \"exact\", \"value\": \"1.0.0\"}, \"kind\": \"normal\", \"location\": \"scope.name\"}], \"packages\": []}";
    const char *registry_manifest = "let package = Package(name: \"App\", dependencies: [\n    .package(id: \"scope.name\", exact: \"1.0.0\"),\n])";
    aember_status_t status;
    aember_json_t *command = command_for("{\"type\": \"changeRule\", \"name\": \"scope.name\", \"kind\": \"normal\", \"rule\": {\"type\": \"upToNextMajor\", \"value\": \"1.1.0\"}}", registry_graph, registry_manifest, &status);
    CHECK(status == AEMBER_OK && step_is(command, 0, (const char *[]){"package", "add-dependency", "scope.name", "--from", "1.1.0", "--type", "registry", NULL}));
    aember_json_free(command);
}

/// @brief What add-dependency's --type is for a location.
static void test_swift_source_types(void) {
    CHECK(same(swiftpm_source_type("https://x/y.git", NULL), "url"));
    CHECK(same(swiftpm_source_type("git@github.com:x/y.git", NULL), "url"));
    CHECK(same(swiftpm_source_type("../Kit", NULL), "path"));
    CHECK(same(swiftpm_source_type("/abs/Kit", NULL), "path"));
    CHECK(same(swiftpm_source_type("mona.LinkedList", NULL), "registry"));
    CHECK(same(swiftpm_source_type("Kit", "path"), "path"));
}

/// @brief Values that look like options are refused.
static void test_option_like_values_are_refused(void) {
    aember_status_t status;
    aember_json_t *error = command_for("{\"type\": \"update\", \"names\": [\"-x\"]}", graph, manifest, &status);
    CHECK(status == AEMBER_FAILED);
    CHECK(same(aember_json_get_string(error, "error"), "invalidArgument"));
    CHECK(same(aember_json_get_string(error, "value"), "-x"));
    aember_json_free(error);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_swift_adds_by_url_with_each_rule();
    test_swift_adds_path_registry_and_products();
    test_swift_refuses_what_it_cant_add();
    test_swift_updates_and_resolves();
    test_swift_remove_edits_the_manifest_then_resolves();
    test_swift_remove_of_a_computed_list_is_not_written_literally();
    test_swift_rule_change_removes_the_declaration_and_adds_it_again();
    test_swift_registry_rule_change_keeps_its_type();
    test_swift_source_types();
    test_option_like_values_are_refused();
    return finish("swiftpm_command_test");
}
