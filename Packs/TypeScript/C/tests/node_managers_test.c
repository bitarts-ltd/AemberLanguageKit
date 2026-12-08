/**
    @file node_managers_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for pnpm and Yarn: lockfile text, which tool, graphs,
    commands and audits.
    @details
    The cases of the Swift pack's NodePackageManagersTests: lockfiles
    read as pnpm and Yarn write them, the tool a package.json's folder
    uses, Yarn 1 or 2+, pnpm's and Yarn's graphs from saved lockfiles
    with their checkouts, every change's command, and the audits from
    saved output and through the check.
*/

#include "node_checks.h"
#include "node_test_support.h"

/// The folder the fixtures' graphs are read in
#define FOLDER "/work/app"

/// @brief A pnpm graph from a fixture, as JSON.
static aember_json_t *pnpm_fixture_graph(const char *fixture, const char *folder) {
    aember_json_t *manifest = fixture_json("node-package.json");
    char *text = read_fixture(fixture, NULL);
    aember_json_t *lock = lockfile_parse(text, LOCKFILE_YAML);
    node_graph_t graph;
    pnpm_graph(test_host_call("{}"), manifest, lock, folder, NULL, &graph);
    aember_json_free(lock);
    free(text);
    aember_json_free(manifest);
    return graph_json(&graph);
}

/// @brief A Yarn graph from a fixture, as JSON.
static aember_json_t *yarn_fixture_graph(const char *fixture, const char *folder) {
    aember_json_t *manifest = fixture_json("node-package.json");
    char *text = fixture != NULL ? read_fixture(fixture, NULL) : NULL;
    node_graph_t graph;
    yarn_graph(test_host_call("{}"), manifest, text, folder, &graph);
    free(text);
    aember_json_free(manifest);
    return graph_json(&graph);
}

/// @brief Writes a graph's JSON as text.
/// @return It, to free
static char *json_text(const aember_json_t *value) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_value(&writer, value);
    size_t length = 0;
    const char *text = aember_json_writer_text(&writer, &length);
    char *copy = aember_copy(text, length);
    aember_json_writer_free(&writer);
    return copy;
}

// MARK: - Lockfile Text

/// @brief YAML as lockfiles write it.
static void test_reads_yaml_as_lockfiles_write_it(void) {
    const char *text =
        "lockfileVersion: '9.0'\n"
        "\n"
        "# a comment\n"
        "importers:\n"
        "\n"
        "  .:\n"
        "    dependencies:\n"
        "      '@s/a':\n"
        "        specifier: ^1.0.0\n"
        "        version: 1.0.0\n"
        "packages:\n"
        "  '@s/a@1.0.0':\n"
        "    resolution: {integrity: sha512-x==, tarball: 'https://h/a.tgz'}\n"
        "    cpu: [x64, arm64]\n"
        "    os:\n"
        "      - darwin\n"
        "  b@file:kit:\n"
        "    resolution: {directory: kit, type: directory}\n"
        "  c@1.0.0: {}\n"
        "  \"d@npm:^1, d@npm:^1.2\":\n"
        "    version: 1.2.0\n";
    aember_json_t *lock = lockfile_parse(text, LOCKFILE_YAML);
    CHECK(same(aember_json_get_string(lock, "lockfileVersion"), "9.0"));
    const aember_json_t *importer = aember_json_get(aember_json_get(lock, "importers"), ".");
    const aember_json_t *scoped = aember_json_get(aember_json_get(importer, "dependencies"), "@s/a");
    CHECK(same(aember_json_get_string(scoped, "version"), "1.0.0"));
    const aember_json_t *packages = aember_json_get(lock, "packages");
    const aember_json_t *a = aember_json_get(packages, "@s/a@1.0.0");
    const aember_json_t *resolution = aember_json_get(a, "resolution");
    CHECK(same(aember_json_get_string(resolution, "integrity"), "sha512-x=="));
    CHECK(same(aember_json_get_string(resolution, "tarball"), "https://h/a.tgz"));
    CHECK(strings_are(aember_json_get(a, "cpu"), (const char *const[]){"x64", "arm64", NULL}));
    CHECK(strings_are(aember_json_get(a, "os"), (const char *const[]){"darwin", NULL}));
    CHECK(same(aember_json_get_string(aember_json_get(aember_json_get(packages, "b@file:kit"), "resolution"), "directory"), "kit"));
    const aember_json_t *c = aember_json_get(packages, "c@1.0.0");
    CHECK(aember_json_type(c) == AEMBER_JSON_OBJECT && aember_json_count(c) == 0);
    aember_strings_t descriptors;
    aember_strings_init(&descriptors);
    CHECK(lockfile_descriptors("d@npm:^1, d@npm:^1.2", &descriptors));
    CHECK(list_is(&descriptors, (const char *const[]){"d@npm:^1", "d@npm:^1.2", NULL}));
    aember_strings_free(&descriptors);
    CHECK(aember_json_get(packages, "d@npm:^1, d@npm:^1.2") != NULL);
    aember_json_free(lock);
}

/// @brief Yarn 1's own format.
static void test_reads_yarn_classic_format(void) {
    const char *text =
        "# yarn lockfile v1\n"
        "\n"
        "\n"
        "\"@s/a@^1.0.0\", \"@s/a@^1.1.0\":\n"
        "  version \"1.2.0\"\n"
        "  resolved \"https://r/a.tgz#abc\"\n"
        "  dependencies:\n"
        "    b \"^2.0.0\"\n"
        "\n"
        "\"c@^1 || ^2\":\n"
        "  version \"2.0.0\"\n";
    aember_json_t *lock = lockfile_parse(text, LOCKFILE_YARN_CLASSIC);
    const char *key = "\"@s/a@^1.0.0\", \"@s/a@^1.1.0\"";
    const aember_json_t *a = aember_json_get(lock, key);
    CHECK(same(aember_json_get_string(a, "version"), "1.2.0"));
    CHECK(same(aember_json_get_string(a, "resolved"), "https://r/a.tgz#abc"));
    CHECK(same(aember_json_get_string(aember_json_get(a, "dependencies"), "b"), "^2.0.0"));
    aember_strings_t descriptors;
    aember_strings_init(&descriptors);
    CHECK(lockfile_descriptors(key, &descriptors));
    CHECK(list_is(&descriptors, (const char *const[]){"@s/a@^1.0.0", "@s/a@^1.1.0", NULL}));
    aember_strings_free(&descriptors);
    CHECK(same(aember_json_get_string(aember_json_get(lock, "c@^1 || ^2"), "version"), "2.0.0"));
    aember_json_free(lock);
}

/// @brief Scalars without their quotes.
static void test_unquotes_scalars(void) {
    char *text = lockfile_unquoted("'it''s'");
    CHECK(same(text, "it's"));
    free(text);
    text = lockfile_unquoted("\"a\\\"b\"");
    CHECK(same(text, "a\"b"));
    free(text);
    text = lockfile_unquoted("plain");
    CHECK(same(text, "plain"));
    free(text);
    aember_json_t *value = lockfile_scalar("{}");
    CHECK(aember_json_type(value) == AEMBER_JSON_OBJECT);
    aember_json_free(value);
    value = lockfile_parse("", LOCKFILE_YAML);
    CHECK(aember_json_type(value) == AEMBER_JSON_OBJECT && aember_json_count(value) == 0);
    aember_json_free(value);
}

// MARK: - Which Tool

/// @brief Which backend finds a folder's manifest.
static void found_backends(const char *root, char *found, size_t size) {
    found[0] = '\0';
    aember_call_fn manifests[] = {npm_manifest, pnpm_manifest, yarn_manifest};
    const char *const ids[] = {"npm", "pnpm", "yarn"};
    char *input = aember_format("{\"folder\": \"%s\"}", root);
    for (size_t i = 0; i < 3; i++) {
        aember_json_t *reply = test_host_invoke(manifests[i], input, NULL);
        if (aember_json_type(reply) == AEMBER_JSON_STRING) {
            snprintf(found + strlen(found), size - strlen(found), "%s%s", found[0] != '\0' ? " " : "", ids[i]);
        }
        aember_json_free(reply);
    }
    free(input);
}

/// @brief The tool for a package.json.
static void test_chooses_the_tool_for_a_package_json(void) {
    test_host_reset();
    char *root = temp_folder();
    aember_call_t *call = test_host_call("{}");
    CHECK(node_manager_detect(call, root) == NODE_MANAGER_NONE);
    temp_write(root, "package.json", "{}");
    CHECK(node_manager_detect(call, root) == NODE_MANAGER_NPM);
    temp_write(root, "yarn.lock", "");
    CHECK(node_manager_detect(call, root) == NODE_MANAGER_YARN);
    temp_write(root, "pnpm-lock.yaml", "");
    CHECK(node_manager_detect(call, root) == NODE_MANAGER_PNPM);
    // The packageManager field wins over the lockfiles
    temp_write(root, "package.json", "{\"packageManager\": \"npm@10.9.0\"}");
    CHECK(node_manager_detect(call, root) == NODE_MANAGER_NPM);
    temp_write(root, "package.json", "{\"packageManager\": \"bun@1.1.0\"}");
    CHECK(node_manager_detect(call, root) == NODE_MANAGER_PNPM);
    CHECK(node_manager_from_field("yarn@4.5.3+sha512.abc") == NODE_MANAGER_YARN);
    // Only the chosen one finds a manifest
    char found[64];
    found_backends(root, found, sizeof(found));
    CHECK(same(found, "pnpm"));
    char *expected = aember_path_join(root, "package.json");
    char *input = aember_format("{\"folder\": \"%s\"}", root);
    aember_json_t *reply = test_host_invoke(pnpm_manifest, input, NULL);
    CHECK(same(aember_json_string(reply), expected));
    aember_json_free(reply);
    free(input);
    free(expected);
    temp_remove(root);
}

/// @brief Yarn 1 or Yarn 2+.
static void test_tells_yarn_versions_apart(void) {
    test_host_reset();
    char *root = temp_folder();
    aember_call_t *call = test_host_call("{}");
    temp_write(root, "package.json", "{}");
    CHECK(!yarn_is_modern(call, root));
    temp_write(root, ".yarnrc.yml", "nodeLinker: node-modules\n");
    CHECK(yarn_is_modern(call, root));
    temp_write(root, "package.json", "{\"packageManager\": \"yarn@1.22.22\"}");
    CHECK(!yarn_is_modern(call, root));
    // The lockfile wins
    char *berry = read_fixture("yarn-lock-berry.lock", NULL);
    char *classic = read_fixture("yarn-lock-v1.lock", NULL);
    temp_write(root, "yarn.lock", berry);
    CHECK(yarn_is_modern(call, root));
    temp_write(root, "yarn.lock", classic);
    CHECK(!yarn_is_modern(call, root));
    free(classic);
    free(berry);
    temp_remove(root);
}

/// @brief Requirements that name a folder.
static void test_path_requirements(void) {
    CHECK(same(node_path_of_requirement("file:../kit"), "../kit"));
    CHECK(same(node_path_of_requirement("link:kit"), "kit"));
    CHECK(same(node_path_of_requirement("portal:kit"), "kit"));
    CHECK(same(node_path_of_requirement("./kit"), "./kit"));
    CHECK(node_path_of_requirement("^1.2.0") == NULL);
}

// MARK: - pnpm

/// @brief pnpm 9's lockfile.
static void test_pnpm9_graph(void) {
    test_host_reset();
    aember_json_t *graph = pnpm_fixture_graph("pnpm-lock-v9.yaml", FOLDER);
    const aember_json_t *dependencies = aember_json_get(graph, "dependencies");
    CHECK(same(aember_json_get_string(graph, "rootName"), "fixture-app"));
    CHECK(aember_json_bool(aember_json_get(graph, "isResolved"), false));
    CHECK(fields_are(dependencies, "name", (const char *const[]){"chalk", "localkit", "lodash", "react", "react-dom", "@types/node", "is-number", NULL}));
    CHECK(fields_are(dependencies, "kind", (const char *const[]){"normal", "normal", "normal", "normal", "normal", "dev", "optional", NULL}));
    CHECK(rule_is(aember_json_at(dependencies, 1), "path", "./localkit"));
    CHECK(fields_are(dependencies, "resolvedID", (const char *const[]){"chalk@4.1.2", "localkit@file:localkit", "lodash@4.17.15", "react@18.3.1", "react-dom@18.3.1(react@18.3.1)", "@types/node@20.19.43", "is-number@7.0.0", NULL}));
    const aember_json_t *react_dom = graph_package(graph, "react-dom@18.3.1(react@18.3.1)");
    CHECK(same(aember_json_get_string(react_dom, "name"), "react-dom"));
    CHECK(same(aember_json_get_string(react_dom, "version"), "18.3.1"));
    CHECK(source_is(react_dom, "registry", NULL));
    CHECK(strings_are(aember_json_get(react_dom, "dependencies"), (const char *const[]){"loose-envify@1.4.0", "react@18.3.1", "scheduler@0.23.2", NULL}));
    const aember_json_t *types = graph_package(graph, "@types/node@20.19.43");
    CHECK(same(aember_json_get_string(types, "name"), "@types/node"));
    CHECK(strings_are(aember_json_get(types, "dependencies"), (const char *const[]){"undici-types@6.21.0", NULL}));
    const aember_json_t *local = graph_package(graph, "localkit@file:localkit");
    CHECK(same(aember_json_get_string(local, "name"), "localkit"));
    CHECK(source_is(local, "path", "localkit"));
    CHECK(strings_are(aember_json_get(local, "dependencies"), (const char *const[]){"has-flag@4.0.0", NULL}));
    CHECK(indirect_are(graph, "name", (const char *const[]){"ansi-styles", "color-convert", "color-name", "has-flag", "js-tokens", "loose-envify", "scheduler", "supports-color", "undici-types", NULL}));
    aember_json_free(graph);
}

/// @brief pnpm 6's lockfile gives the same packages.
static void test_pnpm6_graph_matches_pnpm9(void) {
    test_host_reset();
    aember_json_t *old = pnpm_fixture_graph("pnpm-lock-v6.yaml", FOLDER);
    aember_json_t *new = pnpm_fixture_graph("pnpm-lock-v9.yaml", FOLDER);
    CHECK(fields_are(aember_json_get(old, "dependencies"), "resolvedID", (const char *const[]){"/chalk@4.1.2", "file:localkit", "/lodash@4.17.15", "/react@18.3.1", "/react-dom@18.3.1(react@18.3.1)", "/@types/node@20.19.43", "/is-number@7.0.0", NULL}));
    const aember_json_t *old_packages = aember_json_get(old, "packages");
    const aember_json_t *new_packages = aember_json_get(new, "packages");
    CHECK(aember_json_count(old_packages) == aember_json_count(new_packages));
    CHECK(same(aember_json_get_string(graph_package(old, "file:localkit"), "name"), "localkit"));
    CHECK(source_is(graph_package(old, "file:localkit"), "path", "localkit"));
    CHECK(children_are(old, "/react-dom@18.3.1(react@18.3.1)", "name", (const char *const[]){"loose-envify", "react", "scheduler", NULL}));
    // The same names and versions
    aember_strings_t old_names;
    aember_strings_t new_names;
    aember_strings_init(&old_names);
    aember_strings_init(&new_names);
    for (size_t i = 0; i < aember_json_count(old_packages); i++) {
        const aember_json_t *package = aember_json_at(old_packages, i);
        const char *version = aember_json_get_string(package, "version");
        aember_strings_add_owned(&old_names, aember_format("%s@%s", aember_json_get_string(package, "name"), version != NULL ? version : ""));
    }
    for (size_t i = 0; i < aember_json_count(new_packages); i++) {
        const aember_json_t *package = aember_json_at(new_packages, i);
        const char *version = aember_json_get_string(package, "version");
        aember_strings_add_owned(&new_names, aember_format("%s@%s", aember_json_get_string(package, "name"), version != NULL ? version : ""));
    }
    bool equal = old_names.count == new_names.count;
    for (size_t i = 0; equal && i < old_names.count; i++) {
        equal = aember_strings_contains(&new_names, old_names.items[i]);
    }
    CHECK(equal);
    aember_strings_free(&old_names);
    aember_strings_free(&new_names);
    aember_json_free(new);
    aember_json_free(old);
}

/// @brief pnpm's keys and store folders.
static void test_pnpm_keys_and_store_folders(void) {
    char *name = NULL;
    char *version = NULL;
    CHECK(pnpm_name_and_version("@types/node@20.19.43", &name, &version));
    CHECK(same(name, "@types/node") && same(version, "20.19.43"));
    free(name);
    free(version);
    CHECK(pnpm_name_and_version("/react-dom@18.3.1(react@18.3.1)", &name, &version));
    CHECK(same(name, "react-dom") && same(version, "18.3.1"));
    free(name);
    free(version);
    const char *const keys[] = {"react-dom@18.3.1(react@18.3.1)", "a@1.0.0(b@2.0.0)(c@3.0.0)", "/@types/node@20.19.43", "localkit@file:localkit"};
    const char *const folders[] = {"react-dom@18.3.1_react@18.3.1", "a@1.0.0_b@2.0.0_c@3.0.0", "@types+node@20.19.43", "localkit@file+localkit"};
    for (size_t i = 0; i < 4; i++) {
        char *folder = pnpm_store_folder_name(keys[i]);
        CHECK(same(folder, folders[i]));
        free(folder);
    }
}

/// @brief pnpm's checkouts, and links.
static void test_pnpm_checkouts_and_links(void) {
    test_host_reset();
    char *root = temp_folder();
    temp_write(root, "node_modules/.pnpm/react-dom@18.3.1_react@18.3.1/node_modules/react-dom/package.json", "{}");
    temp_write(root, "node_modules/lodash/package.json", "{}");
    temp_write(root, "localkit/package.json", "{\"version\": \"0.1.0\"}");
    aember_json_t *graph = pnpm_fixture_graph("pnpm-lock-v9.yaml", root);
    char *react_dom = aember_path_join(root, "node_modules/.pnpm/react-dom@18.3.1_react@18.3.1/node_modules/react-dom");
    char *lodash = aember_path_join(root, "node_modules/lodash");
    CHECK(same(aember_json_get_string(graph_package(graph, "react-dom@18.3.1(react@18.3.1)"), "checkout"), react_dom));
    // A direct package falls back to its link at the top
    CHECK(same(aember_json_get_string(graph_package(graph, "lodash@4.17.15"), "checkout"), lodash));
    CHECK(aember_json_get_string(graph_package(graph, "chalk@4.1.2"), "checkout") == NULL);
    CHECK(same(aember_json_get_string(graph_package(graph, "localkit@file:localkit"), "version"), "0.1.0"));
    free(lodash);
    free(react_dom);
    aember_json_free(graph);
    // pnpm add of a folder writes link:
    const char *text = "lockfileVersion: '9.0'\nimporters:\n  .:\n    dependencies:\n      kit:\n        specifier: link:kit\n        version: link:kit\n";
    aember_json_t *lock = lockfile_parse(text, LOCKFILE_YAML);
    aember_json_t *manifest = json("{\"dependencies\": {\"kit\": \"link:kit\"}}");
    node_graph_t built;
    pnpm_graph(test_host_call("{}"), manifest, lock, root, NULL, &built);
    aember_json_t *linked = graph_json(&built);
    const aember_json_t *first = aember_json_at(aember_json_get(linked, "dependencies"), 0);
    CHECK(rule_is(first, "path", "kit"));
    CHECK(same(aember_json_get_string(first, "resolvedID"), "kit@link:kit"));
    CHECK(source_is(graph_package(linked, "kit@link:kit"), "path", "kit"));
    aember_json_free(linked);
    aember_json_free(manifest);
    aember_json_free(lock);
    temp_remove(root);
}

/// @brief Without a lockfile nothing is resolved.
static void test_pnpm_without_a_lockfile(void) {
    test_host_reset();
    aember_json_t *manifest = fixture_json("node-package.json");
    node_graph_t built;
    pnpm_graph(test_host_call("{}"), manifest, NULL, FOLDER, NULL, &built);
    aember_json_t *graph = graph_json(&built);
    CHECK(!aember_json_bool(aember_json_get(graph, "isResolved"), true));
    const aember_json_t *dependencies = aember_json_get(graph, "dependencies");
    CHECK(aember_json_count(dependencies) == 7);
    for (size_t i = 0; i < aember_json_count(dependencies); i++) {
        CHECK(aember_json_get_string(aember_json_at(dependencies, i), "resolvedID") == NULL);
    }
    aember_json_free(graph);
    aember_json_free(manifest);
}

/// @brief Whether a change's command, with a graph, is a line.
static bool command_line_is(aember_call_fn function, const char *change, const char *graph, const char *const *expected) {
    aember_status_t status;
    aember_json_t *reply = command_for(function, FOLDER "/package.json", change, graph, NULL, &status);
    bool equal = status == AEMBER_OK && command_is(reply, expected);
    aember_json_free(reply);
    return equal;
}

/// @brief Whether a change is refused with cannotMake.
static bool cannot_make(aember_call_fn function, const char *change, const char *graph) {
    aember_status_t status;
    aember_json_t *reply = command_for(function, FOLDER "/package.json", change, graph, NULL, &status);
    bool refused = status == AEMBER_FAILED && error_is(reply, "cannotMake");
    aember_json_free(reply);
    return refused;
}

/// @brief pnpm's commands.
static void test_pnpm_commands(void) {
    test_host_reset();
    aember_json_t *graph = pnpm_fixture_graph("pnpm-lock-v9.yaml", FOLDER);
    char *text = json_text(graph);
    CHECK(command_line_is(pnpm_command, "{\"type\": \"add\", \"spec\": {\"name\": \"left-pad\", \"rule\": null}, \"kind\": \"normal\"}", text, (const char *const[]){"pnpm", "add", "left-pad", NULL}));
    CHECK(command_line_is(pnpm_command, "{\"type\": \"add\", \"spec\": {\"name\": \"vite\", \"rule\": {\"type\": \"upToNextMajor\", \"value\": \"5.4.0\"}}, \"kind\": \"dev\"}", text, (const char *const[]){"pnpm", "add", "vite@^5.4.0", "--save-dev", NULL}));
    CHECK(command_line_is(pnpm_command, "{\"type\": \"add\", \"spec\": {\"name\": \"x\", \"rule\": {\"type\": \"exact\", \"value\": \"1.0.0\"}}, \"kind\": \"optional\"}", text, (const char *const[]){"pnpm", "add", "x@1.0.0", "--save-exact", "--save-optional", NULL}));
    CHECK(command_line_is(pnpm_command, "{\"type\": \"add\", \"spec\": {\"name\": \"kit\", \"rule\": {\"type\": \"path\", \"value\": \"../kit\"}}, \"kind\": \"normal\"}", text, (const char *const[]){"pnpm", "add", "../kit", NULL}));
    CHECK(cannot_make(pnpm_command, "{\"type\": \"add\", \"spec\": {\"name\": \"x\", \"rule\": null}, \"kind\": \"build\"}", text));
    CHECK(command_line_is(pnpm_command, "{\"type\": \"remove\", \"name\": \"chalk\", \"kind\": \"normal\"}", text, (const char *const[]){"pnpm", "remove", "chalk", NULL}));
    CHECK(command_line_is(pnpm_command, "{\"type\": \"update\", \"names\": []}", text, (const char *const[]){"pnpm", "update", NULL}));
    CHECK(command_line_is(pnpm_command, "{\"type\": \"update\", \"names\": [\"chalk\", \"react\"]}", text, (const char *const[]){"pnpm", "update", "chalk", "react", NULL}));
    CHECK(command_line_is(pnpm_command, "{\"type\": \"changeRule\", \"name\": \"@types/node\", \"kind\": \"dev\", \"rule\": {\"type\": \"requirement\", \"value\": \"^22.0.0\"}}", text, (const char *const[]){"pnpm", "add", "@types/node@^22.0.0", "--save-dev", NULL}));
    CHECK(cannot_make(pnpm_command, "{\"type\": \"changeRule\", \"name\": \"localkit\", \"kind\": \"normal\", \"rule\": {\"type\": \"requirement\", \"value\": \"^1\"}}", text));
    CHECK(command_line_is(pnpm_command, "{\"type\": \"resolve\"}", text, (const char *const[]){"pnpm", "install", NULL}));
    // cannotMake names the tool and the change
    aember_json_t *reply = command_for(pnpm_command, FOLDER "/package.json", "{\"type\": \"add\", \"spec\": {\"name\": \"x\", \"rule\": null}, \"kind\": \"build\"}", text, NULL, NULL);
    CHECK(same(aember_json_get_string(reply, "tool"), "pnpm"));
    CHECK(same(aember_json_get_string(reply, "message"), "pnpm can\xE2\x80\x99t do this: Add x."));
    aember_json_free(reply);
    free(text);
    aember_json_free(graph);
}

// MARK: - Yarn

/// @brief Yarn 1's lockfile.
static void test_yarn_classic_graph(void) {
    test_host_reset();
    aember_json_t *graph = yarn_fixture_graph("yarn-lock-v1.lock", FOLDER);
    CHECK(aember_json_bool(aember_json_get(graph, "isResolved"), false));
    CHECK(fields_are(aember_json_get(graph, "dependencies"), "resolvedID", (const char *const[]){"chalk@4.1.2", "localkit@0.1.0", "lodash@4.17.15", "react@18.3.1", "react-dom@18.3.1", "@types/node@20.19.43", "is-number@7.0.0", NULL}));
    CHECK(strings_are(aember_json_get(graph_package(graph, "react-dom@18.3.1"), "dependencies"), (const char *const[]){"loose-envify@1.4.0", "scheduler@0.23.2", NULL}));
    CHECK(strings_are(aember_json_get(graph_package(graph, "chalk@4.1.2"), "dependencies"), (const char *const[]){"ansi-styles@4.3.0", "supports-color@7.2.0", NULL}));
    // "js-tokens@^3.0.0 || ^4.0.0" is one descriptor
    CHECK(strings_are(aember_json_get(graph_package(graph, "loose-envify@1.4.0"), "dependencies"), (const char *const[]){"js-tokens@4.0.0", NULL}));
    CHECK(source_is(graph_package(graph, "localkit@0.1.0"), "path", "./localkit"));
    CHECK(strings_are(aember_json_get(graph_package(graph, "localkit@0.1.0"), "dependencies"), (const char *const[]){"has-flag@4.0.0", NULL}));
    CHECK(source_is(graph_package(graph, "lodash@4.17.15"), "registry", NULL));
    CHECK(aember_json_count(aember_json_get(graph, "packages")) == 16);
    aember_json_free(graph);
}

/// @brief Yarn 2+'s lockfile.
static void test_yarn_modern_graph(void) {
    test_host_reset();
    aember_json_t *graph = yarn_fixture_graph("yarn-lock-berry.lock", FOLDER);
    const char *local = aember_json_get_string(dependency_named(graph, "localkit"), "resolvedID");
    CHECK(local != NULL && aember_has_prefix(local, "localkit@file:./localkit#"));
    CHECK(fields_are(aember_json_get(graph, "dependencies"), "resolvedID", (const char *const[]){"chalk@npm:4.1.2", local != NULL ? local : "", "lodash@npm:4.17.15", "react@npm:18.3.1", "react-dom@npm:18.3.1", "@types/node@npm:20.19.43", "is-number@npm:7.0.0", NULL}));
    const aember_json_t *chalk = graph_package(graph, "chalk@npm:4.1.2");
    CHECK(same(aember_json_get_string(chalk, "version"), "4.1.2"));
    CHECK(same(aember_json_get_string(chalk, "name"), "chalk"));
    CHECK(strings_are(aember_json_get(graph_package(graph, "react-dom@npm:18.3.1"), "dependencies"), (const char *const[]){"loose-envify@npm:1.4.0", "scheduler@npm:0.23.2", NULL}));
    CHECK(source_is(graph_package(graph, local), "path", "./localkit"));
    CHECK(strings_are(aember_json_get(graph_package(graph, local), "dependencies"), (const char *const[]){"has-flag@npm:4.0.0", NULL}));
    // The workspace isn't a package
    CHECK(find_by(aember_json_get(graph, "packages"), "name", "fixture-app") == NULL);
    CHECK(aember_json_count(aember_json_get(graph, "packages")) == 16);
    aember_json_free(graph);
}

/// @brief Checkouts only for the version installed.
static void test_yarn_checkouts_only_for_the_version_installed(void) {
    test_host_reset();
    char *root = temp_folder();
    temp_write(root, "node_modules/chalk/package.json", "{\"version\": \"4.1.2\"}");
    temp_write(root, "node_modules/lodash/package.json", "{\"version\": \"4.17.21\"}");
    temp_write(root, "localkit/package.json", "{}");
    aember_json_t *graph = yarn_fixture_graph("yarn-lock-v1.lock", root);
    char *chalk = aember_path_join(root, "node_modules/chalk");
    char *localkit = aember_path_join(root, "localkit");
    CHECK(same(aember_json_get_string(graph_package(graph, "chalk@4.1.2"), "checkout"), chalk));
    CHECK(aember_json_get_string(graph_package(graph, "lodash@4.17.15"), "checkout") == NULL);
    CHECK(aember_json_get_string(graph_package(graph, "react@18.3.1"), "checkout") == NULL);
    CHECK(same(aember_json_get_string(graph_package(graph, "localkit@0.1.0"), "checkout"), localkit));
    free(localkit);
    free(chalk);
    aember_json_free(graph);
    aember_json_t *none = yarn_fixture_graph(NULL, root);
    CHECK(!aember_json_bool(aember_json_get(none, "isResolved"), true));
    aember_json_free(none);
    temp_remove(root);
}

/// @brief Whether Yarn's command for a change is a line.
static bool yarn_line_is(const char *change, const aember_json_t *graph, bool modern, const char *const *expected) {
    aember_json_t *parsed = json(change);
    aember_status_t status = yarn_reply_command(test_host_call("{}"), parsed, graph, NULL, modern);
    aember_json_t *reply = json(test_host_reply());
    bool equal = status == AEMBER_OK && command_is(reply, expected);
    aember_json_free(reply);
    aember_json_free(parsed);
    return equal;
}

/// @brief Whether Yarn refuses a change with cannotMake.
static bool yarn_refuses(const char *change, const aember_json_t *graph, bool modern) {
    aember_json_t *parsed = json(change);
    aember_status_t status = yarn_reply_command(test_host_call("{}"), parsed, graph, NULL, modern);
    aember_json_t *reply = json(test_host_reply());
    bool refused = status == AEMBER_FAILED && error_is(reply, "cannotMake");
    aember_json_free(reply);
    aember_json_free(parsed);
    return refused;
}

/// @brief Yarn's commands, Yarn 1's and Yarn 2+'s.
static void test_yarn_commands(void) {
    test_host_reset();
    aember_json_t *graph = yarn_fixture_graph("yarn-lock-v1.lock", FOLDER);
    for (int modern = 0; modern <= 1; modern++) {
        CHECK(yarn_line_is("{\"type\": \"add\", \"spec\": {\"name\": \"left-pad\", \"rule\": null}, \"kind\": \"normal\"}", graph, modern, (const char *const[]){"yarn", "add", "left-pad", NULL}));
        CHECK(yarn_line_is("{\"type\": \"add\", \"spec\": {\"name\": \"vite\", \"rule\": {\"type\": \"upToNextMinor\", \"value\": \"5.4.0\"}}, \"kind\": \"dev\"}", graph, modern, (const char *const[]){"yarn", "add", "vite@~5.4.0", "--dev", NULL}));
        CHECK(yarn_line_is("{\"type\": \"add\", \"spec\": {\"name\": \"x\", \"rule\": {\"type\": \"exact\", \"value\": \"1.0.0\"}}, \"kind\": \"optional\"}", graph, modern, (const char *const[]){"yarn", "add", "x@1.0.0", "--exact", "--optional", NULL}));
        CHECK(yarn_line_is("{\"type\": \"remove\", \"name\": \"chalk\", \"kind\": \"normal\"}", graph, modern, (const char *const[]){"yarn", "remove", "chalk", NULL}));
        CHECK(yarn_line_is("{\"type\": \"changeRule\", \"name\": \"react\", \"kind\": \"normal\", \"rule\": {\"type\": \"requirement\", \"value\": \"^19.0.0\"}}", graph, modern, (const char *const[]){"yarn", "add", "react@^19.0.0", NULL}));
        CHECK(yarn_line_is("{\"type\": \"resolve\"}", graph, modern, (const char *const[]){"yarn", "install", NULL}));
        CHECK(yarn_refuses("{\"type\": \"add\", \"spec\": {\"name\": \"x\", \"rule\": null}, \"kind\": \"build\"}", graph, modern));
        CHECK(yarn_refuses("{\"type\": \"changeRule\", \"name\": \"localkit\", \"kind\": \"normal\", \"rule\": {\"type\": \"requirement\", \"value\": \"^1\"}}", graph, modern));
    }
    const char *folder = "{\"type\": \"add\", \"spec\": {\"name\": \"kit\", \"rule\": {\"type\": \"path\", \"value\": \"../kit\"}}, \"kind\": \"normal\"}";
    CHECK(yarn_line_is(folder, graph, false, (const char *const[]){"yarn", "add", "file:../kit", NULL}));
    CHECK(yarn_line_is(folder, graph, true, (const char *const[]){"yarn", "add", "../kit", NULL}));
    CHECK(yarn_line_is("{\"type\": \"update\", \"names\": []}", graph, false, (const char *const[]){"yarn", "upgrade", NULL}));
    CHECK(yarn_line_is("{\"type\": \"update\", \"names\": [\"chalk\"]}", graph, false, (const char *const[]){"yarn", "upgrade", "chalk", NULL}));
    CHECK(yarn_line_is("{\"type\": \"update\", \"names\": []}", graph, true, (const char *const[]){"yarn", "up", "-R", "*", NULL}));
    CHECK(yarn_line_is("{\"type\": \"update\", \"names\": [\"chalk\", \"react\"]}", graph, true, (const char *const[]){"yarn", "up", "-R", "chalk", "react", NULL}));
    aember_json_free(graph);
}

/// @brief Reading graphs runs no tool, and Yarn's command follows its
/// files.
static void test_read_graph_runs_no_tool(void) {
    test_host_reset();
    char *root = temp_folder();
    char *manifest = read_fixture("node-package.json", NULL);
    char *pnpm_lock = read_fixture("pnpm-lock-v9.yaml", NULL);
    char *berry = read_fixture("yarn-lock-berry.lock", NULL);
    temp_write(root, "package.json", manifest);
    temp_write(root, "pnpm-lock.yaml", pnpm_lock);
    char *input = aember_format("{\"manifest\": \"%s/package.json\"}", root);
    aember_json_t *graph = test_host_invoke(pnpm_read_graph, input, NULL);
    CHECK(aember_json_count(aember_json_get(graph, "packages")) == 16);
    aember_json_free(graph);
    char *graph_text = NULL;
    // Before yarn.lock, the folder reads as Yarn 1's
    char *manifest_path = aember_format("%s/package.json", root);
    aember_json_t *reply = command_for(yarn_command, manifest_path, "{\"type\": \"update\", \"names\": []}", "null", NULL, NULL);
    CHECK(command_is(reply, (const char *const[]){"yarn", "upgrade", NULL}));
    aember_json_free(reply);
    temp_write(root, "yarn.lock", berry);
    graph = test_host_invoke(yarn_read_graph, input, NULL);
    CHECK(aember_json_count(aember_json_get(graph, "packages")) == 16);
    graph_text = json_text(graph);
    aember_json_free(graph);
    CHECK(test_host_run_count() == 0);
    // The command finds Yarn 2+, and changes follow it
    reply = command_for(yarn_command, manifest_path, "{\"type\": \"update\", \"names\": []}", graph_text, NULL, NULL);
    CHECK(command_is(reply, (const char *const[]){"yarn", "up", "-R", "*", NULL}));
    aember_json_free(reply);
    free(graph_text);
    free(manifest_path);
    free(input);
    free(berry);
    free(pnpm_lock);
    free(manifest);
    temp_remove(root);
}

// MARK: - Audits

/// @brief Runs a parse of audit output into an array.
static aember_json_t *pnpm_advisories(const aember_json_t *report, const aember_json_t *graph, bool *read) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    *read = node_write_pnpm_audit(&writer, report, graph);
    aember_json_end_array(&writer);
    return written(&writer);
}

/// @brief Whether every advisory is on one package.
static bool all_on(const aember_json_t *advisories, const char *id) {
    for (size_t i = 0; i < aember_json_count(advisories); i++) {
        if (!same(aember_json_get_string(aember_json_at(advisories, i), "packageID"), id)) {
            return false;
        }
    }
    return aember_json_count(advisories) > 0;
}

/// @brief A graph's JSON text with no direct dependencies, so a check
/// asks no registry.
static char *without_direct(const aember_json_t *graph) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    for (size_t i = 0; i < aember_json_count(graph); i++) {
        const char *key = aember_json_key_at(graph, i);
        aember_json_key(&writer, key);
        if (strcmp(key, "dependencies") == 0) {
            aember_json_begin_array(&writer);
            aember_json_end_array(&writer);
        } else {
            aember_json_value(&writer, aember_json_at(graph, i));
        }
    }
    aember_json_end_object(&writer);
    size_t length = 0;
    const char *written_text = aember_json_writer_text(&writer, &length);
    char *text = aember_copy(written_text, length);
    aember_json_writer_free(&writer);
    return text;
}

/// @brief pnpm audit's report.
static void test_pnpm_audit(void) {
    test_host_reset();
    aember_json_t *graph = pnpm_fixture_graph("pnpm-lock-v9.yaml", FOLDER);
    aember_json_t *report = fixture_json("pnpm-audit.json");
    bool read = false;
    aember_json_t *advisories = pnpm_advisories(report, graph, &read);
    CHECK(read);
    CHECK(aember_json_count(advisories) == 5);
    CHECK(all_on(advisories, "lodash@4.17.15"));
    const aember_json_t *first = aember_json_at(advisories, 0);
    CHECK(same(aember_json_get_string(first, "identifier"), "GHSA-35jh-r3h4-6jhm"));
    CHECK(same(aember_json_get_string(first, "title"), "Command Injection in lodash"));
    CHECK(same(aember_json_get_string(first, "severity"), "high"));
    aember_json_free(advisories);
    aember_json_t *error = json("{\"error\": {\"code\": \"x\"}}");
    advisories = pnpm_advisories(error, graph, &read);
    CHECK(!read);
    aember_json_free(advisories);
    aember_json_free(error);
    // Through the check, with pnpm answering
    char *report_text = read_fixture("pnpm-audit.json", NULL);
    char *graph_text = without_direct(graph);
    char *input = aember_format("{\"manifest\": \"" FOLDER "/package.json\", \"graph\": %s}", graph_text);
    test_host_install("pnpm");
    test_host_answer_run("/fake/bin/pnpm audit --json", 1, report_text, "", false);
    aember_status_t status;
    aember_json_t *result = test_host_invoke(pnpm_check, input, &status);
    CHECK(status == AEMBER_OK);
    CHECK(aember_json_count(aember_json_get(result, "advisories")) == 5);
    CHECK(aember_json_count(aember_json_get(result, "problems")) == 0);
    CHECK(aember_json_count(aember_json_get(result, "updates")) == 0);
    const test_launch_t *launch = test_host_last_launch();
    CHECK(same(launch->directory, FOLDER));
    CHECK(same(launch->path_prefix, "/fake/bin"));
    CHECK(launch->timeout_ms == 120000);
    CHECK(launch->error_output == AEMBER_ERROR_SEPARATE);
    CHECK(same(test_host_last_also()[0], "~/.cargo/bin"));
    aember_json_free(result);
    test_host_answer_run("/fake/bin/pnpm audit --json", 1, "ERR_PNPM_AUDIT_NO_LOCKFILE", "No pnpm-lock.yaml found", false);
    result = test_host_invoke(pnpm_check, input, &status);
    CHECK(aember_json_count(aember_json_get(result, "advisories")) == 0);
    CHECK(strings_are(aember_json_get(result, "problems"), (const char *const[]){"No pnpm-lock.yaml found", NULL}));
    aember_json_free(result);
    free(input);
    free(graph_text);
    free(report_text);
    aember_json_free(report);
    aember_json_free(graph);
}

/// @brief Yarn's audit output into advisories.
static aember_json_t *yarn_advisories(const char *output, int status, bool modern, const aember_json_t *graph, bool *read) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    *read = node_write_yarn_audit(&writer, output, strlen(output), status, modern, graph);
    aember_json_end_array(&writer);
    return written(&writer);
}

/// @brief Yarn 1's and Yarn 2+'s audits.
static void test_yarn_audits(void) {
    test_host_reset();
    aember_json_t *classic = yarn_fixture_graph("yarn-lock-v1.lock", FOLDER);
    char *output = read_fixture("yarn-audit-v1.ndjson", NULL);
    bool read = false;
    aember_json_t *advisories = yarn_advisories(output, 12, false, classic, &read);
    CHECK(read);
    CHECK(aember_json_count(advisories) == 5);
    CHECK(all_on(advisories, "lodash@4.17.15"));
    CHECK(same(aember_json_get_string(aember_json_at(advisories, 0), "identifier"), "GHSA-35jh-r3h4-6jhm"));
    aember_json_free(advisories);
    free(output);
    aember_json_t *modern = yarn_fixture_graph("yarn-lock-berry.lock", FOLDER);
    output = read_fixture("yarn-audit-berry.ndjson", NULL);
    advisories = yarn_advisories(output, 1, true, modern, &read);
    CHECK(read);
    CHECK(aember_json_count(advisories) == 5);
    CHECK(all_on(advisories, "lodash@npm:4.17.15"));
    const aember_json_t *first = aember_json_at(advisories, 0);
    CHECK(same(aember_json_get_string(first, "title"), "Command Injection in lodash"));
    CHECK(same(aember_json_get_string(first, "severity"), "high"));
    CHECK(same(aember_json_get_string(first, "url"), "https://github.com/advisories/GHSA-35jh-r3h4-6jhm"));
    aember_json_free(advisories);
    free(output);
    // A clean audit may print nothing; a failed one with no report is a
    // problem
    advisories = yarn_advisories("", 0, true, modern, &read);
    CHECK(read && aember_json_count(advisories) == 0);
    aember_json_free(advisories);
    advisories = yarn_advisories("boom", 1, true, modern, &read);
    CHECK(!read);
    aember_json_free(advisories);
    advisories = yarn_advisories("{\"type\":\"error\",\"data\":\"no lockfile\"}", 1, false, classic, &read);
    CHECK(!read);
    aember_json_free(advisories);
    CHECK(strings_equal_list(yarn_audit_arguments(true), (const char *const[]){"npm", "audit", "--all", "--recursive", "--json", NULL}));
    CHECK(strings_equal_list(yarn_audit_arguments(false), (const char *const[]){"audit", "--json", NULL}));
    aember_json_free(modern);
    aember_json_free(classic);
}

/// @brief Checks ask the registry for the direct dependencies from it.
static void test_checks_ask_the_registry_for_direct_dependencies(void) {
    test_host_reset();
    aember_json_t *graph = pnpm_fixture_graph("pnpm-lock-v9.yaml", FOLDER);
    aember_strings_t ids;
    aember_strings_init(&ids);
    node_checked_packages(graph, &ids);
    // localkit is a folder, not from the registry
    const char *const names[] = {"chalk", "lodash", "react", "react-dom", "@types/node", "is-number"};
    CHECK(ids.count == 6);
    for (size_t i = 0; i < 6 && i < ids.count; i++) {
        CHECK(same(aember_json_get_string(graph_package(graph, ids.items[i]), "name"), names[i]));
    }
    aember_strings_free(&ids);
    aember_json_free(graph);
    graph = yarn_fixture_graph("yarn-lock-berry.lock", FOLDER);
    aember_strings_init(&ids);
    node_checked_packages(graph, &ids);
    CHECK(ids.count == 6);
    aember_strings_free(&ids);
    aember_json_free(graph);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_reads_yaml_as_lockfiles_write_it();
    test_reads_yarn_classic_format();
    test_unquotes_scalars();
    test_chooses_the_tool_for_a_package_json();
    test_tells_yarn_versions_apart();
    test_path_requirements();
    test_pnpm9_graph();
    test_pnpm6_graph_matches_pnpm9();
    test_pnpm_keys_and_store_folders();
    test_pnpm_checkouts_and_links();
    test_pnpm_without_a_lockfile();
    test_pnpm_commands();
    test_yarn_classic_graph();
    test_yarn_modern_graph();
    test_yarn_checkouts_only_for_the_version_installed();
    test_yarn_commands();
    test_read_graph_runs_no_tool();
    test_pnpm_audit();
    test_yarn_audits();
    test_checks_ask_the_registry_for_direct_dependencies();
    test_host_free();
    return finish("node_managers_test");
}
