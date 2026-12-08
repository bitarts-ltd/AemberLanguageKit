/**
    @file example_pack.c
    @brief A language pack to start from.
    @details
    Copy the Template folder, rename it for your language, and change
    "example" here to your pack's identifier. This pack gives one
    language, files ending in .example with # comments, and a language
    server for it. The comments after it show what else a pack can give;
    ../tests/test_pack.c has one of everything, and aember_pack.h says what
    each function takes and replies.

    Build it with make: `make` builds it for this machine, `make all-platforms`
    for every platform a pack ships for, with zig.
*/

#include "aember_json.h"

#include <string.h>

// To highlight the language, add its tree-sitter grammar's parser.c (and
// scanner.c) to the Makefile's SOURCES, declare its function, and give it
// with its queries in the language below:
//
// const void *tree_sitter_example(void);

static const char *const extensions[] = {"example", NULL};
static const char *const shebangs[] = {"example", NULL};
static const aember_pair_t name_translations[] = {{"fr", "Exemple"}, {"de", "Beispiel"}, {NULL, NULL}};

static const aember_language_t example = {
    .id = "example",
    .display_name = {"Example", name_translations},
    .extensions = extensions,
    .shebang_interpreters = shebangs,
    .lsp_language_id = "example",
    .line_comment = "#",
    // .grammar = tree_sitter_example,
    // .grammar_abi = 15,
    // .queries = {.highlights = "...highlights.scm...", .folds = "..."},
    //
    // and say which of its node types are declarations, for the code graph:
    //
    // .code_graph = &example_code_graph,
};

static const char *const server_arguments[] = {"--stdio", NULL};
static const char *const server_languages[] = {"example", NULL};

/// @brief Accepts a server whose --version says it speaks LSP: an example
/// of a function, which runs on the project's host.
/// @param call {"path"}
/// @return AEMBER_OK
static aember_status_t server_accepts(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *path = aember_json_get_string(input, "path");
    static const char *const version[] = {"--version", NULL};
    aember_launch_t launch = {.executable = path, .arguments = version, .error_output = AEMBER_ERROR_MERGED};
    aember_run_result_t result;
    bool accepted = false;
    if (path != NULL && call->host->run(call, &launch, 10000, &result) == AEMBER_OK) {
        accepted = result.status == 0 && result.output != NULL && strstr(result.output, "lsp") != NULL;
        call->host->release(result.output);
        call->host->release(result.error_output);
    }
    aember_json_free(input);
    call->host->reply(call, accepted ? "true" : "false", accepted ? 4 : 5);
    return AEMBER_OK;
}

static const aember_language_server_t example_server = {
    .name = "example-language-server",
    .executable = "example-language-server",
    .arguments = server_arguments,
    .languages = server_languages,
    .install_guidance = {"Install example-language-server for Example support.", NULL},
    .accepts = server_accepts,
};

static const aember_language_t *const languages[] = {&example, NULL};
static const aember_language_server_t *const language_servers[] = {&example_server, NULL};

/// @brief Called when the pack is enabled.
/// @param call {}
/// @return AEMBER_OK
static aember_status_t activate(aember_call_t *call) {
    call->host->log(call, AEMBER_LOG_INFO, "Example pack enabled");
    return aember_reply_null(call);
}

static const aember_pack_t pack = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR,
    .id = "example",
    .name = {"Example", NULL},
    .version = "1.0.0",
    .summary = {"Example files", NULL},
    .author = "Your Name",
    .homepage = "https://example.com",
    .activate = activate,
    .languages = languages,
    .language_servers = language_servers,
    // .build_systems: see aember_build_system_t
    // .package_backends: see aember_package_backend_t
    // .output_parsers: parsers for your tools' own console output; the
    //     loader already reads compiler lines (path:line:column: error: ...)
    // .report_readers: readers for reports your build systems' commands
    //     write
};

AEMBER_PACK_EXPORT const aember_pack_t *aember_pack_entry(const aember_host_t *host) {
    (void)host;
    return &pack;
}
