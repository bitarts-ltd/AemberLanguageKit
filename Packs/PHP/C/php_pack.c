/**
    @file php_pack.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Aember's PHP language pack, written in C.
    @details
    The port of ../Sources/PHPPack.swift to aember_pack.h, the smallest of
    the included packs:
    - a language: .php and .phtml files and `#!/usr/bin/php` scripts, with
      the php_only tree-sitter grammar compiled in (../Grammar/) and its
      highlights query (../Queries/, in pack_data.h);
    - a language server: intelephense, an npm package Aember can install,
      or found in npm's global folders;
    - a build system: Composer projects (composer.json), which have no
      build or test command of their own, so .aember/build.json gives
      them.

    Its text is the Swift pack's Strings.xcstrings, in pack_data.h with
    the queries (the SDK's C/Scripts/pack-c-data.py).
*/

#include "aember_json.h"
#include "pack_data.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

const void *tree_sitter_php_only(void);

// MARK: - Language

static const char *const extensions[] = {"php", "phtml", NULL};
static const char *const shebangs[] = {"php", NULL};

static const aember_symbol_rule_t symbols[] = {
    {"arrow_function", AEMBER_SYMBOL_FUNCTION},
    {"class_declaration", AEMBER_SYMBOL_CLASS},
    {"const_declaration", AEMBER_SYMBOL_CONSTANT},
    {"enum_case", AEMBER_SYMBOL_ENUM_CASE},
    {"enum_declaration", AEMBER_SYMBOL_ENUM},
    {"function_definition", AEMBER_SYMBOL_FUNCTION},
    {"interface_declaration", AEMBER_SYMBOL_INTERFACE},
    {"method_declaration", AEMBER_SYMBOL_METHOD},
    {"namespace_definition", AEMBER_SYMBOL_NAMESPACE},
    {"property_declaration", AEMBER_SYMBOL_PROPERTY},
    {NULL, AEMBER_SYMBOL_OTHER},
};
static const char *const imports[] = {"require_expression", "use_declaration", NULL};
static const char *const anonymous_functions[] = {"anonymous_function", "arrow_function", NULL};

static const aember_code_graph_t code_graph = {
    .symbols = symbols,
    .imports = imports,
    .anonymous_functions = anonymous_functions,
};

static const aember_language_t php = {
    .id = "php",
    .display_name = {"PHP", NULL},
    .extensions = extensions,
    .shebang_interpreters = shebangs,
    .lsp_language_id = "php",
    .line_comment = "//",
    .block_comment_start = "/*",
    .block_comment_end = "*/",
    .doc_comment = "/**",
    .grammar = tree_sitter_php_only,
    .grammar_abi = 15,
    .queries = {.highlights = pack_query_highlights},
    .code_graph = &code_graph,
};

// MARK: - Language Server

static const char *const server_arguments[] = {"--stdio", NULL};
static const char *const server_languages[] = {"php", NULL};
static const char *const npm_global_directories[] = {"~/.npm-global/bin", "~/.volta/bin", "~/.nvm/versions/node/*/bin", NULL};

static const aember_language_server_t intelephense = {
    .name = "intelephense",
    .executable = "intelephense",
    .arguments = server_arguments,
    .languages = server_languages,
    .search_directories = npm_global_directories,
    .install_guidance = {"Install intelephense for PHP support:\n\n  npm install -g intelephense", pack_text_install_intelephense_for_php_support_npm_translations},
    .tool = "intelephense",
};

// MARK: - Tools

static const aember_tool_guidance_t intelephense_npm = {"npm", "npm install -g intelephense"};

static const aember_tool_t intelephense_tool = {
    .id = "intelephense",
    .display_name = {"intelephense", NULL},
    .kind = AEMBER_TOOL_MANAGED,
    .executable = "intelephense",
    .project_paths = (const char *const[]){"node_modules/.bin", NULL},
    .search_directories = npm_global_directories,
    .path_setting = "intelephensePath",
    .version = "1.12.6",
    .source = AEMBER_SOURCE_NPM,
    .package = "intelephense",
    .guidance = (const aember_tool_guidance_t *const[]){&intelephense_npm, NULL},
};

// MARK: - Build System

static const char *const build_files[] = {"composer.json", NULL};

/// @brief Detects a Composer project by composer.json in the root.
/// @param call {}
/// @return AEMBER_OK
static aember_status_t build_detect(aember_call_t *call) {
    size_t length = strlen(call->project_root) + sizeof("/composer.json");
    char *path = malloc(length);
    if (path == NULL) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    snprintf(path, length, "%s/composer.json", call->project_root);
    aember_file_info_t info;
    aember_status_t status = call->host->stat(call, path, &info);
    free(path);
    if (status != AEMBER_OK) {
        return aember_reply_null(call);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "id", "php");
    aember_json_field_string(&writer, "displayName", "PHP/Composer");
    aember_json_field_strings(&writer, "buildFiles", build_files);
    aember_json_key(&writer, "state");
    aember_json_begin_object(&writer);
    aember_json_end_object(&writer);
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const aember_build_system_t build_system = {
    .id = "php",
    .priority = 900,
    .detect = build_detect,
};

// MARK: - The Pack

static const aember_language_t *const languages[] = {&php, NULL};
static const aember_language_server_t *const language_servers[] = {&intelephense, NULL};
static const aember_build_system_t *const build_systems[] = {&build_system, NULL};
static const aember_tool_t *const tools[] = {&intelephense_tool, NULL};

static const aember_pack_t pack = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR,
    .id = "php",
    .name = {"PHP", NULL},
    .version = "2.0.0",
    .summary = {"PHP files, intelephense and Composer projects", pack_text_php_files_intelephense_and_composer_projects_translations},
    .author = "BitArts",
    .homepage = "https://bitarts.us/aember",
    .languages = languages,
    .language_servers = language_servers,
    .build_systems = build_systems,
    .tools = tools,
};

AEMBER_PACK_EXPORT const aember_pack_t *aember_pack_entry(const aember_host_t *host) {
    (void)host;
    return &pack;
}
