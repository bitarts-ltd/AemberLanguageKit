/**
    @file typescript_pack.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Aember's TypeScript and JavaScript language pack, written in C.
    @details
    The port of ../Sources/ to aember_pack.h, with what it gives:
    - Languages: JavaScript (.js, .mjs, .cjs, .jsx, node scripts),
      TypeScript (.ts) and TSX (.tsx), with their tree-sitter grammars
      compiled in (../Grammar/: tree-sitter-javascript, and
      tree-sitter-typescript's typescript and tsx), their highlights
      queries (../Queries/, in pack_data.h) and code graph rules.
      TypeScript's and TSX's highlights only add to JavaScript's, as
      upstream ships them, so they inherit it.
    - Language servers: TypeScript 7's native tsc (`tsc --lsp --stdio`)
      first, accepted only when `tsc --version` says 7 or later; else
      typescript-language-server, which needs TypeScript 5 or 6's
      tsserver. Both are tools installed from npm when missing, and found
      in the project's node_modules/.bin and npm's global folders.
    - A build system: projects with tsconfig.json or jsconfig.json, built
      with `npx tsc --noEmit` and tested with `npm test [-- F]`.
    - An output parser, "tsc", for tsc's diagnostics (tsc_output.c).
    - Package managers: npm, pnpm and Yarn, one per package.json as its
      packageManager field or lockfile says (node_graph.c), reading their
      lockfiles (npm_backend.c, pnpm_backend.c, yarn_backend.c),
      searching the npm registry and checking for updates and advisories
      (node_checks.c).

    Its text is the Swift pack's Strings.xcstrings and its queries are
    ../Queries, both turned into pack_data.h by the SDK's
    C/Scripts/pack-c-data.py. Messages in replies and progress lines are
    English. Build it with the Makefile beside it.
*/

#include "aember_json.h"
#include "aember_util.h"
#include "node_backends.h"
#include "node_graph.h"
#include "pack_data.h"
#include "tsc_output.h"

#include <stdlib.h>
#include <string.h>

const void *tree_sitter_javascript(void);
const void *tree_sitter_typescript(void);
const void *tree_sitter_tsx(void);

// MARK: - Languages

static const aember_symbol_rule_t javascript_symbols[] = {
    {"arrow_function", AEMBER_SYMBOL_FUNCTION},
    {"class_declaration", AEMBER_SYMBOL_CLASS},
    {"function_declaration", AEMBER_SYMBOL_FUNCTION},
    {"lexical_declaration", AEMBER_SYMBOL_VARIABLE},
    {"method_definition", AEMBER_SYMBOL_METHOD},
    {"variable_declaration", AEMBER_SYMBOL_VARIABLE},
    {"variable_declarator", AEMBER_SYMBOL_VARIABLE},
    {NULL, AEMBER_SYMBOL_OTHER},
};

static const aember_symbol_rule_t typescript_symbols[] = {
    {"arrow_function", AEMBER_SYMBOL_FUNCTION},
    {"class_declaration", AEMBER_SYMBOL_CLASS},
    {"enum_declaration", AEMBER_SYMBOL_ENUM},
    {"function_declaration", AEMBER_SYMBOL_FUNCTION},
    {"interface_declaration", AEMBER_SYMBOL_INTERFACE},
    {"lexical_declaration", AEMBER_SYMBOL_VARIABLE},
    {"method_definition", AEMBER_SYMBOL_METHOD},
    {"type_alias_declaration", AEMBER_SYMBOL_TYPE_ALIAS},
    {"variable_declaration", AEMBER_SYMBOL_VARIABLE},
    {"variable_declarator", AEMBER_SYMBOL_VARIABLE},
    {NULL, AEMBER_SYMBOL_OTHER},
};

static const char *const imports[] = {"import_statement", NULL};
static const char *const anonymous_functions[] = {"arrow_function", "function_expression", "generator_function", NULL};

// A declaration (`const x = 1`) names its first declarator's variable,
// which isn't a second symbol
static const aember_pair_t first_declarators[] = {
    {"variable_declarator", "lexical_declaration"},
    {"variable_declarator", "variable_declaration"},
    {NULL, NULL},
};

static const aember_code_graph_t javascript_code_graph = {
    .symbols = javascript_symbols,
    .imports = imports,
    .anonymous_functions = anonymous_functions,
    .first_declarators = first_declarators,
};

// TypeScript's and TSX's rules are the same
static const aember_code_graph_t typescript_code_graph = {
    .symbols = typescript_symbols,
    .imports = imports,
    .anonymous_functions = anonymous_functions,
    .first_declarators = first_declarators,
};

static const aember_language_t javascript_language = {
    .id = "javascript",
    .display_name = {"JavaScript", NULL},
    .extensions = (const char *const[]){"js", "mjs", "cjs", "jsx", NULL},
    .shebang_interpreters = (const char *const[]){"node", NULL},
    .lsp_language_id = "javascript",
    .lsp_language_ids_by_extension = (const aember_pair_t[]){{"jsx", "javascriptreact"}, {NULL, NULL}},
    .line_comment = "//",
    .block_comment_start = "/*",
    .block_comment_end = "*/",
    .doc_comment = "/**",
    .grammar = tree_sitter_javascript,
    .grammar_abi = 14,
    .queries = {.highlights = pack_query_javascript_highlights},
    .code_graph = &javascript_code_graph,
};

static const aember_language_t typescript_language = {
    .id = "typescript",
    .display_name = {"TypeScript", NULL},
    .extensions = (const char *const[]){"ts", NULL},
    .lsp_language_id = "typescript",
    .line_comment = "//",
    .block_comment_start = "/*",
    .block_comment_end = "*/",
    .doc_comment = "/**",
    .grammar = tree_sitter_typescript,
    .grammar_abi = 15,
    .queries = {.highlights = pack_query_typescript_highlights},
    .inherits_queries_from = "javascript",
    .code_graph = &typescript_code_graph,
};

static const aember_language_t tsx_language = {
    .id = "tsx",
    .display_name = {"TSX", NULL},
    .extensions = (const char *const[]){"tsx", NULL},
    .lsp_language_id = "typescriptreact",
    .line_comment = "//",
    .block_comment_start = "/*",
    .block_comment_end = "*/",
    .doc_comment = "/**",
    .grammar = tree_sitter_tsx,
    .grammar_abi = 14,
    .queries = {.highlights = pack_query_tsx_highlights},
    .inherits_queries_from = "javascript",
    .code_graph = &typescript_code_graph,
};

// MARK: - Language Servers

/// The LSP languages both servers serve
static const char *const server_languages[] = {"typescript", "javascript", "typescriptreact", "javascriptreact", NULL};

/// npm's global folders: its own prefix, Volta's and nvm's
static const char *const npm_global_directories[] = {"~/.npm-global/bin", "~/.volta/bin", "~/.nvm/versions/node/*/bin", NULL};

/// The first TypeScript major version whose tsc has --lsp
#define MINIMUM_NATIVE_TYPESCRIPT 7

/// The most milliseconds `tsc --version` gets
#define VERSION_TIMEOUT_MS 30000

/// @brief Whether a tsc found can serve LSP: TypeScript 7 and later have
/// a native language server (tsc --lsp), and earlier versions don't, so
/// an older one counts as not installed and typescript-language-server
/// is tried instead.
/// @details
/// tsc is a Node script (#!/usr/bin/env node), so it runs with its folder
/// first on the PATH, as the server itself runs.
/// @param call {"path": string}
/// @return AEMBER_OK, replying whether `tsc --version` says 7 or later
static aember_status_t tsc_accepts(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *path = aember_json_get_string(input, "path");
    bool accepted = false;
    if (path != NULL) {
        char *folder = node_folder_of(path);
        const char *path_prefix[] = {folder, NULL};
        static const char *const arguments[] = {"--version", NULL};
        aember_launch_t launch = {
            .executable = path,
            .arguments = arguments,
            .path_prefix = folder != NULL ? path_prefix : NULL,
            .error_output = AEMBER_ERROR_DISCARDED,
        };
        aember_run_result_t result;
        memset(&result, 0, sizeof(result));
        if (call->host->run(call, &launch, VERSION_TIMEOUT_MS, &result) == AEMBER_OK && result.status == 0) {
            char *output = aember_copy(result.output != NULL ? result.output : "", result.output != NULL ? result.output_length : 0);
            accepted = output != NULL && typescript_major_version(output) >= MINIMUM_NATIVE_TYPESCRIPT;
            free(output);
        }
        call->host->release(result.output);
        call->host->release(result.error_output);
        free(folder);
    }
    aember_json_free(input);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_bool_value(&writer, accepted);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const aember_language_server_t tsc_server = {
    .name = "tsc",
    .executable = "tsc",
    .arguments = (const char *const[]){"--lsp", "--stdio", NULL},
    .languages = server_languages,
    .priority = 0,
    .search_directories = npm_global_directories,
    .install_guidance = {"Install TypeScript 7 or later for TypeScript/JavaScript support; its tsc includes a language server:\n\n  brew install typescript\n\nOr via npm:\n\n  npm install -g typescript", pack_text_install_typescript_7_or_later_for_translations},
    .accepts = tsc_accepts,
    .tool = "tsc",
};

static const aember_language_server_t typescript_language_server = {
    .name = "typescript-language-server",
    .executable = "typescript-language-server",
    .arguments = (const char *const[]){"--stdio", NULL},
    .languages = server_languages,
    .priority = 10,
    .search_directories = npm_global_directories,
    .install_guidance = {"Install typescript-language-server with TypeScript 5 or 6, which provide the tsserver it needs:\n\n  npm install -g typescript-language-server typescript@6\n\nOr install TypeScript 7 or later, whose tsc includes a language server:\n\n  brew install typescript", pack_text_install_typescript_language_server_with_typescript_translations},
    .tool = "typescript-language-server",
};

// MARK: - Tools

static const aember_tool_guidance_t tsc_brew = {"brew", "brew install typescript"};
static const aember_tool_guidance_t tsc_npm = {"npm", "npm install -g typescript"};
static const aember_tool_guidance_t language_server_npm = {"npm", "npm install -g typescript-language-server typescript@6"};
static const aember_tool_guidance_t language_server_brew = {"brew", "brew install typescript"};

static const aember_tool_t tsc_tool = {
    .id = "tsc",
    .display_name = {"tsc", NULL},
    .kind = AEMBER_TOOL_MANAGED,
    .executable = "tsc",
    .project_paths = (const char *const[]){"node_modules/.bin", NULL},
    .search_directories = npm_global_directories,
    .path_setting = "tscPath",
    .version = "7.0.0",
    .source = AEMBER_SOURCE_NPM,
    .package = "typescript",
    .guidance = (const aember_tool_guidance_t *const[]){&tsc_brew, &tsc_npm, NULL},
};

static const aember_tool_t typescript_language_server_tool = {
    .id = "typescript-language-server",
    .display_name = {"typescript-language-server", NULL},
    .kind = AEMBER_TOOL_MANAGED,
    .executable = "typescript-language-server",
    .project_paths = (const char *const[]){"node_modules/.bin", NULL},
    .search_directories = npm_global_directories,
    .path_setting = "typescriptLanguageServerPath",
    .version = "4.3.3",
    .source = AEMBER_SOURCE_NPM,
    .package = "typescript-language-server",
    .guidance = (const aember_tool_guidance_t *const[]){&language_server_npm, &language_server_brew, NULL},
};

// MARK: - Build System

static const char *const build_files[] = {"tsconfig.json", "jsconfig.json", NULL};

/// @brief Detects a TypeScript or JavaScript project by tsconfig.json or
/// jsconfig.json in the root.
/// @param call {}
/// @return AEMBER_OK
static aember_status_t build_detect(aember_call_t *call) {
    bool found = false;
    for (size_t index = 0; build_files[index] != NULL && !found; index++) {
        char *path = aember_project_path(call, build_files[index]);
        if (path == NULL) {
            return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
        }
        found = aember_exists(call, path);
        free(path);
    }
    if (!found) {
        return aember_reply_null(call);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "id", "typescript");
    aember_json_field_string(&writer, "displayName", pack_text_typescript.english);
    aember_json_field_strings(&writer, "buildFiles", build_files);
    aember_json_key(&writer, "state");
    aember_json_begin_object(&writer);
    aember_json_end_object(&writer);
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Builds with `npx tsc --noEmit --pretty false`; tests with `npm
/// test`, and `-- filter` with a filter.
/// @param call {"system", "action", "config", "filter",
/// "outputDirectory", "tools"}
/// @return AEMBER_OK
static aember_status_t build_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *action = aember_json_get_string(input, "action");
    const char *filter = aember_json_get_string(input, "filter");
    bool build = action != NULL && strcmp(action, "build") == 0;
    const char *const build_arguments[] = {"tsc", "--noEmit", "--pretty", "false", NULL};
    const char *const test_arguments[] = {"test", filter != NULL ? "--" : NULL, filter, NULL};
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "steps");
    aember_json_begin_array(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "executable", build ? "npx" : "npm");
    aember_json_field_strings(&writer, "arguments", build ? build_arguments : test_arguments);
    aember_json_end_object(&writer);
    aember_json_end_array(&writer);
    aember_json_field_string(&writer, "environment", "typescript");
    aember_json_key(&writer, "report");
    aember_json_null_value(&writer);
    aember_json_end_object(&writer);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const aember_build_system_t typescript_build_system = {
    .id = "typescript",
    .priority = 700,
    .detect = build_detect,
    .command = build_command,
};

// MARK: - Output Parser

/// @brief Makes the parser for one run; it keeps nothing between lines.
/// @param call {}
/// @return A pointer that isn't NULL
static void *output_create(aember_call_t *call) {
    (void)call;
    static int parser = 0;
    return &parser;
}

/// @brief Reads a line, if it is a tsc diagnostic.
/// @param call The line's text
/// @param parser The parser
/// @return AEMBER_OK
static aember_status_t output_read(aember_call_t *call, void *parser) {
    (void)parser;
    tsc_diagnostic_t diagnostic;
    bool taken = tsc_read_line(call->input, call->input_length, &diagnostic);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_bool(&writer, "taken", taken);
    aember_json_field_bool(&writer, "readingBlock", false);
    aember_json_key(&writer, "records");
    aember_json_begin_array(&writer);
    if (taken) {
        tsc_write_record(&writer, &diagnostic);
    }
    aember_json_end_array(&writer);
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Ends the output; nothing is left to complete.
/// @param call {}
/// @param parser The parser
/// @return AEMBER_OK
static aember_status_t output_finish(aember_call_t *call, void *parser) {
    (void)parser;
    static const char reply[] = "{\"records\":[]}";
    call->host->reply(call, reply, sizeof(reply) - 1);
    return AEMBER_OK;
}

/// @brief Frees the parser: nothing was allocated.
static void output_destroy(void *parser) {
    (void)parser;
}

static const aember_output_parser_t tsc_output_parser = {
    .id = "tsc",
    .create = output_create,
    .read = output_read,
    .finish = output_finish,
    .destroy = output_destroy,
};

// MARK: - Package Managers

static const char *const dependency_kinds[] = {"normal", "dev", "optional", NULL};

static const aember_package_backend_t npm_backend = {
    .id = "npm",
    .display_name = {"npm", NULL},
    .tool_name = "npm",
    .install_hint = {"Install Node.js, from nodejs.org or Homebrew.", pack_text_install_node_js_from_nodejs_org_translations},
    .package_file_names = (const char *const[]){"package.json", "package-lock.json", NULL},
    .dependency_kinds = dependency_kinds,
    .bare_version_is_exact = true,
    .add_style = AEMBER_ADD_REQUIREMENT,
    .manifest = npm_manifest,
    .lockfiles = npm_lockfiles,
    .read_graph = npm_read_graph,
    .declaration_line = node_reply_declaration_line,
    .command = npm_command,
    .check = npm_check,
    .search = node_search,
    .search_details = node_search_details,
};

static const aember_package_backend_t pnpm_backend = {
    .id = "pnpm",
    .display_name = {"pnpm", NULL},
    .tool_name = "pnpm",
    .install_hint = {"Install pnpm, with \xE2\x80\x9C" "corepack enable pnpm\xE2\x80\x9D or from pnpm.io.", pack_text_install_pnpm_with_corepack_enable_pnpm_translations},
    .package_file_names = (const char *const[]){"package.json", "pnpm-lock.yaml", "pnpm-workspace.yaml", NULL},
    .dependency_kinds = dependency_kinds,
    .bare_version_is_exact = true,
    .add_style = AEMBER_ADD_REQUIREMENT,
    .manifest = pnpm_manifest,
    .lockfiles = pnpm_lockfiles,
    .read_graph = pnpm_read_graph,
    .declaration_line = node_reply_declaration_line,
    .command = pnpm_command,
    .check = pnpm_check,
    .search = node_search,
    .search_details = node_search_details,
};

static const aember_package_backend_t yarn_backend = {
    .id = "yarn",
    .display_name = {"Yarn", NULL},
    .tool_name = "yarn",
    .install_hint = {"Install Yarn, with \xE2\x80\x9C" "corepack enable yarn\xE2\x80\x9D or from yarnpkg.com.", pack_text_install_yarn_with_corepack_enable_yarn_translations},
    .package_file_names = (const char *const[]){"package.json", "yarn.lock", NULL},
    .dependency_kinds = dependency_kinds,
    .bare_version_is_exact = true,
    .add_style = AEMBER_ADD_REQUIREMENT,
    .manifest = yarn_manifest,
    .lockfiles = yarn_lockfiles,
    .read_graph = yarn_read_graph,
    .declaration_line = node_reply_declaration_line,
    .command = yarn_command,
    .check = yarn_check,
    .search = node_search,
    .search_details = node_search_details,
};

// MARK: - The Pack

static const aember_language_t *const languages[] = {&javascript_language, &typescript_language, &tsx_language, NULL};
static const aember_language_server_t *const language_servers[] = {&tsc_server, &typescript_language_server, NULL};
static const aember_build_system_t *const build_systems[] = {&typescript_build_system, NULL};
static const aember_package_backend_t *const package_backends[] = {&npm_backend, &pnpm_backend, &yarn_backend, NULL};
static const aember_output_parser_t *const output_parsers[] = {&tsc_output_parser, NULL};
static const aember_tool_t *const tools[] = {&tsc_tool, &typescript_language_server_tool, NULL};

static const aember_pack_t pack = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR,
    .id = "typescript",
    .name = {"TypeScript", pack_text_typescript_translations},
    .version = "2.0.0",
    .summary = {"TypeScript and JavaScript files, their language servers, and npm, pnpm and Yarn", pack_text_typescript_and_javascript_files_their_language_translations},
    .author = "BitArts",
    .homepage = "https://bitarts.us/aember",
    .languages = languages,
    .language_servers = language_servers,
    .build_systems = build_systems,
    .package_backends = package_backends,
    .output_parsers = output_parsers,
    .tools = tools,
};

/// @brief The pack's entry point.
/// @param host The host's services, unused until a call
/// @return The pack
AEMBER_PACK_EXPORT const aember_pack_t *aember_pack_entry(const aember_host_t *host) {
    (void)host;
    return &pack;
}
