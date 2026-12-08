/**
    @file npm_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for npm: its graph, commands and the registry's answers.
    @details
    The cases of the Swift pack's NPMBackendTests, NPMCommandTests and
    NPMRegistrySearchTests: package.json's sections, package-lock.json
    resolved as Node resolves, links, checkouts, the declaration line,
    every change's command, and the registry's search and abbreviated
    metadata, read from saved answers and asked of the host.
*/

#include "node_checks.h"
#include "node_test_support.h"

/// The folder the fixtures' graph is read in
#define FOLDER "/work/web"

/// @brief The fixtures' graph, as JSON.
static aember_json_t *fixture_graph(const char *folder, bool locked) {
    aember_json_t *manifest = fixture_json("npm-package.json");
    aember_json_t *lock = locked ? fixture_json("npm-package-lock-v3.json") : NULL;
    node_graph_t graph;
    npm_graph(test_host_call("{}"), manifest, lock, folder, &graph);
    aember_json_free(lock);
    aember_json_free(manifest);
    return graph_json(&graph);
}

/// @brief package.json's sections are kinds.
static void test_sections_are_kinds(void) {
    aember_json_t *manifest = fixture_json("npm-package.json");
    node_dependencies_t list = {0};
    CHECK(node_dependencies_of(manifest, &list));
    const char *const names[] = {"clsx", "local-kit", "react", "react-dom", "@typescript-eslint/typescript-estree", "typescript"};
    const char *const kinds[] = {"normal", "normal", "normal", "normal", "dev", "dev"};
    CHECK(list.count == 6);
    for (size_t i = 0; i < 6 && i < list.count; i++) {
        CHECK(same(list.items[i].name, names[i]));
        CHECK(same(list.items[i].kind, kinds[i]));
    }
    CHECK(list.count > 2 && same(list.items[1].rule_type, "path") && same(list.items[1].rule_value, "../local-kit"));
    CHECK(list.count > 2 && same(list.items[2].rule_type, "requirement") && same(list.items[2].rule_value, "^19.0.0"));
    node_dependencies_free(&list);
    aember_json_free(manifest);
}

/// @brief The lockfile resolves as Node does.
static void test_lockfile_resolves_as_node_does(void) {
    test_host_reset();
    aember_json_t *graph = fixture_graph(FOLDER, true);
    CHECK(same(aember_json_get_string(graph, "rootName"), "web-app"));
    CHECK(aember_json_bool(aember_json_get(graph, "isResolved"), false));
    CHECK(fields_are(aember_json_get(graph, "dependencies"), "resolvedID", (const char *const[]){"node_modules/clsx", "node_modules/local-kit", "node_modules/react", "node_modules/react-dom", "node_modules/@typescript-eslint/typescript-estree", "node_modules/typescript", NULL}));
    // Its own nested copy, not the top-level one
    CHECK(children_are(graph, "node_modules/@typescript-eslint/typescript-estree", "id", (const char *const[]){"node_modules/@typescript-eslint/typescript-estree/node_modules/brace-expansion", NULL}));
    // The nested copy finds balanced-match at the top
    CHECK(children_are(graph, "node_modules/@typescript-eslint/typescript-estree/node_modules/brace-expansion", "id", (const char *const[]){"node_modules/balanced-match", NULL}));
    // Peer dependencies count
    CHECK(children_are(graph, "node_modules/react-dom", "id", (const char *const[]){"node_modules/scheduler", "node_modules/react", NULL}));
    const aember_json_t *nested = graph_package(graph, "node_modules/@typescript-eslint/typescript-estree/node_modules/brace-expansion");
    CHECK(same(aember_json_get_string(nested, "name"), "brace-expansion"));
    CHECK(same(aember_json_get_string(nested, "version"), "2.0.2"));
    CHECK(same(aember_json_get_string(graph_package(graph, "node_modules/@typescript-eslint/typescript-estree"), "name"), "@typescript-eslint/typescript-estree"));
    CHECK(indirect_are(graph, "version", (const char *const[]){"1.0.2", "1.1.12", "2.0.2", "0.27.0", NULL}));
    aember_json_free(graph);
}

/// @brief A link takes its target's version and dependencies.
static void test_links_take_their_target(void) {
    test_host_reset();
    aember_json_t *graph = fixture_graph(FOLDER, true);
    const aember_json_t *link = graph_package(graph, "node_modules/local-kit");
    CHECK(link != NULL);
    CHECK(same(aember_json_get_string(link, "version"), "2.0.0"));
    CHECK(source_is(link, "path", "../local-kit"));
    CHECK(strings_are(aember_json_get(link, "dependencies"), (const char *const[]){"node_modules/clsx", NULL}));
    // The link's target isn't a package of its own
    CHECK(graph_package(graph, "../local-kit") == NULL);
    aember_json_free(graph);
}

/// @brief Checkouts only for what is installed.
static void test_checkouts_only_when_installed(void) {
    test_host_reset();
    char *root = temp_folder();
    temp_write(root, "node_modules/react/package.json", "{}");
    aember_json_t *graph = fixture_graph(root, true);
    char *react = aember_path_join(root, "node_modules/react");
    CHECK(same(aember_json_get_string(graph_package(graph, "node_modules/react"), "checkout"), react));
    CHECK(aember_json_get_string(graph_package(graph, "node_modules/clsx"), "checkout") == NULL);
    free(react);
    aember_json_free(graph);
    temp_remove(root);
}

/// @brief Without a lockfile nothing is resolved.
static void test_without_a_lockfile(void) {
    test_host_reset();
    aember_json_t *graph = fixture_graph(FOLDER, false);
    CHECK(!aember_json_bool(aember_json_get(graph, "isResolved"), true));
    CHECK(aember_json_count(aember_json_get(graph, "packages")) == 0);
    const aember_json_t *dependencies = aember_json_get(graph, "dependencies");
    CHECK(aember_json_count(dependencies) == 6);
    for (size_t i = 0; i < aember_json_count(dependencies); i++) {
        CHECK(aember_json_get_string(aember_json_at(dependencies, i), "resolvedID") == NULL);
    }
    aember_json_free(graph);
}

/// @brief Lockfile keys and Node's lookup.
static void test_keys_and_lookup(void) {
    char *name = npm_name_of_key("node_modules/a/node_modules/@s/b");
    CHECK(same(name, "@s/b"));
    free(name);
    aember_json_t *packages = json("{\"node_modules/x\": {}, \"node_modules/a/node_modules/x\": {}, \"node_modules/a\": {}}");
    char *found = npm_resolve("x", "node_modules/a", packages);
    CHECK(same(found, "node_modules/a/node_modules/x"));
    free(found);
    found = npm_resolve("x", "node_modules/b", packages);
    CHECK(same(found, "node_modules/x"));
    free(found);
    found = npm_resolve("x", "", packages);
    CHECK(same(found, "node_modules/x"));
    free(found);
    found = npm_resolve("y", "node_modules/a", packages);
    CHECK(found == NULL);
    free(found);
    aember_json_free(packages);
}

/// @brief read_graph reads the files and runs nothing.
static void test_read_graph_runs_no_tool(void) {
    test_host_reset();
    char *root = temp_folder();
    char *manifest_text = read_fixture("npm-package.json", NULL);
    char *lock_text = read_fixture("npm-package-lock-v3.json", NULL);
    temp_write(root, "package.json", manifest_text);
    temp_write(root, "package-lock.json", lock_text);
    char *input = aember_format("{\"manifest\": \"%s/package.json\"}", root);
    aember_status_t status;
    aember_json_t *graph = test_host_invoke(npm_read_graph, input, &status);
    CHECK(status == AEMBER_OK);
    CHECK(aember_json_count(aember_json_get(graph, "dependencies")) == 6);
    CHECK(test_host_run_count() == 0);
    aember_json_free(graph);
    temp_write(root, "package.json", "not json");
    aember_json_t *error = test_host_invoke(npm_read_graph, input, &status);
    CHECK(status == AEMBER_FAILED);
    CHECK(error_is(error, "unreadable"));
    CHECK(same(aember_json_get_string(error, "message"), "Couldn't read package.json"));
    aember_json_free(error);
    // The lockfiles and the manifest a folder has
    aember_json_t *lockfiles = test_host_invoke(npm_lockfiles, input, NULL);
    char *lock_path = aember_path_join(root, "package-lock.json");
    CHECK(strings_are(lockfiles, (const char *const[]){lock_path, NULL}));
    free(lock_path);
    aember_json_free(lockfiles);
    free(input);
    free(lock_text);
    free(manifest_text);
    temp_remove(root);
}

/// @brief The line declaring a dependency in package.json.
static void test_declaration_in_package_json(void) {
    char *text = read_fixture("npm-package.json", NULL);
    long react = node_declaration_line(text, "react", "normal");
    long typescript = node_declaration_line(text, "typescript", "dev");
    // The lines, counted from 1
    long line = 1;
    const char *react_line = NULL;
    const char *typescript_line = NULL;
    for (const char *c = text; *c != '\0'; c++) {
        if (line == react && react_line == NULL) {
            react_line = c;
        }
        if (line == typescript && typescript_line == NULL) {
            typescript_line = c;
        }
        if (*c == '\n') {
            line++;
        }
    }
    CHECK(react > 0 && react_line != NULL && strncmp(strstr(react_line, "\""), "\"react\":", 8) == 0);
    CHECK(typescript > 0 && typescript_line != NULL && strncmp(strstr(typescript_line, "\""), "\"typescript\":", 13) == 0);
    CHECK(node_declaration_line(text, "typescript", "normal") == 0);
    // Through the backend's function
    test_host_reset();
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "manifest", "/work/package.json");
    aember_json_key(&writer, "dependency");
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "name", "typescript");
    aember_json_field_string(&writer, "kind", "dev");
    aember_json_end_object(&writer);
    aember_json_field_string(&writer, "manifestText", text);
    aember_json_end_object(&writer);
    size_t length = 0;
    const char *written_text = aember_json_writer_text(&writer, &length);
    char *input = aember_copy(written_text, length);
    aember_json_writer_free(&writer);
    aember_json_t *reply = test_host_invoke(node_reply_declaration_line, input, NULL);
    CHECK(aember_json_integer(reply, 0) == typescript);
    aember_json_free(reply);
    free(input);
    free(text);
}

/// The commands' graph: react, vite (dev) and fsevents (optional)
static const char *const npm_graph_json = "{\"rootName\": \"site\", \"dependencies\": [{\"name\": \"react\", \"rule\": {\"type\": \"requirement\", \"value\": \"^18.2.0\"}, \"kind\": \"normal\"}, {\"name\": \"vite\", \"rule\": {\"type\": \"requirement\", \"value\": \"^5.0.0\"}, \"kind\": \"dev\"}, {\"name\": \"fsevents\", \"rule\": {\"type\": \"requirement\", \"value\": \"^2.3.0\"}, \"kind\": \"optional\"}], \"packages\": [], \"members\": []}";

/// @brief Whether a change's command is a line.
static bool npm_command_is(const char *change, const char *const *expected) {
    aember_status_t status;
    aember_json_t *reply = command_for(npm_command, "/work/App/package.json", change, npm_graph_json, NULL, &status);
    bool equal = status == AEMBER_OK && command_is(reply, expected) && aember_json_is_null(aember_json_get(reply, "manifestText"));
    aember_json_free(reply);
    return equal;
}

/// @brief Whether a change is refused with an error.
static bool npm_refuses(const char *change, const char *code) {
    aember_status_t status;
    aember_json_t *reply = command_for(npm_command, "/work/App/package.json", change, npm_graph_json, NULL, &status);
    bool refused = status == AEMBER_FAILED && error_is(reply, code);
    aember_json_free(reply);
    return refused;
}

/// @brief npm installs, uninstalls and updates.
static void test_npm_installs_uninstalls_and_updates(void) {
    test_host_reset();
    CHECK(npm_command_is("{\"type\": \"add\", \"spec\": {\"name\": \"lodash\", \"rule\": null}, \"kind\": \"normal\"}", (const char *const[]){"npm", "install", "lodash", NULL}));
    CHECK(npm_command_is("{\"type\": \"add\", \"spec\": {\"name\": \"lodash\", \"rule\": {\"type\": \"requirement\", \"value\": \"^4.17.0\"}}, \"kind\": \"dev\"}", (const char *const[]){"npm", "install", "lodash@^4.17.0", "--save-dev", NULL}));
    CHECK(npm_command_is("{\"type\": \"add\", \"spec\": {\"name\": \"lodash\", \"rule\": {\"type\": \"exact\", \"value\": \"4.17.21\"}}, \"kind\": \"optional\"}", (const char *const[]){"npm", "install", "lodash@4.17.21", "--save-exact", "--save-optional", NULL}));
    CHECK(npm_command_is("{\"type\": \"add\", \"spec\": {\"name\": \"kit\", \"rule\": {\"type\": \"path\", \"value\": \"../kit\"}}, \"kind\": \"normal\"}", (const char *const[]){"npm", "install", "../kit", NULL}));
    CHECK(npm_refuses("{\"type\": \"add\", \"spec\": {\"name\": \"lodash\", \"rule\": null}, \"kind\": \"build\"}", "cannotMake"));
    CHECK(npm_command_is("{\"type\": \"remove\", \"name\": \"react\", \"kind\": \"normal\"}", (const char *const[]){"npm", "uninstall", "react", NULL}));
    CHECK(npm_command_is("{\"type\": \"update\", \"names\": [\"react\"]}", (const char *const[]){"npm", "update", "react", NULL}));
    CHECK(npm_command_is("{\"type\": \"resolve\"}", (const char *const[]){"npm", "install", NULL}));
}

/// @brief A rule change keeps the dependency's section.
static void test_npm_rule_change_keeps_the_section(void) {
    test_host_reset();
    CHECK(npm_command_is("{\"type\": \"changeRule\", \"name\": \"vite\", \"kind\": \"dev\", \"rule\": {\"type\": \"requirement\", \"value\": \"^5.4.0\"}}", (const char *const[]){"npm", "install", "vite@^5.4.0", "--save-dev", NULL}));
    CHECK(npm_command_is("{\"type\": \"changeRule\", \"name\": \"react\", \"kind\": \"normal\", \"rule\": {\"type\": \"requirement\", \"value\": \"18.3.1\"}}", (const char *const[]){"npm", "install", "react@18.3.1", NULL}));
}

/// @brief Values that read as options are refused.
static void test_option_like_values_are_refused(void) {
    test_host_reset();
    aember_status_t status;
    aember_json_t *reply = command_for(npm_command, "/work/App/package.json", "{\"type\": \"remove\", \"name\": \"--global\", \"kind\": \"normal\"}", npm_graph_json, NULL, &status);
    CHECK(status == AEMBER_FAILED);
    CHECK(error_is(reply, "invalidArgument"));
    CHECK(same(aember_json_get_string(reply, "value"), "--global"));
    aember_json_free(reply);
}

/// @brief The registry's search answer, in its order.
static void test_npm_search_parses(void) {
    aember_json_t *answer = fixture_json("npm-search.json");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    CHECK(node_write_search(&writer, answer));
    aember_json_t *results = written(&writer);
    CHECK(fields_are(results, "name", (const char *const[]){"pad-left", "@stdlib/string-left-pad", "lpad", NULL}));
    CHECK(same(aember_json_get_string(aember_json_at(results, 1), "latestVersion"), "0.2.3"));
    CHECK(same(aember_json_get_string(aember_json_at(results, 2), "summary"), "Left-pad each line in a string"));
    aember_json_free(results);
    aember_json_free(answer);
    // An answer without objects doesn't read
    aember_json_t *empty = json("{}");
    aember_json_writer_init(&writer);
    CHECK(!node_write_search(&writer, empty));
    aember_json_writer_free(&writer);
    aember_json_free(empty);
}

/// @brief Versions put the latest tag first.
static void test_npm_versions_put_latest_first(void) {
    aember_json_t *saved = fixture_json("npm-abbrev.json");
    aember_strings_t versions;
    aember_strings_init(&versions);
    CHECK(node_parse_versions(saved, &versions));
    CHECK(versions.count == 15);
    CHECK(versions.count > 0 && same(versions.items[0], "1.3.0"));
    aember_strings_free(&versions);
    aember_json_free(saved);
    // A newer pre-release stays after the latest tag
    aember_json_t *object = json("{\"dist-tags\": {\"latest\": \"2.0.0\"}, \"versions\": {\"1.0.0\": {}, \"2.0.0\": {}, \"3.0.0-beta.1\": {}}}");
    aember_strings_init(&versions);
    CHECK(node_parse_versions(object, &versions));
    CHECK(list_is(&versions, (const char *const[]){"2.0.0", "3.0.0-beta.1", "1.0.0", NULL}));
    aember_strings_free(&versions);
    aember_json_free(object);
    aember_json_t *none = json("{\"name\": \"x\"}");
    aember_strings_init(&versions);
    CHECK(!node_parse_versions(none, &versions));
    aember_strings_free(&versions);
    aember_json_free(none);
}

/// @brief A scoped package's address keeps its @.
static void test_details_url(void) {
    char *url = node_details_url("https://npm.test", "@types/node");
    CHECK(same(url, "https://npm.test/@types%2Fnode"));
    free(url);
    url = node_details_url("https://npm.test", "left pad");
    CHECK(same(url, "https://npm.test/left%20pad"));
    free(url);
    char *host = node_url_host("https://user@registry.npmjs.org:443/-/v1/search");
    CHECK(same(host, "registry.npmjs.org"));
    free(host);
}

/// @brief Search and details asked of the registry through the host.
static void test_search_through_the_host(void) {
    test_host_reset();
    char *answer = read_fixture("npm-search.json", NULL);
    test_host_answer_http("/-/v1/search", AEMBER_OK, 200, answer);
    test_host_answer_http("/@types%2Fnode", AEMBER_OK, 200, "{\"dist-tags\": {\"latest\": \"1.0.0\"}, \"versions\": {\"1.0.0\": {}}}");
    test_host_answer_http("/private-thing", AEMBER_OK, 401, "");
    test_host_answer_http("/broken", AEMBER_OK, 500, "");
    test_host_answer_http("/garbled", AEMBER_OK, 200, "[1]");
    test_host_answer_http("/away", AEMBER_FAILED, 0, NULL);
    aember_status_t status;
    aember_json_t *reply = test_host_invoke(node_search, "{\"source\": \"search\", \"folder\": \"/work\", \"query\": \"left pad\"}", &status);
    CHECK(status == AEMBER_OK);
    CHECK(same(test_host_last_url(), "https://registry.npmjs.org/-/v1/search?size=25&text=left%20pad"));
    CHECK(aember_json_count(aember_json_get(reply, "results")) == 3);
    CHECK(aember_json_is_null(aember_json_get(reply, "listDate")));
    aember_json_free(reply);
    reply = test_host_invoke(node_search_details, "{\"source\": \"search\", \"folder\": \"/work\", \"result\": {\"name\": \"@types/node\", \"location\": \"@types/node\", \"summary\": \"Types\"}}", &status);
    CHECK(status == AEMBER_OK);
    CHECK(same(test_host_last_url(), "https://registry.npmjs.org/@types%2Fnode"));
    CHECK(same(test_host_last_accept(), "application/vnd.npm.install-v1+json"));
    CHECK(strings_are(aember_json_get(reply, "versions"), (const char *const[]){"1.0.0", NULL}));
    CHECK(same(aember_json_get_string(reply, "summary"), "Types"));
    CHECK(aember_json_count(aember_json_get(reply, "products")) == 0);
    aember_json_free(reply);
    // The registry's errors
    const char *const locations[] = {"private-thing", "broken", "garbled", "away"};
    const char *const codes[] = {"needsLogin", "status", "unreadable", "offline"};
    const char *const messages[] = {"registry.npmjs.org needs a login; type the version.", "registry.npmjs.org answered with error 500.", "Couldn\xE2\x80\x99t read the answer from registry.npmjs.org.", "Couldn\xE2\x80\x99t reach registry.npmjs.org."};
    for (size_t i = 0; i < 4; i++) {
        char *input = aember_format("{\"result\": {\"name\": \"%s\", \"location\": \"%s\"}}", locations[i], locations[i]);
        reply = test_host_invoke(node_search_details, input, &status);
        CHECK(status == AEMBER_FAILED);
        CHECK(same(aember_json_get_string(reply, "error"), codes[i]));
        CHECK(same(aember_json_get_string(reply, "message"), messages[i]));
        free(input);
        if (i == 1) {
            CHECK(aember_json_integer(aember_json_get(reply, "status"), 0) == 500);
        }
        aember_json_free(reply);
    }
    free(answer);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_sections_are_kinds();
    test_lockfile_resolves_as_node_does();
    test_links_take_their_target();
    test_checkouts_only_when_installed();
    test_without_a_lockfile();
    test_keys_and_lookup();
    test_read_graph_runs_no_tool();
    test_declaration_in_package_json();
    test_npm_installs_uninstalls_and_updates();
    test_npm_rule_change_keeps_the_section();
    test_option_like_values_are_refused();
    test_npm_search_parses();
    test_npm_versions_put_latest_first();
    test_details_url();
    test_search_through_the_host();
    test_host_free();
    return finish("npm_test");
}
