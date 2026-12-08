/**
    @file node_checks_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for node_checks.c: Check for Updates with npm.
    @details
    The cases of the Swift pack's NodePackageChecksTests that need no
    network: npm audit's report, the packages asked about, the
    registries .npmrc names, and the check asking a registry and running
    npm audit through the host. The Swift test that runs the real npm
    against its registry has no counterpart here.
*/

#include "node_checks.h"
#include "node_test_support.h"

/// @brief The fixtures' npm graph, as JSON.
static aember_json_t *npm_fixture_graph(void) {
    aember_json_t *manifest = fixture_json("npm-package.json");
    aember_json_t *lock = fixture_json("npm-package-lock-v3.json");
    node_graph_t graph;
    npm_graph(test_host_call("{}"), manifest, lock, "/work", &graph);
    aember_json_free(lock);
    aember_json_free(manifest);
    return graph_json(&graph);
}

/// @brief npm audit's report: one advisory, on both copies of
/// brace-expansion.
static void test_npm_audit_report(void) {
    test_host_reset();
    aember_json_t *graph = npm_fixture_graph();
    aember_json_t *report = fixture_json("npm-audit.json");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    node_write_npm_audit(&writer, report, graph);
    aember_json_end_array(&writer);
    aember_json_t *advisories = written(&writer);
    // The package vulnerable only through it has none of its own
    CHECK(fields_are(advisories, "packageID", (const char *const[]){"node_modules/brace-expansion", "node_modules/@typescript-eslint/typescript-estree/node_modules/brace-expansion", NULL}));
    const aember_json_t *first = aember_json_at(advisories, 0);
    CHECK(same(aember_json_get_string(first, "identifier"), "GHSA-v6h2-p8h4-qcjw"));
    CHECK(same(aember_json_get_string(first, "severity"), "low"));
    CHECK(same(aember_json_get_string(first, "version"), "1.1.12"));
    aember_json_free(advisories);
    aember_json_free(report);
    aember_json_free(graph);
}

/// @brief Folders aren't asked about.
static void test_npm_checked_packages_skip_folders(void) {
    test_host_reset();
    aember_json_t *graph = npm_fixture_graph();
    aember_strings_t ids;
    aember_strings_init(&ids);
    node_checked_packages(graph, &ids);
    bool react = false;
    bool local_kit = false;
    for (size_t i = 0; i < ids.count; i++) {
        const char *name = aember_json_get_string(graph_package(graph, ids.items[i]), "name");
        react = react || same(name, "react");
        local_kit = local_kit || same(name, "local-kit");
    }
    CHECK(react);
    CHECK(!local_kit);
    aember_strings_free(&ids);
    aember_json_free(graph);
}

/// @brief .npmrc's registry lines.
static void test_npm_registries_from_npmrc(void) {
    node_registries_t registries;
    node_registries_init(&registries);
    node_registries_read(&registries, "# a comment\nregistry=https://npm.example.com/\n@corp:registry=\"https://corp.example.com/npm\"\n//npm.example.com/:_authToken=${TOKEN}");
    CHECK(same(registries.registry, "https://npm.example.com"));
    CHECK(same(node_registries_for(&registries, "@corp/ui"), "https://corp.example.com/npm"));
    CHECK(same(node_registries_for(&registries, "@CORP/ui"), "https://corp.example.com/npm"));
    CHECK(same(node_registries_for(&registries, "@other/ui"), "https://npm.example.com"));
    CHECK(same(node_registries_for(&registries, "react"), "https://npm.example.com"));
    // Lines that aren't registries are left
    node_registries_read(&registries, "; registry=https://x.example.com\nregistry=ftp://x.example.com\nregistry = \n");
    CHECK(same(registries.registry, "https://npm.example.com"));
    node_registries_free(&registries);
}

/// @brief The user's .npmrc, then the project's.
static void test_npmrc_files_are_the_host_users_and_the_projects(void) {
    test_host_reset();
    char *home = temp_folder();
    char *project = temp_folder();
    temp_write(home, ".npmrc", "registry=https://home.example.com/\n@corp:registry=https://corp.example.com/\n");
    temp_write(project, ".npmrc", "registry=https://project.example.com/\n");
    char *environment = aember_format("{\"HOME\": \"%s\"}", home);
    test_host_environment(environment);
    node_registries_t registries;
    node_registries_load(test_host_call("{}"), project, &registries);
    CHECK(same(registries.registry, "https://project.example.com"));
    CHECK(same(node_registries_for(&registries, "@corp/ui"), "https://corp.example.com"));
    node_registries_free(&registries);
    free(environment);
    temp_remove(project);
    temp_remove(home);
}

/// @brief A registry answer: versions and the latest tag.
static char *registry_answer(const char *latest, const char *const *versions) {
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    aember_buffer_appendf(&buffer, "{\"dist-tags\": {\"latest\": \"%s\"}, \"versions\": {", latest);
    for (size_t i = 0; versions[i] != NULL; i++) {
        aember_buffer_appendf(&buffer, "%s\"%s\": {}", i > 0 ? ", " : "", versions[i]);
    }
    aember_buffer_append_string(&buffer, "}}");
    return aember_buffer_take(&buffer);
}

/// @brief The check asks the registry, then runs npm audit.
static void test_npm_check_asks_the_registry(void) {
    test_host_reset();
    char *project = temp_folder();
    temp_write(project, ".npmrc", "registry=https://npm.test\n");
    char *answers[4] = {
        registry_answer("19.3.0", (const char *const[]){"19.2.4", "19.3.0", "20.0.0-rc.1", NULL}),
        registry_answer("20.1.0", (const char *const[]){"19.2.4", "19.2.5", "20.1.0", NULL}),
        registry_answer("2.1.1", (const char *const[]){"2.1.1", NULL}),
        registry_answer("8.54.0", (const char *const[]){"8.54.0", NULL}),
    };
    test_host_answer_http("npm.test/react-dom", AEMBER_OK, 200, answers[1]);
    test_host_answer_http("npm.test/react", AEMBER_OK, 200, answers[0]);
    test_host_answer_http("npm.test/clsx", AEMBER_OK, 200, answers[2]);
    test_host_answer_http("npm.test/@typescript-eslint%2Ftypescript-estree", AEMBER_OK, 200, answers[3]);
    test_host_answer_http("npm.test/local-kit", AEMBER_OK, 200, answers[2]);
    test_host_answer_http("npm.test/typescript", AEMBER_OK, 404, "");
    char *audit = read_fixture("npm-audit.json", NULL);
    test_host_install("npm");
    test_host_answer_run("/fake/bin/npm audit --json", 1, audit, "", false);
    aember_json_t *graph_value = npm_fixture_graph();
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    char *manifest = aember_path_join(project, "package.json");
    aember_json_field_string(&writer, "manifest", manifest);
    aember_json_key(&writer, "graph");
    aember_json_value(&writer, graph_value);
    aember_json_end_object(&writer);
    size_t length = 0;
    const char *written_text = aember_json_writer_text(&writer, &length);
    char *input = aember_copy(written_text, length);
    aember_json_writer_free(&writer);
    aember_status_t status;
    aember_json_t *result = test_host_invoke(npm_check, input, &status);
    CHECK(status == AEMBER_OK);
    const aember_json_t *updates = aember_json_get(result, "updates");
    const aember_json_t *react = find_by(updates, "packageID", "node_modules/react");
    CHECK(same(aember_json_get_string(react, "current"), "19.2.4"));
    CHECK(same(aember_json_get_string(react, "compatible"), "19.3.0"));
    CHECK(same(aember_json_get_string(react, "latest"), "19.3.0"));
    const aember_json_t *react_dom = find_by(updates, "packageID", "node_modules/react-dom");
    CHECK(same(aember_json_get_string(react_dom, "current"), "19.2.4"));
    CHECK(same(aember_json_get_string(react_dom, "compatible"), "19.2.5"));
    CHECK(same(aember_json_get_string(react_dom, "latest"), "20.1.0"));
    CHECK(find_by(updates, "packageID", "node_modules/clsx") == NULL);
    // typescript isn't served: a problem names it
    const aember_json_t *problems = aember_json_get(result, "problems");
    CHECK(aember_json_count(problems) == 1);
    CHECK(same(aember_json_string(aember_json_at(problems, 0)), "Couldn\xE2\x80\x99t list the versions of typescript."));
    CHECK(aember_json_count(aember_json_get(result, "advisories")) == 2);
    CHECK(test_host_requests("local-kit") == 0);
    // The registry's abbreviated metadata was asked for
    CHECK(same(test_host_last_accept(), "application/vnd.npm.install-v1+json"));
    aember_json_free(result);

    // An audit npm refuses is a problem
    test_host_answer_run("/fake/bin/npm audit --json", 1, "{\"error\": {\"code\": \"ENOLOCK\", \"summary\": \"This command requires an existing lockfile.\"}}", "", false);
    result = test_host_invoke(npm_check, input, &status);
    CHECK(aember_json_count(aember_json_get(result, "advisories")) == 0);
    CHECK(contains_string(aember_json_get(result, "problems"), "This command requires an existing lockfile."));
    aember_json_free(result);

    // Without npm, or when it runs too long, the problem says so
    test_host_answer_run("/fake/bin/npm audit --json", 0, "", "", true);
    result = test_host_invoke(npm_check, input, &status);
    CHECK(contains_string(aember_json_get(result, "problems"), "npm audit --json took too long"));
    aember_json_free(result);
    test_host_reset();
    temp_write(project, ".npmrc", "registry=https://npm.test\n");
    test_host_answer_http("npm.test", AEMBER_FAILED, 0, NULL);
    result = test_host_invoke(npm_check, input, &status);
    CHECK(status == AEMBER_OK);
    CHECK(contains_string(aember_json_get(result, "problems"), "npm not found"));
    // Several names are listed in order, as an English list
    const aember_json_t *first = aember_json_at(aember_json_get(result, "problems"), 0);
    CHECK(same(aember_json_string(first), "Couldn\xE2\x80\x99t list the versions of @typescript-eslint/typescript-estree, clsx, react, react-dom, and typescript."));
    aember_json_free(result);

    free(input);
    free(manifest);
    aember_json_free(graph_value);
    free(audit);
    for (size_t i = 0; i < 4; i++) {
        free(answers[i]);
    }
    temp_remove(project);
}

/// @brief The problem lines.
static void test_problems(void) {
    char *problem = node_tool_problem("npm audit --json", "\n  \nfirst line\nsecond");
    CHECK(same(problem, "first line"));
    free(problem);
    problem = node_tool_problem("npm audit --json", " \n");
    CHECK(same(problem, "npm audit --json failed"));
    free(problem);
    aember_strings_t names;
    aember_strings_init(&names);
    aember_strings_add(&names, "a");
    char *list = node_english_list(&names);
    CHECK(same(list, "a"));
    free(list);
    aember_strings_add(&names, "b");
    list = node_english_list(&names);
    CHECK(same(list, "a and b"));
    free(list);
    aember_strings_add(&names, "c");
    list = node_english_list(&names);
    CHECK(same(list, "a, b, and c"));
    free(list);
    aember_strings_free(&names);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_npm_audit_report();
    test_npm_checked_packages_skip_folders();
    test_npm_registries_from_npmrc();
    test_npmrc_files_are_the_host_users_and_the_projects();
    test_npm_check_asks_the_registry();
    test_problems();
    test_host_free();
    return finish("node_checks_test");
}
