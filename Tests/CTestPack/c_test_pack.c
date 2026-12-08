/**
    @file c_test_pack.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    Packs written in C for CLanguagePack's tests.
*/

#include "c_test_pack.h"

#include <stddef.h>
#include <stdint.h>

#include "aember_pack.h"

static int grammar_stand_in = 0;

static const void *tree_sitter_ctest(void) {
    return &grammar_stand_in;
}

static const aember_pair_t name_translations[] = {{"de", "Testsprache"}, {NULL, NULL}};
static const char *const extensions[] = {"CT", "ctest", NULL};
static const char *const file_names[] = {"Ctestfile", NULL};
static const char *const prefixes[] = {"ctestfile.", NULL};
static const char *const shebangs[] = {"ctest", NULL};
static const aember_pair_t lsp_ids[] = {{"CT", "ctest-upper"}, {NULL, NULL}};

static const aember_symbol_rule_t symbols[] = {{"function_definition", AEMBER_SYMBOL_FUNCTION}, {"class_definition", AEMBER_SYMBOL_CLASS}, {"macro_definition", AEMBER_SYMBOL_MACRO}, {NULL, AEMBER_SYMBOL_OTHER}};
static const aember_kind_keyword_t kind_keywords[] = {{"type_declaration", "struct", AEMBER_SYMBOL_STRUCT}, {"type_declaration", "enum", AEMBER_SYMBOL_ENUM}, {NULL, NULL, AEMBER_SYMBOL_OTHER}};
static const aember_pair_t name_fields[] = {{"impl_item", "type"}, {NULL, NULL}};
static const aember_pair_t name_child_types[] = {{"init_declaration", "init"}, {NULL, NULL}};
static const char *const names_are_uses[] = {"impl_item", NULL};
static const char *const imports[] = {"import_statement", NULL};
static const char *const anonymous[] = {"lambda", NULL};
static const aember_pair_t first_declarators[] = {{"variable_declarator", "lexical_declaration"}, {"variable_declarator", "variable_declaration"}, {NULL, NULL}};
static const char *const file_scoped[] = {"private", NULL};

static const aember_code_graph_t code_graph = {
    .symbols = symbols,
    .kind_keywords = kind_keywords,
    .name_fields = name_fields,
    .name_child_types = name_child_types,
    .names_are_uses = names_are_uses,
    .imports = imports,
    .anonymous_functions = anonymous,
    .first_declarators = first_declarators,
    .file_scoped_modifiers = file_scoped,
};

static const aember_language_t language = {
    .id = "ctest",
    .display_name = {"C Test", name_translations},
    .extensions = extensions,
    .file_names = file_names,
    .file_name_prefixes = prefixes,
    .shebang_interpreters = shebangs,
    .lsp_language_id = "ctest",
    .lsp_language_ids_by_extension = lsp_ids,
    .line_comment = "//",
    .block_comment_start = "/*",
    .block_comment_end = "*/",
    .doc_comment = "///",
    .grammar = tree_sitter_ctest,
    .grammar_abi = 14,
    .queries = {.highlights = "(identifier) @variable\n", .folds = "(block) @fold\n"},
    .inherits_queries_from = "c",
    .code_graph = &code_graph,
};

static const aember_language_t bare_language = {
    .id = "ctest-bare",
    .display_name = {"Bare", NULL},
};

static const aember_language_t *const languages[] = {&language, &bare_language, NULL};

static aember_status_t no_function(aember_call_t *call) {
    (void)call;
    return AEMBER_FAILED;
}

static const aember_build_system_t build_system = {.id = "ctest-build", .priority = 250, .detect = no_function, .command = no_function};
static const aember_build_system_t *const build_systems[] = {&build_system, NULL};

static const aember_pair_t hint_translations[] = {{"de", "Installiere ctool"}, {NULL, NULL}};
static const aember_package_backend_t backend = {
    .id = "ctest-packages",
    .display_name = {"CTest Packages", NULL},
    .tool_name = "ctool",
    .install_hint = {"Install ctool", hint_translations},
    .package_file_names = (const char *const[]){"Ctest.toml", "Ctest.lock", NULL},
    .dependency_kinds = (const char *const[]){"normal", "dev", NULL},
    .bare_version_is_exact = true,
    .add_style = AEMBER_ADD_SWIFT_PACKAGE,
    .manifest = no_function,
    .read_graph = no_function,
    .search = no_function,
};
static const aember_package_backend_t *const backends[] = {&backend, NULL};

static const aember_output_parser_t parser = {.id = "ctest-output"};
static const aember_output_parser_t *const parsers[] = {&parser, NULL};
static const aember_report_reader_t reader = {.id = "ctest-report", .read = no_function};
static const aember_report_reader_t *const readers[] = {&reader, NULL};

static const aember_language_server_t server = {
    .name = "ctest-lsp",
    .executable = "ctest-lsp",
    .arguments = (const char *const[]){"--stdio", NULL},
    .languages = (const char *const[]){"ctest", NULL},
    .server_key = "ctest-family",
    .priority = 5,
    .restart_triggers = AEMBER_RESTART_BUILD_SERVER,
    .prepare = no_function,
    .tool = "ctest-lsp",
};
static const aember_language_server_t *const servers[] = {&server, NULL};

static const aember_pack_t pack = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR,
    .id = "ctest",
    .name = {"C Test Pack", name_translations},
    .version = "1.2.3",
    .summary = {"Tests the reader", NULL},
    .author = "BitArts",
    .homepage = "https://example.com/ctest",
    .languages = languages,
    .language_servers = servers,
    .build_systems = build_systems,
    .package_backends = backends,
    .output_parsers = parsers,
    .report_readers = readers,
};

static const aember_pack_t old_pack = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR + 1,
    .id = "old",
    .name = {"Old", NULL},
    .version = "1.0.0",
};

static const aember_pack_t *entry(const aember_host_t *host) {
    (void)host;
    return &pack;
}

static const aember_pack_t *old_entry(const aember_host_t *host) {
    (void)host;
    return &old_pack;
}

static const aember_pack_t *empty_entry(const aember_host_t *host) {
    (void)host;
    return NULL;
}

const void *c_test_pack_entry(void) {
    return (const void *)(uintptr_t)entry;
}

const void *c_test_old_pack_entry(void) {
    return (const void *)(uintptr_t)old_entry;
}

const void *c_test_empty_pack_entry(void) {
    return (const void *)(uintptr_t)empty_entry;
}

const void *c_test_pack_grammar_value(void) {
    return &grammar_stand_in;
}
