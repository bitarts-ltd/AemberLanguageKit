/**
    @file typescript_pack_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for typescript_pack.c: the descriptor, and the functions
    of its language server, build system and output parser.
    @details
    The cases of the Swift pack's TypeScriptPackTests, and
    NodePackageManagersTests' addPanelAndUpdatesTreatThemAsNPM: the three
    languages, the two servers and tsc's version check through the
    host's run, the tools, the build system's detection and commands, the
    output parser through its functions, and the three backends declared.
*/

#include "aember_pack.h"
#include "test_host.h"
#include "test_support.h"

const aember_pack_t *aember_pack_entry(const aember_host_t *host);

/// @brief A NULL-ended list's length.
static size_t length_of(const void *const *list) {
    size_t count = 0;
    while (list != NULL && list[count] != NULL) {
        count++;
    }
    return count;
}

/// @brief Whether a NULL-ended list of strings is exactly another.
static bool strings_equal(const char *const *list, const char *const *expected) {
    size_t count = length_of((const void *const *)expected);
    if (length_of((const void *const *)list) != count) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if (!same(list[i], expected[i])) {
            return false;
        }
    }
    return true;
}

/// @brief A language of the pack, by id.
static const aember_language_t *language(const char *id) {
    const aember_pack_t *pack = aember_pack_entry(NULL);
    for (size_t i = 0; pack->languages[i] != NULL; i++) {
        if (same(pack->languages[i]->id, id)) {
            return pack->languages[i];
        }
    }
    return NULL;
}

/// @brief A pair list's value for a key.
static const char *pair_value(const aember_pair_t *pairs, const char *key) {
    for (size_t i = 0; pairs != NULL && pairs[i].key != NULL; i++) {
        if (same(pairs[i].key, key)) {
            return pairs[i].value;
        }
    }
    return NULL;
}

/// @brief The pack's manifest.
static void test_manifest(void) {
    const aember_pack_t *pack = aember_pack_entry(NULL);
    CHECK(pack->abi_major == AEMBER_PACK_ABI_MAJOR);
    CHECK(pack->abi_minor == AEMBER_PACK_ABI_MINOR);
    CHECK(same(pack->id, "typescript"));
    CHECK(same(pack->name.english, "TypeScript"));
    CHECK(same(pack->version, "2.0.0"));
    CHECK(same(pack->summary.english, "TypeScript and JavaScript files, their language servers, and npm, pnpm and Yarn"));
    CHECK(same(pair_value(pack->summary.translations, "de"), "TypeScript- und JavaScript-Dateien, ihre Sprachserver sowie npm, pnpm und Yarn"));
    CHECK(same(pack->author, "BitArts"));
    CHECK(same(pack->homepage, "https://bitarts.us/aember"));
}

/// @brief The three languages, their grammars and queries.
static void test_defines_three_languages(void) {
    const aember_pack_t *pack = aember_pack_entry(NULL);
    CHECK(length_of((const void *const *)pack->languages) == 3);
    const aember_language_t *javascript = language("javascript");
    const aember_language_t *typescript = language("typescript");
    const aember_language_t *tsx = language("tsx");
    CHECK(javascript != NULL && typescript != NULL && tsx != NULL);
    if (javascript == NULL || typescript == NULL || tsx == NULL) {
        return;
    }
    CHECK(same(pair_value(javascript->lsp_language_ids_by_extension, "jsx"), "javascriptreact"));
    CHECK(same(javascript->lsp_language_id, "javascript"));
    CHECK(same(tsx->lsp_language_id, "typescriptreact"));
    CHECK(same(typescript->lsp_language_id, "typescript"));
    CHECK(same(typescript->inherits_queries_from, "javascript"));
    CHECK(same(tsx->inherits_queries_from, "javascript"));
    CHECK(javascript->inherits_queries_from == NULL);
    CHECK(strings_equal(javascript->extensions, (const char *const[]){"js", "mjs", "cjs", "jsx", NULL}));
    CHECK(strings_equal(javascript->shebang_interpreters, (const char *const[]){"node", NULL}));
    CHECK(strings_equal(typescript->extensions, (const char *const[]){"ts", NULL}));
    CHECK(strings_equal(tsx->extensions, (const char *const[]){"tsx", NULL}));
    CHECK(javascript->grammar_abi == 14);
    CHECK(typescript->grammar_abi == 15);
    CHECK(tsx->grammar_abi == 14);
    CHECK(same(javascript->display_name.english, "JavaScript"));
    CHECK(same(typescript->display_name.english, "TypeScript"));
    CHECK(same(tsx->display_name.english, "TSX"));
    const aember_language_t *all[] = {javascript, typescript, tsx};
    for (size_t i = 0; i < 3; i++) {
        CHECK(all[i]->grammar != NULL && all[i]->grammar() != NULL);
        CHECK(all[i]->queries.highlights != NULL && all[i]->queries.highlights[0] != '\0');
        CHECK(same(all[i]->line_comment, "//"));
        CHECK(same(all[i]->block_comment_start, "/*"));
        CHECK(same(all[i]->block_comment_end, "*/"));
        CHECK(same(all[i]->doc_comment, "/**"));
        CHECK(all[i]->code_graph != NULL);
    }
    // The grammars are distinct
    CHECK(javascript->grammar() != typescript->grammar());
    CHECK(typescript->grammar() != tsx->grammar());
    // The query holds "??=", which a C compiler would read as a trigraph
    CHECK(strstr(javascript->queries.highlights, "\"?\?=\"") != NULL);
}

/// @brief The code graph rules, as PackCodeGraph.swift has them.
static void test_code_graph(void) {
    const aember_code_graph_t *javascript = language("javascript")->code_graph;
    const aember_code_graph_t *typescript = language("typescript")->code_graph;
    const aember_code_graph_t *tsx = language("tsx")->code_graph;
    size_t count = 0;
    while (javascript->symbols[count].node_type != NULL) {
        count++;
    }
    CHECK(count == 7);
    CHECK(same(javascript->symbols[1].node_type, "class_declaration") && javascript->symbols[1].kind == AEMBER_SYMBOL_CLASS);
    CHECK(same(javascript->symbols[4].node_type, "method_definition") && javascript->symbols[4].kind == AEMBER_SYMBOL_METHOD);
    count = 0;
    while (typescript->symbols[count].node_type != NULL) {
        count++;
    }
    CHECK(count == 10);
    CHECK(same(typescript->symbols[2].node_type, "enum_declaration") && typescript->symbols[2].kind == AEMBER_SYMBOL_ENUM);
    CHECK(same(typescript->symbols[4].node_type, "interface_declaration") && typescript->symbols[4].kind == AEMBER_SYMBOL_INTERFACE);
    CHECK(same(typescript->symbols[7].node_type, "type_alias_declaration") && typescript->symbols[7].kind == AEMBER_SYMBOL_TYPE_ALIAS);
    CHECK(tsx->symbols == typescript->symbols);
    const aember_code_graph_t *graphs[] = {javascript, typescript, tsx};
    for (size_t i = 0; i < 3; i++) {
        CHECK(strings_equal(graphs[i]->imports, (const char *const[]){"import_statement", NULL}));
        CHECK(strings_equal(graphs[i]->anonymous_functions, (const char *const[]){"arrow_function", "function_expression", "generator_function", NULL}));
        CHECK(same(graphs[i]->first_declarators[0].key, "variable_declarator") && same(graphs[i]->first_declarators[0].value, "lexical_declaration"));
        CHECK(same(graphs[i]->first_declarators[1].key, "variable_declarator") && same(graphs[i]->first_declarators[1].value, "variable_declaration"));
        CHECK(graphs[i]->first_declarators[2].key == NULL);
    }
}

/// @brief tsc first, then typescript-language-server.
static void test_prefers_native_tsc(void) {
    const aember_pack_t *pack = aember_pack_entry(NULL);
    const aember_language_server_t *const *servers = pack->language_servers;
    CHECK(length_of((const void *const *)servers) == 2);
    CHECK(same(servers[0]->name, "tsc"));
    CHECK(same(servers[1]->name, "typescript-language-server"));
    CHECK(servers[0]->priority < servers[1]->priority);
    CHECK(strings_equal(servers[0]->arguments, (const char *const[]){"--lsp", "--stdio", NULL}));
    CHECK(strings_equal(servers[1]->arguments, (const char *const[]){"--stdio", NULL}));
    const char *const npm_directories[] = {"~/.npm-global/bin", "~/.volta/bin", "~/.nvm/versions/node/*/bin", NULL};
    const char *const languages[] = {"typescript", "javascript", "typescriptreact", "javascriptreact", NULL};
    for (size_t i = 0; i < 2; i++) {
        CHECK(strings_equal(servers[i]->search_directories, npm_directories));
        CHECK(strings_equal(servers[i]->languages, languages));
        CHECK(same(servers[i]->tool, servers[i]->name));
        CHECK(servers[i]->install_guidance.translations != NULL);
    }
    CHECK(servers[0]->accepts != NULL);
    CHECK(servers[1]->accepts == NULL);
    CHECK(strstr(servers[0]->install_guidance.english, "brew install typescript") != NULL);
    // A path that doesn't run isn't accepted
    test_host_reset();
    aember_json_t *reply = test_host_invoke(servers[0]->accepts, "{\"path\": \"/nonexistent/tsc\"}", NULL);
    CHECK(aember_json_type(reply) == AEMBER_JSON_BOOL && !aember_json_bool(reply, true));
    aember_json_free(reply);
}

/// @brief tsc's version, asked of the host's tsc with its folder first on
/// the PATH.
static void test_asks_the_hosts_tsc_for_its_version(void) {
    aember_call_fn accepts = aember_pack_entry(NULL)->language_servers[0]->accepts;
    test_host_reset();
    test_host_answer_run("/x/new/tsc --version", 0, "Version 7.0.2\n", NULL, false);
    test_host_answer_run("/x/old/tsc --version", 0, "Version 5.6.3\n", NULL, false);
    test_host_answer_run("/x/bad/tsc --version", 1, "Version 7.0.2\n", NULL, false);
    test_host_answer_run("/x/slow/tsc --version", 0, "Version 7.0.2\n", NULL, true);
    aember_json_t *reply = test_host_invoke(accepts, "{\"path\": \"/x/new/tsc\"}", NULL);
    CHECK(aember_json_bool(reply, false));
    aember_json_free(reply);
    const test_launch_t *launch = test_host_last_launch();
    CHECK(same(launch->command, "/x/new/tsc --version"));
    CHECK(same(launch->path_prefix, "/x/new"));
    CHECK(launch->error_output == AEMBER_ERROR_DISCARDED);
    CHECK(launch->timeout_ms == 30000);
    const char *refused[] = {"{\"path\": \"/x/old/tsc\"}", "{\"path\": \"/x/bad/tsc\"}", "{\"path\": \"/x/slow/tsc\"}", "{}"};
    for (size_t i = 0; i < 4; i++) {
        reply = test_host_invoke(accepts, refused[i], NULL);
        CHECK(aember_json_type(reply) == AEMBER_JSON_BOOL && !aember_json_bool(reply, true));
        aember_json_free(reply);
    }
}

/// @brief The tools both servers name.
static void test_tools(void) {
    const aember_tool_t *const *tools = aember_pack_entry(NULL)->tools;
    CHECK(length_of((const void *const *)tools) == 2);
    CHECK(same(tools[0]->id, "tsc"));
    CHECK(same(tools[1]->id, "typescript-language-server"));
    for (size_t i = 0; i < 2; i++) {
        CHECK(tools[i]->kind == AEMBER_TOOL_MANAGED);
        CHECK(tools[i]->source == AEMBER_SOURCE_NPM);
        CHECK(tools[i]->version != NULL && tools[i]->version[0] != '\0');
        CHECK(strings_equal(tools[i]->project_paths, (const char *const[]){"node_modules/.bin", NULL}));
        CHECK(tools[i]->guidance != NULL && tools[i]->guidance[0] != NULL);
    }
    CHECK(same(tools[0]->package, "typescript"));
    CHECK(same(tools[0]->executable, "tsc"));
    CHECK(same(tools[0]->path_setting, "tscPath"));
    CHECK(same(tools[1]->package, "typescript-language-server"));
    CHECK(same(tools[1]->path_setting, "typescriptLanguageServerPath"));
    // The managed tsc must be one the server accepts
    CHECK(atoi(tools[0]->version) >= 7);
}

/// @brief A step's executable and arguments, as one line.
static bool step_is(const aember_json_t *command, const char *const *expected) {
    const aember_json_t *steps = aember_json_get(command, "steps");
    if (aember_json_count(steps) != 1) {
        return false;
    }
    const aember_json_t *step = aember_json_at(steps, 0);
    return same(aember_json_get_string(step, "executable"), expected[0]) && strings_are(aember_json_get(step, "arguments"), expected + 1);
}

/// @brief Builds with tsc, tests with npm test.
static void test_builds_with_tsc_and_tests_with_npm(void) {
    const aember_build_system_t *system = aember_pack_entry(NULL)->build_systems[0];
    CHECK(same(system->id, "typescript"));
    CHECK(system->priority == 700);
    CHECK(system->compilation_database == NULL);
    test_host_reset();
    aember_json_t *command = test_host_invoke(system->command, "{\"action\": \"build\", \"filter\": null, \"outputDirectory\": \"/work\"}", NULL);
    CHECK(step_is(command, (const char *const[]){"npx", "tsc", "--noEmit", "--pretty", "false", NULL}));
    CHECK(same(aember_json_get_string(command, "environment"), "typescript"));
    CHECK(aember_json_is_null(aember_json_get(command, "report")));
    aember_json_free(command);
    command = test_host_invoke(system->command, "{\"action\": \"test\", \"filter\": \"x\", \"outputDirectory\": \"/work\"}", NULL);
    CHECK(step_is(command, (const char *const[]){"npm", "test", "--", "x", NULL}));
    aember_json_free(command);
    command = test_host_invoke(system->command, "{\"action\": \"test\", \"outputDirectory\": \"/work\"}", NULL);
    CHECK(step_is(command, (const char *const[]){"npm", "test", NULL}));
    aember_json_free(command);
}

/// @brief Detected by tsconfig.json or jsconfig.json in the root.
static void test_detects_projects(void) {
    const aember_build_system_t *system = aember_pack_entry(NULL)->build_systems[0];
    char *root = temp_folder();
    test_host_reset();
    aember_call_t *call = test_host_call("{}");
    call->project_root = root;
    system->detect(call);
    aember_json_t *reply = json(test_host_reply());
    CHECK(aember_json_is_null(reply) && reply != NULL);
    aember_json_free(reply);
    temp_write(root, "jsconfig.json", "{}");
    call = test_host_call("{}");
    call->project_root = root;
    CHECK(system->detect(call) == AEMBER_OK);
    reply = json(test_host_reply());
    CHECK(same(aember_json_get_string(reply, "id"), "typescript"));
    CHECK(same(aember_json_get_string(reply, "displayName"), "TypeScript"));
    CHECK(strings_are(aember_json_get(reply, "buildFiles"), (const char *const[]){"tsconfig.json", "jsconfig.json", NULL}));
    CHECK(aember_json_type(aember_json_get(reply, "state")) == AEMBER_JSON_OBJECT);
    aember_json_free(reply);
    temp_remove(root);
}

/// @brief The output parser, through its functions.
static void test_output_parser(void) {
    const aember_output_parser_t *parser = aember_pack_entry(NULL)->output_parsers[0];
    CHECK(same(parser->id, "tsc"));
    test_host_reset();
    void *state = parser->create(test_host_call("{}"));
    CHECK(state != NULL);
    aember_call_t *call = test_host_call("src/app.ts(3,7): error TS2322: Type 'string' is not assignable to type 'number'.");
    CHECK(parser->read(call, state) == AEMBER_OK);
    aember_json_t *reply = json(test_host_reply());
    CHECK(aember_json_bool(aember_json_get(reply, "taken"), false));
    CHECK(!aember_json_bool(aember_json_get(reply, "readingBlock"), true));
    const aember_json_t *diagnostic = aember_json_get(aember_json_at(aember_json_get(reply, "records"), 0), "diagnostic");
    CHECK(same(aember_json_get_string(diagnostic, "path"), "src/app.ts"));
    CHECK(aember_json_integer(aember_json_get(diagnostic, "line"), 0) == 3);
    aember_json_free(reply);
    call = test_host_call("/p/a.c:1:2: error: x");
    parser->read(call, state);
    reply = json(test_host_reply());
    CHECK(!aember_json_bool(aember_json_get(reply, "taken"), true));
    CHECK(aember_json_count(aember_json_get(reply, "records")) == 0);
    aember_json_free(reply);
    CHECK(parser->finish(test_host_call("{}"), state) == AEMBER_OK);
    reply = json(test_host_reply());
    CHECK(aember_json_count(aember_json_get(reply, "records")) == 0);
    aember_json_free(reply);
    parser->destroy(state);
}

/// @brief npm, pnpm and Yarn, all asking for packages as npm does.
static void test_backends_treat_them_as_npm(void) {
    const aember_package_backend_t *const *backends = aember_pack_entry(NULL)->package_backends;
    CHECK(length_of((const void *const *)backends) == 3);
    const char *const ids[] = {"npm", "pnpm", "yarn"};
    const char *const names[] = {"npm", "pnpm", "Yarn"};
    for (size_t i = 0; i < 3 && backends[i] != NULL; i++) {
        CHECK(same(backends[i]->id, ids[i]));
        CHECK(same(backends[i]->tool_name, ids[i]));
        CHECK(same(backends[i]->display_name.english, names[i]));
        CHECK(strings_equal(backends[i]->dependency_kinds, (const char *const[]){"normal", "dev", "optional", NULL}));
        CHECK(backends[i]->bare_version_is_exact);
        CHECK(backends[i]->add_style == AEMBER_ADD_REQUIREMENT);
        CHECK(backends[i]->search != NULL && backends[i]->search_details != NULL);
        CHECK(backends[i]->manifest != NULL && backends[i]->lockfiles != NULL && backends[i]->read_graph != NULL && backends[i]->command != NULL && backends[i]->check != NULL && backends[i]->declaration_line != NULL);
        CHECK(same(backends[i]->package_file_names[0], "package.json"));
        CHECK(backends[i]->install_hint.translations != NULL);
    }
    CHECK(strings_equal(backends[0]->package_file_names, (const char *const[]){"package.json", "package-lock.json", NULL}));
    CHECK(strings_equal(backends[1]->package_file_names, (const char *const[]){"package.json", "pnpm-lock.yaml", "pnpm-workspace.yaml", NULL}));
    CHECK(strings_equal(backends[2]->package_file_names, (const char *const[]){"package.json", "yarn.lock", NULL}));
    CHECK(same(backends[1]->install_hint.english, "Install pnpm, with \xE2\x80\x9C" "corepack enable pnpm\xE2\x80\x9D or from pnpm.io."));
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_manifest();
    test_defines_three_languages();
    test_code_graph();
    test_prefers_native_tsc();
    test_asks_the_hosts_tsc_for_its_version();
    test_tools();
    test_builds_with_tsc_and_tests_with_npm();
    test_detects_projects();
    test_output_parser();
    test_backends_treat_them_as_npm();
    test_host_free();
    return finish("typescript_pack_test");
}
