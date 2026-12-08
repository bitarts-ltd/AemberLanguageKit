/**
    @file python_pack.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Aember's Python language pack, written in C.
    @details
    The port of ../Sources/PythonPack.swift to aember_pack.h, with what it
    gives:
    - A language: .py, .pyw and .pyi files and python scripts, with the
      tree-sitter-python grammar compiled in (../Grammar/) and its
      highlights query (../Queries/, in pack_data.h).
    - A language server: pylsp, from python-lsp-server, a tool Aember can
      install with pip.
    - A build system: projects with pyproject.toml, setup.py or setup.cfg.
      They have no build step; tests run with pytest, which writes a JUnit
      report.

    Its text is the Swift pack's Strings.xcstrings and its queries are
    ../Queries, both turned into pack_data.h by the SDK's
    C/Scripts/pack-c-data.py. Build it with the Makefile beside it.
*/

#include "aember_json.h"
#include "pack_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const void *tree_sitter_python(void);

static char *join_path(const char *folder, const char *name);

// MARK: - Language

static const char *const extensions[] = {"py", "pyw", "pyi", NULL};
static const char *const shebangs[] = {"python", NULL};

static const aember_symbol_rule_t symbols[] = {
    {"class_definition", AEMBER_SYMBOL_CLASS},
    {"function_definition", AEMBER_SYMBOL_FUNCTION},
    {NULL, AEMBER_SYMBOL_OTHER},
};
static const char *const imports[] = {"import_from_statement", "import_statement", NULL};

static const aember_code_graph_t code_graph = {
    .symbols = symbols,
    .imports = imports,
};

static const aember_language_t python = {
    .id = "python",
    .display_name = {"Python", NULL},
    .extensions = extensions,
    .shebang_interpreters = shebangs,
    .lsp_language_id = "python",
    .line_comment = "#",
    .doc_comment = "\"\"\"",
    .grammar = tree_sitter_python,
    .grammar_abi = 15,
    .queries = {.highlights = pack_query_highlights},
    .code_graph = &code_graph,
};

// MARK: - Language Server

static const char *const server_languages[] = {"python", NULL};

static const aember_language_server_t pylsp = {
    .name = "pylsp",
    .executable = "pylsp",
    .languages = server_languages,
    .install_guidance = {"Install pylsp for Python support:\n\n  brew install python-lsp-server\n\nOr via pip:\n\n  pip install python-lsp-server", pack_text_install_pylsp_for_python_support_brew_translations},
    .tool = "pylsp",
};

// MARK: - Tools

static const aember_tool_guidance_t pylsp_brew = {"brew", "brew install python-lsp-server"};
static const aember_tool_guidance_t pylsp_apt = {"apt", "sudo apt install python3-pylsp"};
static const aember_tool_guidance_t pylsp_dnf = {"dnf", "sudo dnf install python3-lsp-server"};
static const aember_tool_guidance_t pylsp_pacman = {"pacman", "sudo pacman -S python-lsp-server"};
static const aember_tool_guidance_t pylsp_pip = {"pip", "pip install python-lsp-server"};

static const aember_tool_t pylsp_tool = {
    .id = "pylsp",
    .display_name = {"pylsp", NULL},
    .kind = AEMBER_TOOL_MANAGED,
    .executable = "pylsp",
    .project_paths = (const char *const[]){".venv/bin", "venv/bin", NULL},
    .path_setting = "pylspPath",
    .version = "1.12.0",
    .source = AEMBER_SOURCE_PIP,
    .package = "python-lsp-server",
    .guidance = (const aember_tool_guidance_t *const[]){&pylsp_brew, &pylsp_apt, &pylsp_dnf, &pylsp_pacman, &pylsp_pip, NULL},
};

// MARK: - Build System

static const char *const build_files[] = {"pyproject.toml", "setup.py", "setup.cfg", NULL};

/// @brief Detects a Python project by its markers in the root.
/// @param call {}
/// @return AEMBER_OK
static aember_status_t build_detect(aember_call_t *call) {
    for (size_t i = 0; build_files[i] != NULL; i++) {
        char *path = join_path(call->project_root, build_files[i]);
        if (path == NULL) {
            return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
        }
        aember_file_info_t info;
        aember_status_t status = call->host->stat(call, path, &info);
        free(path);
        if (status == AEMBER_OK) {
            aember_json_writer_t writer;
            aember_json_writer_init(&writer);
            aember_json_begin_object(&writer);
            aember_json_field_string(&writer, "id", "python");
            aember_json_field_string(&writer, "displayName", "Python");
            aember_json_field_strings(&writer, "buildFiles", build_files);
            aember_json_key(&writer, "state");
            aember_json_begin_object(&writer);
            aember_json_end_object(&writer);
            aember_json_end_object(&writer);
            return aember_json_reply(call, &writer, AEMBER_OK);
        }
    }
    return aember_reply_null(call);
}

/// @brief Tests with pytest, writing a JUnit report; there is no build.
/// @param call {"system", "action", "config", "filter",
/// "outputDirectory", "tools"}
/// @return AEMBER_OK, or AEMBER_FAILED with noCommand for build
static aember_status_t build_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *action = aember_json_get_string(input, "action");
    if (action == NULL || strcmp(action, "test") != 0) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "noCommand", pack_text_python_projects_have_no_build_step.english);
    }
    const char *filter = aember_json_get_string(input, "filter");
    const char *output_directory = aember_json_get_string(input, "outputDirectory");
    char *report = join_path(output_directory != NULL ? output_directory : call->project_root, "junit.xml");
    if (report == NULL) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    size_t length = strlen(report) + sizeof("--junitxml=");
    char *report_argument = malloc(length);
    if (report_argument == NULL) {
        free(report);
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    snprintf(report_argument, length, "--junitxml=%s", report);
    const char *arguments[] = {report_argument, filter != NULL ? "-k" : NULL, filter, NULL};
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "steps");
    aember_json_begin_array(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "executable", "pytest");
    aember_json_field_strings(&writer, "arguments", arguments);
    aember_json_end_object(&writer);
    aember_json_end_array(&writer);
    aember_json_field_string(&writer, "environment", "python");
    aember_json_key(&writer, "report");
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "path", report);
    aember_json_field_string(&writer, "format", "junit");
    aember_json_end_object(&writer);
    aember_json_end_object(&writer);
    free(report_argument);
    free(report);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const aember_build_system_t build_system = {
    .id = "python",
    .priority = 800,
    .detect = build_detect,
    .command = build_command,
};

// MARK: - The Pack

static const aember_language_t *const languages[] = {&python, NULL};
static const aember_language_server_t *const language_servers[] = {&pylsp, NULL};
static const aember_build_system_t *const build_systems[] = {&build_system, NULL};
static const aember_tool_t *const tools[] = {&pylsp_tool, NULL};

static const aember_pack_t pack = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR,
    .id = "python",
    .name = {"Python", pack_text_python_translations},
    .version = "1.0.0",
    .summary = {"Python files, pylsp and pytest", pack_text_python_files_pylsp_and_pytest_translations},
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

/// @brief A folder's path and a name in it, joined.
/// @param folder The folder
/// @param name The name
/// @return The path, which the caller frees; NULL out of memory
static char *join_path(const char *folder, const char *name) {
    size_t length = strlen(folder) + strlen(name) + 2;
    char *path = malloc(length);
    if (path != NULL) {
        snprintf(path, length, "%s/%s", folder, name);
    }
    return path;
}
