/**
    @file test_pack.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    A pack that contributes one of everything, for the SDK's tests.
    @details
    test_host.c loads it and makes every call. Each function does what a
    real pack's would in miniature, and uses the host's services the way a
    real one does: a build system read from its build file, a package
    manager with a manifest and lockfile of its own simple format, an
    output parser with a block, a report reader, a language server's
    hooks, and call shapes read through the host's syntax nodes.

    The formats:

    - build.test: the target to build, on its first line.
    - test.pkg: "name <root>", then "<kind> <name> <requirement>" lines,
      kind being dep, dev, build or optional, and a requirement "path:..."
      for a folder.
    - test.lock: "<name> <version> [<dependency>...]" lines.
    - The output parser's tool prints "E path:line: message", "W message",
      "  at path:line:column", "N message", "TEST name outcome [seconds]",
      and "BEGIN name" ... "END" around a test's failure details.
*/

#define _POSIX_C_SOURCE 200809L

#include "aember_json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// MARK: - Helpers

/// @brief A path in a folder.
/// @param folder The folder
/// @param name The name
/// @return The path, the caller's to free
static char *join_path(const char *folder, const char *name) {
    size_t length = strlen(folder) + strlen(name) + 2;
    char *path = malloc(length);
    if (path != NULL) {
        snprintf(path, length, "%s/%s", folder, name);
    }
    return path;
}

/// @brief Writes a step: {"executable", "arguments"}.
/// @param writer The writer
/// @param executable The program
/// @param arguments Its arguments, NULL-ended
static void write_step(aember_json_writer_t *writer, const char *executable, const char *const *arguments) {
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "executable", executable);
    aember_json_field_strings(writer, "arguments", arguments);
    aember_json_end_object(writer);
}

/// @brief Whether a value would read as an option or span lines.
/// @param value The value
/// @return true when it may not go on a command line
static bool is_invalid_argument(const char *value) {
    return value == NULL || value[0] == '\0' || value[0] == '-' || strchr(value, '\n') != NULL;
}

// MARK: - Language

static const char *const language_extensions[] = {"tl", "tlx", NULL};
static const char *const language_file_names[] = {"Testfile", NULL};
static const char *const language_prefixes[] = {"Testfile.", NULL};
static const char *const language_shebangs[] = {"testlang", NULL};
static const aember_pair_t language_lsp_ids[] = {{"tlx", "testlang-extended"}, {NULL, NULL}};
static const aember_pair_t language_name_translations[] = {{"de", "Testsprache"}, {"pt-BR", "Linguagem de teste"}, {NULL, NULL}};

static const aember_symbol_rule_t graph_symbols[] = {
    {"function_definition", AEMBER_SYMBOL_FUNCTION},
    {"class_definition", AEMBER_SYMBOL_CLASS},
    {"type_declaration", AEMBER_SYMBOL_OTHER},
    {NULL, AEMBER_SYMBOL_OTHER},
};
static const aember_kind_keyword_t graph_kind_keywords[] = {
    {"type_declaration", "struct", AEMBER_SYMBOL_STRUCT},
    {"type_declaration", "enum", AEMBER_SYMBOL_ENUM},
    {NULL, NULL, AEMBER_SYMBOL_OTHER},
};
static const aember_pair_t graph_name_fields[] = {{"impl_block", "type"}, {NULL, NULL}};
static const aember_pair_t graph_name_child_types[] = {{"init_declaration", "init"}, {NULL, NULL}};
static const char *const graph_names_are_uses[] = {"impl_block", NULL};
static const char *const graph_imports[] = {"import_statement", NULL};
static const char *const graph_anonymous_functions[] = {"lambda", NULL};
static const aember_pair_t graph_first_declarators[] = {{"variable_declarator", "let_declaration"}, {"variable_declarator", "var_declaration"}, {NULL, NULL}};
static const char *const graph_file_scoped[] = {"private", NULL};
static const char *const graph_call_types[] = {"call", NULL};

/// @brief Reads a call: its callee is its first child, an identifier;
/// children in the "label" field are its argument labels; children that
/// are calls are folded in.
/// @details
/// Its shape is the labels, each followed by a colon ("at:in:").
/// @param call The call; its input is the file's text
/// @param node The call node
/// @return AEMBER_OK
static aember_status_t graph_call_shape(aember_call_t *call, aember_node_t node) {
    const aember_host_t *host = call->host;
    uint32_t count = host->node_child_count(call, node);
    if (count == 0 || strcmp(host->node_type(call, host->node_child(call, node, 0)), "identifier") != 0) {
        return aember_reply_null(call);
    }
    uint32_t start = 0;
    uint32_t end = 0;
    host->node_range(call, host->node_child(call, node, 0), &start, &end);
    if (end > call->input_length || start > end) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "A node is outside the text.");
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "name");
    aember_json_string_bytes(&writer, call->input + start, end - start);
    // The shape: each label's text and a colon
    char shape[256] = "";
    size_t shape_length = 0;
    for (uint32_t index = 1; index < count; index++) {
        const char *field = host->node_field_name(call, node, index);
        if (field == NULL || strcmp(field, "label") != 0) {
            continue;
        }
        uint32_t label_start = 0;
        uint32_t label_end = 0;
        host->node_range(call, host->node_child(call, node, index), &label_start, &label_end);
        size_t label_length = label_end - label_start;
        if (shape_length + label_length + 2 > sizeof(shape)) {
            break;
        }
        memcpy(shape + shape_length, call->input + label_start, label_length);
        shape_length += label_length;
        shape[shape_length++] = ':';
        shape[shape_length] = '\0';
    }
    aember_json_field_string(&writer, "shape", shape);
    aember_json_key(&writer, "labelLocations");
    aember_json_begin_array(&writer);
    aember_json_integer_value(&writer, start);
    for (uint32_t index = 1; index < count; index++) {
        const char *field = host->node_field_name(call, node, index);
        if (field != NULL && strcmp(field, "label") == 0) {
            uint32_t label_start = 0;
            uint32_t label_end = 0;
            host->node_range(call, host->node_child(call, node, index), &label_start, &label_end);
            aember_json_integer_value(&writer, label_start);
        }
    }
    aember_json_end_array(&writer);
    aember_json_key(&writer, "foldedCalls");
    aember_json_begin_array(&writer);
    for (uint32_t index = 1; index < count; index++) {
        aember_node_t child = host->node_child(call, node, index);
        if (strcmp(host->node_type(call, child), "call") == 0) {
            uint32_t child_start = 0;
            uint32_t child_end = 0;
            host->node_range(call, child, &child_start, &child_end);
            aember_json_begin_array(&writer);
            aember_json_integer_value(&writer, child_start);
            aember_json_integer_value(&writer, child_end);
            aember_json_end_array(&writer);
        }
    }
    aember_json_end_array(&writer);
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Whether a shape's labels are a signature's: the first word of
/// each of the signature's parameters, each followed by a colon.
/// @param call {"shape", "signature"}
/// @return AEMBER_OK, or AEMBER_FAILED for bad input
static aember_status_t graph_accepts(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *shape = aember_json_get_string(input, "shape");
    const char *signature = aember_json_get_string(input, "signature");
    if (shape == NULL || signature == NULL) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "accepts needs a shape and a signature.");
    }
    char labels[256] = "";
    size_t length = 0;
    const char *cursor = strchr(signature, '(');
    bool readable = cursor != NULL;
    while (readable && *cursor != ')' && *cursor != '\0') {
        cursor++;
        while (*cursor == ' ') {
            cursor++;
        }
        const char *word = cursor;
        while (*cursor != ' ' && *cursor != ':' && *cursor != ',' && *cursor != ')' && *cursor != '\0') {
            cursor++;
        }
        if (cursor > word && length + (size_t)(cursor - word) + 2 < sizeof(labels)) {
            memcpy(labels + length, word, (size_t)(cursor - word));
            length += (size_t)(cursor - word);
            labels[length++] = ':';
            labels[length] = '\0';
        }
        while (*cursor != ',' && *cursor != ')' && *cursor != '\0') {
            cursor++;
        }
    }
    // A signature that can't be read accepts every call
    bool accepted = !readable || strcmp(labels, shape) == 0;
    aember_json_free(input);
    call->host->reply(call, accepted ? "true" : "false", accepted ? 4 : 5);
    return AEMBER_OK;
}

static const aember_code_graph_t language_graph = {
    .symbols = graph_symbols,
    .kind_keywords = graph_kind_keywords,
    .name_fields = graph_name_fields,
    .name_child_types = graph_name_child_types,
    .names_are_uses = graph_names_are_uses,
    .imports = graph_imports,
    .anonymous_functions = graph_anonymous_functions,
    .first_declarators = graph_first_declarators,
    .file_scoped_modifiers = graph_file_scoped,
    .call_node_types = graph_call_types,
    .call_shape = graph_call_shape,
    .accepts = graph_accepts,
};

/// A stand-in for a TSLanguage: the tests only check it comes back
static const int grammar_stand_in = 42;

/// @brief The grammar's tree_sitter_testlang().
/// @return The stand-in
static const void *tree_sitter_testlang(void) {
    return &grammar_stand_in;
}

static const aember_language_t language = {
    .id = "testlang",
    .display_name = {"Test Language", language_name_translations},
    .extensions = language_extensions,
    .file_names = language_file_names,
    .file_name_prefixes = language_prefixes,
    .shebang_interpreters = language_shebangs,
    .lsp_language_id = "testlang",
    .lsp_language_ids_by_extension = language_lsp_ids,
    .line_comment = "#",
    .block_comment_start = "#[",
    .block_comment_end = "]#",
    .doc_comment = "##",
    .grammar = tree_sitter_testlang,
    .grammar_abi = 15,
    .queries = {.highlights = "(identifier) @variable\n", .folds = "(block) @fold\n"},
    .inherits_queries_from = NULL,
    .code_graph = &language_graph,
};

// MARK: - Language Server

static const char *const server_arguments[] = {"--stdio", NULL};
static const char *const server_languages[] = {"testlang", "testlang-extended", NULL};
static const char *const server_search[] = {"~/.test-ls/bin", NULL};

/// @brief Finds the server as sh, which every host has.
/// @param call {}
/// @return AEMBER_OK
static aember_status_t server_locate(aember_call_t *call) {
    char *path = NULL;
    if (call->host->find_executable(call, "sh", NULL, &path) != AEMBER_OK) {
        return aember_reply_null(call);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_string_value(&writer, path);
    call->host->release(path);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Accepts an executable file.
/// @param call {"path"}
/// @return AEMBER_OK
static aember_status_t server_accepts(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    aember_file_info_t info;
    const char *path = aember_json_get_string(input, "path");
    bool accepted = path != NULL && call->host->stat(call, path, &info) == AEMBER_OK && info.executable && info.resolved_kind == AEMBER_FILE_REGULAR;
    aember_json_free(input);
    call->host->reply(call, accepted ? "true" : "false", accepted ? 4 : 5);
    return AEMBER_OK;
}

/// @brief The configured arguments, then the project's root.
/// @param call {"arguments"}
/// @return AEMBER_OK
static aember_status_t server_project_arguments(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const aember_json_t *arguments = aember_json_get(input, "arguments");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    for (size_t index = 0; index < aember_json_count(arguments); index++) {
        aember_json_value(&writer, aember_json_at(arguments, index));
    }
    char root[1024];
    snprintf(root, sizeof(root), "--root=%s", call->project_root);
    aember_json_string_value(&writer, root);
    aember_json_end_array(&writer);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Writes .aember/test-ls/prepared in the project.
/// @param call {}
/// @return AEMBER_OK, or AEMBER_FAILED when it can't be written
static aember_status_t server_prepare(aember_call_t *call) {
    char *folder = join_path(call->project_root, ".aember/test-ls");
    char *file = join_path(folder, "prepared");
    aember_status_t status = call->host->make_directory(call, folder);
    if (status == AEMBER_OK) {
        status = call->host->write(call, file, "yes\n", 4, AEMBER_WRITE_ATOMIC);
    }
    free(folder);
    free(file);
    if (status != AEMBER_OK) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "The server couldn't be prepared.");
    }
    return aember_reply_null(call);
}

static const aember_language_server_t language_server = {
    .name = "test-ls",
    .executable = "test-ls",
    .arguments = server_arguments,
    .languages = server_languages,
    .server_key = "test",
    .priority = 10,
    .search_directories = server_search,
    .initialization_options = "{\"verbose\":true}",
    .install_guidance = {"Install test-ls.", NULL},
    .restart_triggers = AEMBER_RESTART_COMPILATION_DATABASE | AEMBER_RESTART_BUILD_SERVER,
    .locate = server_locate,
    .accepts = server_accepts,
    .project_arguments = server_project_arguments,
    .prepare = server_prepare,
    .tool = "test-ls",
};

// MARK: - Tools

static const aember_tool_release_t tool_macos = {"macos", "https://example.com/test-ls-macos.tar.gz", "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff", "test-ls/bin/test-ls"};
static const aember_tool_release_t tool_linux = {"linux-x86_64", "https://example.com/test-ls-linux.gz", "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100", NULL};
static const aember_tool_guidance_t tool_brew = {"brew", "brew install test-ls"};
static const aember_tool_guidance_t tool_any = {"any", "Download test-ls from example.com."};

static const aember_tool_t tool = {
    .id = "test-ls",
    .display_name = {"Test LS", NULL},
    .kind = AEMBER_TOOL_MANAGED,
    .executable = "test-ls",
    .project_paths = (const char *const[]){"node_modules/.bin", NULL},
    .search_directories = (const char *const[]){"~/.test/bin", NULL},
    .path_setting = "testLsPath",
    .version = "4.5.6",
    .source = AEMBER_SOURCE_RELEASE,
    .releases = (const aember_tool_release_t *const[]){&tool_macos, &tool_linux, NULL},
    .guidance = (const aember_tool_guidance_t *const[]){&tool_brew, &tool_any, NULL},
};

static const aember_tool_t *const tools[] = {&tool, NULL};

// MARK: - Build System

/// @brief Detects build.test in the root: its first line is the target.
/// @param call {}
/// @return AEMBER_OK
static aember_status_t build_detect(aember_call_t *call) {
    char *path = join_path(call->project_root, "build.test");
    char *data = NULL;
    size_t length = 0;
    aember_status_t status = call->host->read(call, path, &data, &length);
    free(path);
    if (status == AEMBER_NOT_FOUND) {
        return aember_reply_null(call);
    }
    if (status != AEMBER_OK) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "build.test couldn't be read.");
    }
    size_t line_length = strcspn(data, "\r\n");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "id", "testbuild");
    aember_json_field_string(&writer, "displayName", "Test Build");
    static const char *const build_files[] = {"build.test", NULL};
    aember_json_field_strings(&writer, "buildFiles", build_files);
    aember_json_key(&writer, "state");
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "target");
    aember_json_string_bytes(&writer, data, line_length);
    aember_json_end_object(&writer);
    aember_json_end_object(&writer);
    call->host->release(data);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Builds with make and the target, tests with testrunner.
/// @param call {"system", "action", "config", "filter",
/// "outputDirectory", "tools"}
/// @return AEMBER_OK, or AEMBER_FAILED with badFilter or unsupported
static aember_status_t build_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *action = aember_json_get_string(input, "action");
    const char *target = aember_json_get_string(aember_json_get(aember_json_get(input, "system"), "state"), "target");
    const char *configuration = aember_json_get_string(aember_json_get(input, "config"), "configuration");
    const char *filter = aember_json_get_string(input, "filter");
    const char *output_directory = aember_json_get_string(input, "outputDirectory");
    const char *make = aember_json_get_string(aember_json_get(input, "tools"), "make");
    aember_status_t status = AEMBER_OK;
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    if (action != NULL && strcmp(action, "build") == 0 && target != NULL) {
        char configuration_argument[256] = "";
        if (configuration != NULL) {
            snprintf(configuration_argument, sizeof(configuration_argument), "CONFIG=%s", configuration);
        }
        const char *arguments[] = {target, configuration != NULL ? configuration_argument : NULL, NULL};
        aember_json_begin_object(&writer);
        aember_json_key(&writer, "steps");
        aember_json_begin_array(&writer);
        write_step(&writer, make != NULL ? make : "make", arguments);
        aember_json_end_array(&writer);
        aember_json_field_string(&writer, "environment", "testbuild");
        aember_json_key(&writer, "report");
        aember_json_null_value(&writer);
        aember_json_end_object(&writer);
    } else if (action != NULL && strcmp(action, "test") == 0) {
        if (filter != NULL && strchr(filter, '*') != NULL) {
            aember_json_free(input);
            return aember_reply_error(call, AEMBER_FAILED, "badFilter", "testrunner's filters take no wildcards.");
        }
        const char *arguments[] = {"--filter", filter, NULL};
        char *report = join_path(output_directory != NULL ? output_directory : call->project_root, "report.json");
        aember_json_begin_object(&writer);
        aember_json_key(&writer, "steps");
        aember_json_begin_array(&writer);
        write_step(&writer, "testrunner", filter != NULL ? arguments : NULL);
        aember_json_end_array(&writer);
        aember_json_field_string(&writer, "environment", "testbuild");
        aember_json_key(&writer, "report");
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "path", report);
        aember_json_field_string(&writer, "format", "testreport");
        aember_json_end_object(&writer);
        aember_json_end_object(&writer);
        free(report);
    } else {
        aember_json_free(input);
        aember_json_writer_free(&writer);
        return aember_reply_error(call, AEMBER_FAILED, "unsupported", "Test Build has no such command.");
    }
    aember_json_free(input);
    return aember_json_reply(call, &writer, status);
}

/// @brief Writes .aember/compile_commands.json, one entry per source the
/// build lists, after checking a spawned process echoes its input.
/// @param call {"system", "tools"}
/// @return AEMBER_OK, AEMBER_CANCELED, or AEMBER_FAILED
static aember_status_t build_compilation_database(aember_call_t *call) {
    const aember_host_t *host = call->host;
    if (host->canceled(call)) {
        return aember_reply_error(call, AEMBER_CANCELED, "canceled", NULL);
    }
    host->output(call, "Listing sources");
    // The sources, as the build tool lists them
    static const char *const list_arguments[] = {"-c", "printf 'main.tl\\nlib.tl\\n'", NULL};
    aember_launch_t list = {.executable = "sh", .arguments = list_arguments, .error_output = AEMBER_ERROR_SEPARATE};
    aember_run_result_t result;
    aember_status_t status = host->run(call, &list, 10000, &result);
    if (status != AEMBER_OK || result.status != 0) {
        if (status == AEMBER_OK) {
            host->release(result.output);
            host->release(result.error_output);
        }
        return aember_reply_error(call, AEMBER_FAILED, "failed", "The sources couldn't be listed.");
    }
    // A process read event by event, its input written through a pipe
    static const char *const cat_arguments[] = {NULL};
    aember_launch_t echo = {.executable = "cat", .arguments = cat_arguments, .input_pipe = true, .error_output = AEMBER_ERROR_DISCARDED};
    aember_process_t *process = NULL;
    if (host->spawn(call, &echo, &process) != AEMBER_OK) {
        host->release(result.output);
        host->release(result.error_output);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "cat couldn't be started.");
    }
    host->process_write(process, "ping", 4);
    host->process_close_input(process);
    char echoed[16] = "";
    size_t echoed_length = 0;
    int exit_status = -1;
    aember_process_event_t event;
    while (host->process_next(process, &event) == AEMBER_OK) {
        if (event.kind == AEMBER_PROCESS_EXITED) {
            exit_status = event.status;
            break;
        }
        if (event.kind == AEMBER_PROCESS_OUTPUT && echoed_length + event.length < sizeof(echoed)) {
            memcpy(echoed + echoed_length, event.data, event.length);
            echoed_length += event.length;
        }
    }
    host->process_release(process);
    if (exit_status != 0 || echoed_length != 4 || memcmp(echoed, "ping", 4) != 0) {
        host->release(result.output);
        host->release(result.error_output);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "cat didn't echo its input.");
    }
    host->output(call, "Writing compile_commands.json");
    aember_json_writer_t database;
    aember_json_writer_init(&database);
    aember_json_begin_array(&database);
    const char *cursor = result.output;
    const char *end = result.output + result.output_length;
    while (cursor < end) {
        const char *newline = memchr(cursor, '\n', (size_t)(end - cursor));
        const char *line_end = newline != NULL ? newline : end;
        if (line_end > cursor) {
            aember_json_begin_object(&database);
            aember_json_field_string(&database, "directory", call->project_root);
            aember_json_key(&database, "file");
            aember_json_string_bytes(&database, cursor, (size_t)(line_end - cursor));
            aember_json_end_object(&database);
        }
        cursor = line_end + 1;
    }
    aember_json_end_array(&database);
    host->release(result.output);
    host->release(result.error_output);
    char *path = join_path(call->project_root, ".aember/compile_commands.json");
    size_t length = 0;
    const char *text = aember_json_writer_text(&database, &length);
    status = text == NULL ? AEMBER_FAILED : host->write(call, path, text, length, AEMBER_WRITE_ATOMIC | AEMBER_WRITE_CREATE_FOLDERS);
    aember_json_writer_free(&database);
    if (status != AEMBER_OK) {
        free(path);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "compile_commands.json couldn't be written.");
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "kind", "generated");
    aember_json_field_string(&writer, "path", path);
    aember_json_end_object(&writer);
    free(path);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const aember_build_system_t build_system = {
    .id = "testbuild",
    .priority = 50,
    .detect = build_detect,
    .command = build_command,
    .compilation_database = build_compilation_database,
};

// MARK: - Package Manager

/// @brief Finds test.pkg in a folder.
/// @param call {"folder"}
/// @return AEMBER_OK
static aember_status_t packages_manifest(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *folder = aember_json_get_string(input, "folder");
    char *path = folder != NULL ? join_path(folder, "test.pkg") : NULL;
    aember_file_info_t info;
    aember_status_t status = AEMBER_OK;
    if (path != NULL && call->host->stat(call, path, &info) == AEMBER_OK) {
        aember_json_writer_t writer;
        aember_json_writer_init(&writer);
        aember_json_string_value(&writer, path);
        status = aember_json_reply(call, &writer, AEMBER_OK);
    } else {
        status = aember_reply_null(call);
    }
    free(path);
    aember_json_free(input);
    return status;
}

/// @brief The folder a manifest is in, as a new string.
/// @param manifest The manifest's path
/// @return The folder, the caller's to free
static char *manifest_folder(const char *manifest) {
    const char *slash = strrchr(manifest, '/');
    size_t length = slash != NULL ? (size_t)(slash - manifest) : 0;
    char *folder = malloc(length + 1);
    if (folder != NULL) {
        memcpy(folder, manifest, length);
        folder[length] = '\0';
    }
    return folder;
}

/// @brief test.lock beside the manifest.
/// @param call {"manifest"}
/// @return AEMBER_OK
static aember_status_t packages_lockfiles(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *manifest = aember_json_get_string(input, "manifest");
    if (manifest == NULL) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "unreadable", "No manifest was given.");
    }
    char *folder = manifest_folder(manifest);
    char *lock = join_path(folder, "test.lock");
    const char *lockfiles[] = {lock, NULL};
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    aember_json_string_value(&writer, lockfiles[0]);
    aember_json_end_array(&writer);
    free(folder);
    free(lock);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief The tool is sh, as every host has one.
/// @param call {"manifest"}
/// @return AEMBER_OK
static aember_status_t packages_find_tool(aember_call_t *call) {
    return server_locate(call);
}

/// @brief Writes a rule from a requirement as written.
/// @param writer The writer
/// @param requirement "path:..." or a requirement string
static void write_rule(aember_json_writer_t *writer, const char *requirement, size_t length) {
    aember_json_begin_object(writer);
    if (length > 5 && strncmp(requirement, "path:", 5) == 0) {
        aember_json_field_string(writer, "type", "path");
        aember_json_key(writer, "value");
        aember_json_string_bytes(writer, requirement + 5, length - 5);
    } else {
        aember_json_field_string(writer, "type", "requirement");
        aember_json_key(writer, "value");
        aember_json_string_bytes(writer, requirement, length);
    }
    aember_json_end_object(writer);
}

/// @brief The kind a manifest line's word names.
/// @param word The line's first word
/// @param length Its length
/// @return The kind, or NULL when it names none
static const char *dependency_kind(const char *word, size_t length) {
    static const char *const words[] = {"dep", "dev", "build", "optional"};
    static const char *const kinds[] = {"normal", "dev", "build", "optional"};
    for (size_t index = 0; index < 4; index++) {
        if (strlen(words[index]) == length && strncmp(word, words[index], length) == 0) {
            return kinds[index];
        }
    }
    return NULL;
}

/// @brief Reads test.pkg and test.lock into a graph.
/// @param call {"manifest"}
/// @return AEMBER_OK, or AEMBER_FAILED with unreadable
static aember_status_t packages_read_graph(aember_call_t *call) {
    const aember_host_t *host = call->host;
    aember_json_t *input = aember_json_parse_input(call);
    const char *manifest = aember_json_get_string(input, "manifest");
    char *text = NULL;
    size_t length = 0;
    if (manifest == NULL || host->read(call, manifest, &text, &length) != AEMBER_OK) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "unreadable", "test.pkg couldn't be read.");
    }
    char *folder = manifest_folder(manifest);
    char *lock_path = join_path(folder, "test.lock");
    char *lock = NULL;
    size_t lock_length = 0;
    bool resolved = host->read(call, lock_path, &lock, &lock_length) == AEMBER_OK;
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "dependencies");
    aember_json_begin_array(&writer);
    char root_name[128] = "";
    for (char *line = strtok(text, "\n"); line != NULL; line = strtok(NULL, "\n")) {
        size_t word_length = strcspn(line, " ");
        if (word_length == 4 && strncmp(line, "name", 4) == 0) {
            snprintf(root_name, sizeof(root_name), "%s", line + 5);
            continue;
        }
        const char *kind = dependency_kind(line, word_length);
        if (kind == NULL || line[word_length] != ' ') {
            continue;
        }
        const char *name = line + word_length + 1;
        size_t name_length = strcspn(name, " ");
        const char *requirement = name[name_length] == ' ' ? name + name_length + 1 : NULL;
        aember_json_begin_object(&writer);
        aember_json_key(&writer, "name");
        aember_json_string_bytes(&writer, name, name_length);
        aember_json_key(&writer, "rule");
        if (requirement != NULL) {
            write_rule(&writer, requirement, strlen(requirement));
        } else {
            aember_json_null_value(&writer);
        }
        aember_json_field_string(&writer, "kind", kind);
        if (resolved) {
            aember_json_key(&writer, "resolvedID");
            aember_json_string_bytes(&writer, name, name_length);
        }
        aember_json_end_object(&writer);
    }
    aember_json_end_array(&writer);
    aember_json_field_string(&writer, "rootName", root_name);
    aember_json_key(&writer, "packages");
    aember_json_begin_array(&writer);
    for (char *line = resolved ? strtok(lock, "\n") : NULL; line != NULL; line = strtok(NULL, "\n")) {
        char *save = line;
        size_t name_length = strcspn(save, " ");
        aember_json_begin_object(&writer);
        aember_json_key(&writer, "id");
        aember_json_string_bytes(&writer, save, name_length);
        aember_json_key(&writer, "name");
        aember_json_string_bytes(&writer, save, name_length);
        save += name_length;
        if (*save == ' ') {
            save++;
            size_t version_length = strcspn(save, " ");
            aember_json_key(&writer, "version");
            aember_json_string_bytes(&writer, save, version_length);
            save += version_length;
        }
        aember_json_key(&writer, "source");
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "type", "registry");
        aember_json_field_string(&writer, "value", "https://registry.test");
        aember_json_end_object(&writer);
        aember_json_key(&writer, "dependencies");
        aember_json_begin_array(&writer);
        while (*save == ' ') {
            save++;
            size_t dependency_length = strcspn(save, " ");
            aember_json_string_bytes(&writer, save, dependency_length);
            save += dependency_length;
        }
        aember_json_end_array(&writer);
        aember_json_end_object(&writer);
    }
    aember_json_end_array(&writer);
    aember_json_field_bool(&writer, "isResolved", resolved);
    aember_json_field_bool(&writer, "hasEdges", resolved);
    aember_json_field_bool(&writer, "isWorkspaceOnly", false);
    aember_json_end_object(&writer);
    host->release(text);
    host->release(lock);
    free(folder);
    free(lock_path);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief The line of the manifest that declares a dependency.
/// @param call {"manifest", "dependency", "manifestText"}
/// @return AEMBER_OK
static aember_status_t packages_declaration_line(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *name = aember_json_get_string(aember_json_get(input, "dependency"), "name");
    const char *text = aember_json_get_string(input, "manifestText");
    int64_t found = 0;
    int64_t line = 1;
    size_t name_length = name != NULL ? strlen(name) : 0;
    for (const char *cursor = text; cursor != NULL && name != NULL && *cursor != '\0'; line++) {
        const char *space = strchr(cursor, ' ');
        const char *newline = strchr(cursor, '\n');
        if (space != NULL && (newline == NULL || space < newline) && strncmp(space + 1, name, name_length) == 0 && (space[1 + name_length] == ' ' || space[1 + name_length] == '\n' || space[1 + name_length] == '\0')) {
            found = line;
            break;
        }
        cursor = newline != NULL ? newline + 1 : NULL;
    }
    aember_json_free(input);
    if (found == 0) {
        return aember_reply_null(call);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_integer_value(&writer, found);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Commands for each change: the tool adds, updates and resolves;
/// removing and changing a rule edit the manifest's text.
/// @param call {"manifest", "change", "graph", "manifestText", "member"}
/// @return AEMBER_OK, or AEMBER_FAILED with invalidArgument or
/// notWrittenLiterally
static aember_status_t packages_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const aember_json_t *change = aember_json_get(input, "change");
    const char *type = aember_json_get_string(change, "type");
    const char *text = aember_json_get_string(input, "manifestText");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    if (type != NULL && strcmp(type, "add") == 0) {
        const aember_json_t *spec = aember_json_get(change, "spec");
        const char *name = aember_json_get_string(spec, "name");
        const char *requirement = aember_json_get_string(aember_json_get(spec, "rule"), "value");
        if (is_invalid_argument(name) || (requirement != NULL && is_invalid_argument(requirement))) {
            aember_json_writer_free(&writer);
            aember_status_t failed = aember_reply_error(call, AEMBER_FAILED, "invalidArgument", name);
            aember_json_free(input);
            return failed;
        }
        const char *arguments[] = {"add", name, requirement, NULL};
        aember_json_key(&writer, "manifestText");
        aember_json_null_value(&writer);
        aember_json_key(&writer, "steps");
        aember_json_begin_array(&writer);
        write_step(&writer, "testpkg", arguments);
        aember_json_end_array(&writer);
    } else if (type != NULL && (strcmp(type, "remove") == 0 || strcmp(type, "changeRule") == 0)) {
        const char *name = aember_json_get_string(change, "name");
        const char *rule = aember_json_get_string(aember_json_get(change, "rule"), "value");
        bool removing = strcmp(type, "remove") == 0;
        // Copy the text, leaving out or rewriting the dependency's line
        aember_json_writer_t edited;
        aember_json_writer_init(&edited);
        char *copy = text != NULL ? strdup(text) : NULL;
        size_t capacity = (text != NULL ? strlen(text) : 0) + (rule != NULL ? strlen(rule) : 0) + 64;
        char *result = malloc(capacity);
        size_t length = 0;
        bool found = false;
        for (char *line = copy != NULL ? strtok(copy, "\n") : NULL; line != NULL && result != NULL; line = strtok(NULL, "\n")) {
            size_t word_length = strcspn(line, " ");
            const char *line_name = line[word_length] == ' ' ? line + word_length + 1 : "";
            size_t line_name_length = strcspn(line_name, " ");
            bool matches = name != NULL && dependency_kind(line, word_length) != NULL && line_name_length == strlen(name) && strncmp(line_name, name, line_name_length) == 0;
            if (matches) {
                found = true;
                if (removing) {
                    continue;
                }
                length += (size_t)snprintf(result + length, capacity - length, "%.*s %s %s\n", (int)word_length, line, name, rule != NULL ? rule : "");
                continue;
            }
            length += (size_t)snprintf(result + length, capacity - length, "%s\n", line);
        }
        free(copy);
        aember_json_writer_free(&edited);
        if (!found || result == NULL) {
            free(result);
            aember_json_writer_free(&writer);
            aember_status_t failed = aember_reply_error(call, AEMBER_FAILED, "notWrittenLiterally", name);
            aember_json_free(input);
            return failed;
        }
        aember_json_key(&writer, "manifestText");
        aember_json_string_bytes(&writer, result, length);
        free(result);
        static const char *const resolve[] = {"resolve", NULL};
        aember_json_key(&writer, "steps");
        aember_json_begin_array(&writer);
        write_step(&writer, "testpkg", resolve);
        aember_json_end_array(&writer);
    } else if (type != NULL && strcmp(type, "update") == 0) {
        const aember_json_t *names = aember_json_get(change, "names");
        aember_json_key(&writer, "manifestText");
        aember_json_null_value(&writer);
        aember_json_key(&writer, "steps");
        aember_json_begin_array(&writer);
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "executable", "testpkg");
        aember_json_key(&writer, "arguments");
        aember_json_begin_array(&writer);
        aember_json_string_value(&writer, "update");
        for (size_t index = 0; index < aember_json_count(names); index++) {
            aember_json_value(&writer, aember_json_at(names, index));
        }
        aember_json_end_array(&writer);
        aember_json_end_object(&writer);
        aember_json_end_array(&writer);
    } else if (type != NULL && strcmp(type, "resolve") == 0) {
        static const char *const resolve[] = {"resolve", NULL};
        aember_json_key(&writer, "manifestText");
        aember_json_null_value(&writer);
        aember_json_key(&writer, "steps");
        aember_json_begin_array(&writer);
        write_step(&writer, "testpkg", resolve);
        aember_json_end_array(&writer);
    } else {
        aember_json_writer_free(&writer);
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "unsupported", "testpkg can't make that change.");
    }
    aember_json_end_object(&writer);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Asks the registry for each package's versions: its answer is
/// {"compatible", "latest", "advisory"}.
/// @param call {"manifest", "graph"}
/// @return AEMBER_OK
static aember_status_t packages_check(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const aember_json_t *packages = aember_json_get(aember_json_get(input, "graph"), "packages");
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_writer_t advisories;
    aember_json_writer_init(&advisories);
    aember_json_begin_array(&advisories);
    aember_json_writer_t problems;
    aember_json_writer_init(&problems);
    aember_json_begin_array(&problems);
    aember_json_key(&writer, "updates");
    aember_json_begin_array(&writer);
    for (size_t index = 0; index < aember_json_count(packages); index++) {
        const aember_json_t *package = aember_json_at(packages, index);
        const char *id = aember_json_get_string(package, "id");
        const char *version = aember_json_get_string(package, "version");
        char url[512];
        snprintf(url, sizeof(url), "https://registry.test/packages/%s", id != NULL ? id : "");
        aember_http_response_t response;
        if (call->host->http_get(call, url, NULL, &response) != AEMBER_OK || response.status != 200) {
            char problem[256];
            snprintf(problem, sizeof(problem), "Couldn't check %s.", id != NULL ? id : "a package");
            aember_json_string_value(&problems, problem);
            continue;
        }
        aember_json_t *answer = aember_json_parse(response.body, response.body_length);
        call->host->release(response.body);
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "packageID", id);
        aember_json_field_string(&writer, "current", version);
        aember_json_field_string(&writer, "compatible", aember_json_get_string(answer, "compatible"));
        aember_json_field_string(&writer, "latest", aember_json_get_string(answer, "latest"));
        aember_json_end_object(&writer);
        const char *advisory = aember_json_get_string(answer, "advisory");
        if (advisory != NULL) {
            aember_json_begin_object(&advisories);
            aember_json_field_string(&advisories, "packageID", id);
            aember_json_field_string(&advisories, "version", version);
            aember_json_field_string(&advisories, "identifier", advisory);
            aember_json_field_string(&advisories, "title", "A test advisory");
            aember_json_field_string(&advisories, "severity", "high");
            aember_json_end_object(&advisories);
        }
        aember_json_free(answer);
    }
    aember_json_end_array(&writer);
    aember_json_end_array(&advisories);
    aember_json_end_array(&problems);
    // Parse the side lists back to write them into the reply
    size_t length = 0;
    const char *text = aember_json_writer_text(&advisories, &length);
    aember_json_t *advisory_list = aember_json_parse(text, length);
    text = aember_json_writer_text(&problems, &length);
    aember_json_t *problem_list = aember_json_parse(text, length);
    aember_json_key(&writer, "advisories");
    aember_json_value(&writer, advisory_list);
    aember_json_key(&writer, "problems");
    aember_json_value(&writer, problem_list);
    aember_json_end_object(&writer);
    aember_json_free(advisory_list);
    aember_json_free(problem_list);
    aember_json_writer_free(&advisories);
    aember_json_writer_free(&problems);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Search, and git URLs typed in.
/// @param call {"folder"}
/// @return AEMBER_OK
static aember_status_t packages_add_sources(aember_call_t *call) {
    static const char reply[] = "[{\"source\":\"search\",\"searchable\":true},{\"source\":\"url\",\"searchable\":false}]";
    call->host->reply(call, reply, sizeof(reply) - 1);
    return AEMBER_OK;
}

/// @brief Fetches a registry URL and replies with its body as it is.
/// @param call The call
/// @param url The URL
/// @return AEMBER_OK, or AEMBER_FAILED with offline or status
static aember_status_t reply_with_registry(aember_call_t *call, const char *url) {
    aember_http_response_t response;
    if (call->host->http_get(call, url, NULL, &response) != AEMBER_OK) {
        return aember_reply_error(call, AEMBER_FAILED, "offline", "The registry couldn't be reached.");
    }
    if (response.status != 200) {
        call->host->release(response.body);
        aember_json_writer_t writer;
        aember_json_writer_init(&writer);
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "error", "status");
        aember_json_field_integer(&writer, "status", response.status);
        aember_json_field_string(&writer, "message", "The registry answered with an error.");
        aember_json_end_object(&writer);
        return aember_json_reply(call, &writer, AEMBER_FAILED);
    }
    call->host->reply(call, response.body, response.body_length);
    call->host->release(response.body);
    return AEMBER_OK;
}

/// @brief Searches the registry.
/// @param call {"source", "folder", "query"}
/// @return AEMBER_OK, or AEMBER_FAILED
static aember_status_t packages_search(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    char url[512];
    snprintf(url, sizeof(url), "https://registry.test/search?q=%s", aember_json_get_string(input, "query") != NULL ? aember_json_get_string(input, "query") : "");
    aember_json_free(input);
    return reply_with_registry(call, url);
}

/// @brief A result's details from the registry.
/// @param call {"source", "folder", "result"}
/// @return AEMBER_OK, or AEMBER_FAILED
static aember_status_t packages_search_details(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *location = aember_json_get_string(aember_json_get(input, "result"), "location");
    char url[512];
    snprintf(url, sizeof(url), "https://registry.test/details/%s", location != NULL ? location : "");
    aember_json_free(input);
    return reply_with_registry(call, url);
}

/// @brief The last component, lowercased, without .git.
/// @param call {"location"}
/// @return AEMBER_OK
static aember_status_t packages_identity(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *location = aember_json_get_string(input, "location");
    const char *last = location != NULL ? strrchr(location, '/') : NULL;
    last = last != NULL ? last + 1 : (location != NULL ? location : "");
    char identity[256];
    snprintf(identity, sizeof(identity), "%s", last);
    size_t length = strlen(identity);
    if (length > 4 && strcmp(identity + length - 4, ".git") == 0) {
        identity[length - 4] = '\0';
    }
    for (char *c = identity; *c != '\0'; c++) {
        if (*c >= 'A' && *c <= 'Z') {
            *c = (char)(*c - 'A' + 'a');
        }
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_string_value(&writer, identity);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const char *const package_file_names[] = {"test.pkg", "test.lock", NULL};
static const char *const package_kinds[] = {"normal", "dev", "build", "optional", NULL};

static const aember_package_backend_t package_backend = {
    .id = "testpkg",
    .display_name = {"Test Packages", NULL},
    .tool_name = "testpkg",
    .install_hint = {"Install testpkg.", NULL},
    .package_file_names = package_file_names,
    .dependency_kinds = package_kinds,
    .bare_version_is_exact = true,
    .add_style = AEMBER_ADD_REQUIREMENT,
    .manifest = packages_manifest,
    .lockfiles = packages_lockfiles,
    .find_tool = packages_find_tool,
    .read_graph = packages_read_graph,
    .declaration_line = packages_declaration_line,
    .command = packages_command,
    .check = packages_check,
    .add_sources = packages_add_sources,
    .search = packages_search,
    .search_details = packages_search_details,
    .identity = packages_identity,
};

// MARK: - Output Parser

/// @brief A parser's state for one run
typedef struct output_state {
    /// The test whose details are being read, or "" outside a block
    char block[128];
} output_state_t;

static void *output_create(aember_call_t *call) {
    (void)call;
    return calloc(1, sizeof(output_state_t));
}

static void output_destroy(void *parser) {
    free(parser);
}

/// @brief Writes a test operation.
/// @param writer The writer, in the records array
/// @param name The test's name
/// @param name_length Its length
/// @param outcome passed, failed or skipped
/// @param duration Seconds, or a negative number for none
/// @param message Why it failed, or NULL
static void write_test(aember_json_writer_t *writer, const char *name, size_t name_length, const char *outcome, double duration, const char *message) {
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "op", "test");
    aember_json_key(writer, "result");
    aember_json_begin_object(writer);
    aember_json_key(writer, "name");
    aember_json_string_bytes(writer, name, name_length);
    aember_json_field_string(writer, "outcome", outcome);
    if (duration >= 0) {
        aember_json_key(writer, "duration");
        aember_json_number_value(writer, duration);
    }
    aember_json_field_string(writer, "message", message);
    aember_json_end_object(writer);
    aember_json_end_object(writer);
}

/// @brief Reads one line of the test tool's output.
/// @param call The line's text
/// @param parser The run's state
/// @return AEMBER_OK
static aember_status_t output_read(aember_call_t *call, void *parser) {
    output_state_t *state = parser;
    const char *line = call->input;
    size_t length = call->input_length;
    bool taken = true;
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "records");
    aember_json_begin_array(&writer);
    if (state->block[0] != '\0') {
        if (length == 3 && strncmp(line, "END", 3) == 0) {
            state->block[0] = '\0';
        } else {
            aember_json_begin_object(&writer);
            aember_json_field_string(&writer, "op", "appendToMessage");
            aember_json_field_string(&writer, "test", state->block);
            aember_json_key(&writer, "line");
            aember_json_string_bytes(&writer, line, length);
            aember_json_end_object(&writer);
        }
    } else if (length > 6 && strncmp(line, "BEGIN ", 6) == 0) {
        snprintf(state->block, sizeof(state->block), "%.*s", (int)(length - 6), line + 6);
        write_test(&writer, line + 6, length - 6, "failed", -1, NULL);
    } else if (length > 2 && strncmp(line, "E ", 2) == 0) {
        // E path:line: message
        const char *path = line + 2;
        const char *colon = memchr(path, ':', length - 2);
        const char *second = colon != NULL ? memchr(colon + 1, ':', (size_t)(line + length - colon - 1)) : NULL;
        if (second == NULL) {
            taken = false;
        } else {
            aember_json_begin_object(&writer);
            aember_json_field_string(&writer, "op", "add");
            aember_json_key(&writer, "diagnostic");
            aember_json_begin_object(&writer);
            aember_json_key(&writer, "path");
            aember_json_string_bytes(&writer, path, (size_t)(colon - path));
            aember_json_field_integer(&writer, "line", strtol(colon + 1, NULL, 10));
            aember_json_field_string(&writer, "severity", "error");
            const char *message = second + 1;
            while (*message == ' ') {
                message++;
            }
            aember_json_key(&writer, "message");
            aember_json_string_bytes(&writer, message, (size_t)(line + length - message));
            aember_json_end_object(&writer);
            aember_json_end_object(&writer);
        }
    } else if (length > 2 && strncmp(line, "W ", 2) == 0) {
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "op", "add");
        aember_json_key(&writer, "diagnostic");
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "severity", "warning");
        aember_json_key(&writer, "message");
        aember_json_string_bytes(&writer, line + 2, length - 2);
        aember_json_end_object(&writer);
        aember_json_end_object(&writer);
    } else if (length > 5 && strncmp(line, "  at ", 5) == 0) {
        // at path:line:column
        char place[512];
        snprintf(place, sizeof(place), "%.*s", (int)(length - 5), line + 5);
        char *first = strchr(place, ':');
        char *second = first != NULL ? strchr(first + 1, ':') : NULL;
        if (second == NULL) {
            taken = false;
        } else {
            *first = '\0';
            aember_json_begin_object(&writer);
            aember_json_field_string(&writer, "op", "placeLast");
            aember_json_field_string(&writer, "path", place);
            aember_json_field_integer(&writer, "line", strtol(first + 1, NULL, 10));
            aember_json_field_integer(&writer, "column", strtol(second + 1, NULL, 10));
            aember_json_end_object(&writer);
        }
    } else if (length > 2 && strncmp(line, "N ", 2) == 0) {
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "op", "noteToLast");
        aember_json_key(&writer, "note");
        aember_json_begin_object(&writer);
        aember_json_key(&writer, "message");
        aember_json_string_bytes(&writer, line + 2, length - 2);
        aember_json_end_object(&writer);
        aember_json_end_object(&writer);
    } else if (length > 5 && strncmp(line, "TEST ", 5) == 0) {
        // TEST name outcome [seconds]
        char words[3][128] = {"", "", ""};
        char copy[512];
        snprintf(copy, sizeof(copy), "%.*s", (int)(length - 5), line + 5);
        int count = sscanf(copy, "%127s %127s %127s", words[0], words[1], words[2]);
        if (count < 2) {
            taken = false;
        } else {
            double duration = count == 3 ? aember_json_number(NULL, -1) : -1;
            if (count == 3) {
                aember_json_t *number = aember_json_parse(words[2], strlen(words[2]));
                duration = aember_json_number(number, -1);
                aember_json_free(number);
            }
            write_test(&writer, words[0], strlen(words[0]), words[1], duration, NULL);
        }
    } else {
        taken = false;
    }
    aember_json_end_array(&writer);
    aember_json_field_bool(&writer, "taken", taken);
    aember_json_field_bool(&writer, "readingBlock", state->block[0] != '\0');
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Ends the run: a block never ended fails its test.
/// @param call {}
/// @param parser The run's state
/// @return AEMBER_OK
static aember_status_t output_finish(aember_call_t *call, void *parser) {
    output_state_t *state = parser;
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "records");
    aember_json_begin_array(&writer);
    if (state->block[0] != '\0') {
        write_test(&writer, state->block, strlen(state->block), "failed", -1, "The test's output ended early.");
        state->block[0] = '\0';
    }
    aember_json_end_array(&writer);
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const aember_output_parser_t output_parser = {
    .id = "testout",
    .create = output_create,
    .read = output_read,
    .finish = output_finish,
    .destroy = output_destroy,
};

// MARK: - Report Reader

/// @brief Reads a report: JSON whose "tests" are the records' shape.
/// @param call {"path"}
/// @return AEMBER_OK
static aember_status_t report_read(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *path = aember_json_get_string(input, "path");
    char *data = NULL;
    size_t length = 0;
    aember_json_t *report = NULL;
    if (path != NULL && call->host->read(call, path, &data, &length) == AEMBER_OK) {
        report = aember_json_parse(data, length);
        call->host->release(data);
    }
    aember_json_free(input);
    if (aember_json_type(aember_json_get(report, "tests")) != AEMBER_JSON_ARRAY) {
        aember_json_free(report);
        return aember_reply_null(call);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "diagnostics");
    aember_json_null_value(&writer);
    aember_json_key(&writer, "tests");
    aember_json_value(&writer, aember_json_get(report, "tests"));
    aember_json_end_object(&writer);
    aember_json_free(report);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const aember_report_reader_t report_reader = {
    .id = "testreport",
    .read = report_read,
};

// MARK: - The Pack

/// @brief Logs the greeting setting, and records that it ran in the
/// user's settings.
/// @param call {}
/// @return AEMBER_OK
static aember_status_t pack_activate(aember_call_t *call) {
    char *greeting = NULL;
    if (call->host->setting(call, AEMBER_SCOPE_ANY, "greeting", &greeting) == AEMBER_OK) {
        aember_json_t *value = aember_json_parse(greeting, strlen(greeting));
        char line[256];
        snprintf(line, sizeof(line), "greeting: %s", aember_json_string(value) != NULL ? aember_json_string(value) : "?");
        call->host->log(call, AEMBER_LOG_INFO, line);
        aember_json_free(value);
        call->host->release(greeting);
    }
    if (call->host->set_setting(call, AEMBER_SCOPE_USER, "activated", "true") != AEMBER_OK) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "The setting couldn't be kept.");
    }
    return aember_reply_null(call);
}

/// Set when deactivated, for the tests to see
static int deactivations;

static void pack_deactivate(void) {
    deactivations++;
}

static const aember_language_t *const languages[] = {&language, NULL};
static const aember_language_server_t *const language_servers[] = {&language_server, NULL};
static const aember_build_system_t *const build_systems[] = {&build_system, NULL};
static const aember_package_backend_t *const package_backends[] = {&package_backend, NULL};
static const aember_output_parser_t *const output_parsers[] = {&output_parser, NULL};
static const aember_report_reader_t *const report_readers[] = {&report_reader, NULL};
static const aember_pair_t summary_translations[] = {{"de", "Alles, einmal"}, {NULL, NULL}};

static const aember_pack_t pack = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR,
    .id = "test",
    .name = {"Test", NULL},
    .version = "1.2.3",
    .summary = {"One of everything", summary_translations},
    .author = "BitArts",
    .homepage = "https://example.com/test-pack",
    .activate = pack_activate,
    .deactivate = pack_deactivate,
    .languages = languages,
    .language_servers = language_servers,
    .build_systems = build_systems,
    .package_backends = package_backends,
    .output_parsers = output_parsers,
    .report_readers = report_readers,
    .tools = tools,
};

AEMBER_PACK_EXPORT const aember_pack_t *aember_pack_entry(const aember_host_t *host) {
    (void)host;
    return &pack;
}

/// @brief How many times the pack was deactivated, for the tests.
/// @return The count
AEMBER_PACK_EXPORT int test_pack_deactivations(void) {
    return deactivations;
}
