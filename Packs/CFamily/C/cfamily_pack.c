/**
    @file cfamily_pack.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Aember's C family language pack, written in C.
    @details
    The port of ../Sources/ to aember_pack.h, with what it gives:
    - Languages: C (.c, .h) and C++ (.cpp, .cc, .cxx, .hpp, .hh, .hxx and
      .mm, whose LSP id is objective-cpp), with the tree-sitter-c and
      tree-sitter-cpp grammars compiled in (../Grammar/) and their
      highlights queries (../Queries/, in pack_data.h). Objective-C files
      are the Objective-C pack's.
    - A language server: clangd, one per project for C, C++ and
      Objective-C (server key "c-family"), reading the compilation
      database in the project's .aember folder and restarted when it is
      written again. It comes with LLVM, so it is a toolchain tool.
    - Build systems: CMake (300), Ninja (400) and Make (600), each writing
      the compilation database clangd reads: CMake's own export, ninja's
      compdb tool, and make's database read by make_database.c.

    Its text is the Swift pack's Strings.xcstrings and its queries are
    ../Queries, both turned into pack_data.h by the SDK's
    C/Scripts/pack-c-data.py. Messages in replies and progress lines are
    English. Build it with the Makefile beside it.
*/

#include "aember_json.h"
#include "aember_util.h"
#include "make_database.h"
#include "pack_data.h"

#include <stdlib.h>
#include <string.h>

const void *tree_sitter_c(void);
const void *tree_sitter_cpp(void);

// MARK: - Languages

static const aember_symbol_rule_t c_symbols[] = {
    {"enum_specifier", AEMBER_SYMBOL_ENUM},
    {"enumerator", AEMBER_SYMBOL_ENUM_CASE},
    {"field_declaration", AEMBER_SYMBOL_PROPERTY},
    {"function_definition", AEMBER_SYMBOL_FUNCTION},
    {"struct_specifier", AEMBER_SYMBOL_STRUCT},
    {NULL, AEMBER_SYMBOL_OTHER},
};

static const aember_code_graph_t c_code_graph = {
    .symbols = c_symbols,
    .imports = (const char *const[]){"preproc_include", NULL},
};

static const aember_symbol_rule_t cpp_symbols[] = {
    {"class_specifier", AEMBER_SYMBOL_CLASS},
    {"enum_specifier", AEMBER_SYMBOL_ENUM},
    {"enumerator", AEMBER_SYMBOL_ENUM_CASE},
    {"field_declaration", AEMBER_SYMBOL_PROPERTY},
    {"function_definition", AEMBER_SYMBOL_FUNCTION},
    {"lambda_expression", AEMBER_SYMBOL_FUNCTION},
    {"module_declaration", AEMBER_SYMBOL_MODULE},
    {"namespace_definition", AEMBER_SYMBOL_NAMESPACE},
    {"struct_specifier", AEMBER_SYMBOL_STRUCT},
    {NULL, AEMBER_SYMBOL_OTHER},
};

static const aember_code_graph_t cpp_code_graph = {
    .symbols = cpp_symbols,
    .imports = (const char *const[]){"import_declaration", "preproc_include", NULL},
    .anonymous_functions = (const char *const[]){"lambda_expression", NULL},
};

static const aember_language_t c_language = {
    .id = "c",
    .display_name = {"C", NULL},
    .extensions = (const char *const[]){"c", "h", NULL},
    .lsp_language_id = "c",
    .line_comment = "//",
    .block_comment_start = "/*",
    .block_comment_end = "*/",
    .doc_comment = "/**",
    .grammar = tree_sitter_c,
    .grammar_abi = 15,
    .queries = {.highlights = pack_query_c_highlights},
    .code_graph = &c_code_graph,
};

static const aember_language_t cpp_language = {
    .id = "cpp",
    .display_name = {"C++", NULL},
    .extensions = (const char *const[]){"cpp", "cc", "cxx", "hpp", "hh", "hxx", "mm", NULL},
    .lsp_language_id = "cpp",
    .lsp_language_ids_by_extension = (const aember_pair_t[]){{"mm", "objective-cpp"}, {NULL, NULL}},
    .line_comment = "//",
    .block_comment_start = "/*",
    .block_comment_end = "*/",
    .doc_comment = "/**",
    .grammar = tree_sitter_cpp,
    .grammar_abi = 15,
    .queries = {.highlights = pack_query_cpp_highlights},
    .code_graph = &cpp_code_graph,
};

// MARK: - Language Server

/// @brief Adds --compile-commands-dir for the project's .aember folder.
/// @param call {"arguments": [string]}
/// @return AEMBER_OK
static aember_status_t clangd_project_arguments(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const aember_json_t *arguments = aember_json_get(input, "arguments");
    char *folder = aember_project_path(call, ".aember");
    char *option = folder != NULL ? aember_format("--compile-commands-dir=%s", folder) : NULL;
    free(folder);
    if (option == NULL) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    for (size_t i = 0; i < aember_json_count(arguments); i++) {
        aember_json_value(&writer, aember_json_at(arguments, i));
    }
    aember_json_string_value(&writer, option);
    aember_json_end_array(&writer);
    free(option);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Writes the compilation database again, when there is one, so
/// a clangd already running restarts on it.
/// @param call {}
/// @return AEMBER_OK
static aember_status_t clangd_prepare(aember_call_t *call) {
    char *path = aember_project_path(call, ".aember/compile_commands.json");
    size_t length = 0;
    char *data = path != NULL ? aember_read_file(call, path, &length) : NULL;
    if (data != NULL) {
        call->host->write(call, path, data, length, AEMBER_WRITE_ATOMIC);
    }
    free(data);
    free(path);
    return aember_reply_null(call);
}

static const aember_language_server_t clangd = {
    .name = "clangd",
    .executable = "clangd",
    .arguments = (const char *const[]){"--background-index", "--clang-tidy", NULL},
    .languages = (const char *const[]){"c", "cpp", "objective-c", "objective-cpp", NULL},
    .server_key = "c-family",
    .install_guidance = {"Install clangd for C/C++/Objective-C support:\n\n  brew install llvm\n\nOr install Xcode Command Line Tools:\n\n  xcode-select --install", pack_text_install_clangd_for_c_c_objective_translations},
    .restart_triggers = AEMBER_RESTART_COMPILATION_DATABASE,
    .project_arguments = clangd_project_arguments,
    .prepare = clangd_prepare,
    .tool = "clangd",
};

// MARK: - Tools

static const aember_tool_guidance_t clangd_brew = {"brew", "brew install llvm"};
static const aember_tool_guidance_t clangd_apt = {"apt", "sudo apt install clangd"};
static const aember_tool_guidance_t clangd_dnf = {"dnf", "sudo dnf install clang-tools-extra"};
static const aember_tool_guidance_t clangd_pacman = {"pacman", "sudo pacman -S clang"};
static const aember_tool_guidance_t clangd_any = {"any", "On a Mac, the Xcode Command Line Tools include clangd: xcode-select --install"};

static const aember_tool_t clangd_tool = {
    .id = "clangd",
    .display_name = {"clangd", NULL},
    .kind = AEMBER_TOOL_TOOLCHAIN,
    .executable = "clangd",
    .guidance = (const aember_tool_guidance_t *const[]){&clangd_brew, &clangd_apt, &clangd_dnf, &clangd_pacman, &clangd_any, NULL},
};

// MARK: - Replies

/// @brief Replies toolNotFound for a build tool missing on the host.
static aember_status_t reply_tool_not_found(aember_call_t *call, const char *tool) {
    char *message = aember_format("%s not found in PATH", tool);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "error", "toolNotFound");
    aember_json_field_string(&writer, "tool", tool);
    aember_json_field_string(&writer, "message", message != NULL ? message : tool);
    aember_json_end_object(&writer);
    free(message);
    aember_json_reply(call, &writer, AEMBER_FAILED);
    return AEMBER_FAILED;
}

/// @brief Replies "failed" with printf's formatting of a message.
static aember_status_t reply_failed(aember_call_t *call, const char *format, const char *argument) {
    char *message = aember_format(format, argument);
    aember_status_t status = aember_reply_error(call, AEMBER_FAILED, "failed", message != NULL ? message : "Out of memory.");
    free(message);
    return status;
}

/// @brief Replies a detected system.
/// @param call The call
/// @param id The system's id
/// @param display_name Its name
/// @param build_files Its build files, relative to the root
/// @param build_directory Its build folder, or NULL
static aember_status_t reply_system(aember_call_t *call, const char *id, const char *display_name, const char *const *build_files, const char *build_directory) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "id", id);
    aember_json_field_string(&writer, "displayName", display_name);
    aember_json_field_strings(&writer, "buildFiles", build_files);
    aember_json_key(&writer, "state");
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "buildDirectory");
    if (build_directory != NULL) {
        aember_json_string_value(&writer, build_directory);
    } else {
        aember_json_null_value(&writer);
    }
    aember_json_end_object(&writer);
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief One step of a command, written into an open steps array.
static void write_step(aember_json_writer_t *writer, const char *executable, const char *const *arguments) {
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "executable", executable);
    aember_json_field_strings(writer, "arguments", arguments);
    aember_json_end_object(writer);
}

/// @brief Replies a command of one step.
static aember_status_t reply_single(aember_call_t *call, const char *environment, const char *executable, const char *const *arguments) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "steps");
    aember_json_begin_array(&writer);
    write_step(&writer, executable, arguments);
    aember_json_end_array(&writer);
    aember_json_field_string(&writer, "environment", environment);
    aember_json_key(&writer, "report");
    aember_json_null_value(&writer);
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Replies ctest's command for a build folder, writing JUnit.
static aember_status_t reply_ctest(aember_call_t *call, const aember_json_t *input, const char *directory, const char *environment) {
    const char *filter = aember_json_get_string(input, "filter");
    const char *output_directory = aember_json_get_string(input, "outputDirectory");
    char *report = aember_path_join(output_directory != NULL ? output_directory : call->project_root, "junit.xml");
    if (report == NULL) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    const char *arguments[] = {"--test-dir", directory, "--output-on-failure", "--output-junit", report, filter != NULL ? "-R" : NULL, filter, NULL};
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "steps");
    aember_json_begin_array(&writer);
    write_step(&writer, "ctest", arguments);
    aember_json_end_array(&writer);
    aember_json_field_string(&writer, "environment", environment);
    aember_json_key(&writer, "report");
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "path", report);
    aember_json_field_string(&writer, "format", "junit");
    aember_json_end_object(&writer);
    aember_json_end_object(&writer);
    free(report);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief The build folder: build.json's, else the detected one, else a
/// default.
static const char *build_directory(const aember_json_t *input, const char *fallback) {
    const char *configured = aember_json_get_string(aember_json_get(input, "config"), "buildDirectory");
    if (configured != NULL) {
        return configured;
    }
    const char *detected = aember_json_get_string(aember_json_get(aember_json_get(input, "system"), "state"), "buildDirectory");
    return detected != NULL ? detected : fallback;
}

/// @brief Whether a path relative to a folder in the project exists.
static bool exists_in(aember_call_t *call, const char *folder, const char *name) {
    char *relative = aember_path_join(folder, name);
    char *path = relative != NULL ? aember_project_path(call, relative) : NULL;
    bool found = path != NULL && aember_exists(call, path);
    free(relative);
    free(path);
    return found;
}

/// @brief The launch environment for a build system's tool, from the
/// project's .aember files.
static bool environment_for(aember_call_t *call, const char *identifier, aember_strings_t *environment) {
    aember_strings_init(environment);
    return aember_build_environment(call, identifier, environment);
}

// MARK: - CMake

static const char *const cmake_directories[] = {"build", "cmake-build-debug", "cmake-build-release", NULL};

/// @brief A CMakeLists.txt in the root, with the first of the usual build
/// folders that exists.
/// @param call {}
/// @return AEMBER_OK
static aember_status_t cmake_detect(aember_call_t *call) {
    if (!exists_in(call, NULL, "CMakeLists.txt")) {
        return aember_reply_null(call);
    }
    const char *directory = NULL;
    for (size_t i = 0; cmake_directories[i] != NULL && directory == NULL; i++) {
        char *path = aember_project_path(call, cmake_directories[i]);
        if (path != NULL && aember_is_directory(call, path)) {
            directory = cmake_directories[i];
        }
        free(path);
    }
    return reply_system(call, "cmake", "CMake", (const char *const[]){"CMakeLists.txt", NULL}, directory);
}

/// @brief Builds with cmake --build, configuring a folder not configured
/// yet; tests with ctest.
/// @param call {"system", "action", "config", "filter", "outputDirectory",
/// "tools"}
/// @return AEMBER_OK
static aember_status_t cmake_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *directory = build_directory(input, "build");
    const char *action = aember_json_get_string(input, "action");
    aember_status_t status;
    if (action != NULL && strcmp(action, "build") == 0) {
        bool configured = exists_in(call, directory, "CMakeCache.txt");
        aember_json_writer_t writer;
        aember_json_writer_init(&writer);
        aember_json_begin_object(&writer);
        aember_json_key(&writer, "steps");
        aember_json_begin_array(&writer);
        if (!configured) {
            write_step(&writer, "cmake", (const char *const[]){"-S", ".", "-B", directory, NULL});
        }
        write_step(&writer, "cmake", (const char *const[]){"--build", directory, NULL});
        aember_json_end_array(&writer);
        aember_json_field_string(&writer, "environment", "cmake");
        aember_json_key(&writer, "report");
        aember_json_null_value(&writer);
        aember_json_end_object(&writer);
        status = aember_json_reply(call, &writer, AEMBER_OK);
    } else {
        status = reply_ctest(call, input, directory, "cmake");
    }
    aember_json_free(input);
    return status;
}

/// @brief Configures with cmake in its build folder.
/// @param call The call
/// @param cmake cmake's path
/// @param folder The build folder's path
/// @param output Gets what cmake printed
/// @return AEMBER_OK when cmake succeeded, AEMBER_FAILED when it failed,
/// or the status it couldn't be run with
static aember_status_t run_cmake(aember_call_t *call, const char *cmake, const char *folder, aember_buffer_t *output) {
    aember_strings_t environment;
    if (!environment_for(call, "cmake", &environment)) {
        aember_strings_free(&environment);
        return AEMBER_FAILED;
    }
    aember_launch_t launch = {
        .executable = cmake,
        .arguments = (const char *const[]){"-DCMAKE_EXPORT_COMPILE_COMMANDS=ON", call->project_root, NULL},
        .directory = folder,
        .environment = aember_strings_list(&environment),
    };
    int exit_status = 0;
    aember_status_t status = aember_stream(call, &launch, output, &exit_status);
    aember_strings_free(&environment);
    if (status != AEMBER_OK) {
        return status;
    }
    return exit_status == 0 ? AEMBER_OK : AEMBER_FAILED;
}

/// @brief Configures the project with CMAKE_EXPORT_COMPILE_COMMANDS and
/// copies the compile_commands.json cmake writes into .aember.
/// @details
/// The build folder is made when missing. A cache left by the project at
/// another path is cleared and the configuration run again.
/// @param call {"system", "tools"}
/// @return AEMBER_OK
static aember_status_t cmake_compilation_database(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *directory = aember_json_get_string(aember_json_get(aember_json_get(input, "system"), "state"), "buildDirectory");
    char *folder = aember_project_path(call, directory != NULL ? directory : "build");
    char *cmake = NULL;
    aember_buffer_t output;
    aember_buffer_init(&output);
    aember_status_t status = AEMBER_OK;
    if (folder == NULL) {
        status = aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
        goto done;
    }
    if (!aember_exists(call, folder)) {
        if (call->host->make_directory(call, folder) != AEMBER_OK) {
            status = reply_failed(call, "Failed to create build directory at %s", folder);
            goto done;
        }
        char *line = aember_format("Created build directory: %s", directory != NULL ? directory : "build");
        if (line != NULL) {
            call->host->output(call, line);
        }
        free(line);
    }
    cmake = aember_find_tool(call, input, "cmake");
    if (cmake == NULL) {
        status = reply_tool_not_found(call, "cmake");
        goto done;
    }
    aember_status_t ran = run_cmake(call, cmake, folder, &output);
    if (ran == AEMBER_FAILED && output.data != NULL && strstr(output.data, "CMakeCache.txt directory") != NULL && strstr(output.data, "is different than the directory") != NULL) {
        call->host->output(call, "Detected stale CMake cache, cleaning build directory…");
        static const char *const stale[] = {"CMakeCache.txt", "CMakeFiles", NULL};
        for (size_t i = 0; stale[i] != NULL; i++) {
            char *path = aember_path_join(folder, stale[i]);
            if (path != NULL && aember_exists(call, path)) {
                call->host->remove(call, path);
            }
            free(path);
        }
        aember_buffer_free(&output);
        ran = run_cmake(call, cmake, folder, &output);
    }
    if (ran != AEMBER_OK) {
        char *text = aember_buffer_take(&output);
        if (text != NULL && text[0] != '\0' && text[strlen(text) - 1] == '\n') {
            text[strlen(text) - 1] = '\0';
        }
        status = reply_failed(call, "CMake configuration failed: %s", ran == AEMBER_FAILED ? (text != NULL ? text : "") : (ran == AEMBER_CANCELED ? "Canceled" : "cmake couldn't be run"));
        free(text);
        goto done;
    }
    char *generated = aember_path_join(folder, "compile_commands.json");
    size_t length = 0;
    char *data = generated != NULL ? aember_read_file(call, generated, &length) : NULL;
    if (data == NULL) {
        status = reply_failed(call, "compile_commands.json not found at %s", generated != NULL ? generated : folder);
    } else {
        status = aember_reply_compilation_database(call, data, length);
        if (status == AEMBER_OK) {
            call->host->output(call, "Copied compilation database to .aember directory");
        }
    }
    free(data);
    free(generated);
done:
    aember_buffer_free(&output);
    free(cmake);
    free(folder);
    aember_json_free(input);
    return status;
}

static const aember_build_system_t cmake_system = {
    .id = "cmake",
    .priority = 300,
    .detect = cmake_detect,
    .command = cmake_command,
    .compilation_database = cmake_compilation_database,
};

// MARK: - Ninja

/// @brief A build.ninja or rules.ninja in the root, build/ or out/.
/// @param call {}
/// @return AEMBER_OK
static aember_status_t ninja_detect(aember_call_t *call) {
    static const char *const folders[] = {NULL, "build", "out"};
    for (size_t i = 0; i < sizeof folders / sizeof folders[0]; i++) {
        char *build = aember_path_join(folders[i], "build.ninja");
        char *rules = aember_path_join(folders[i], "rules.ninja");
        bool found = build != NULL && rules != NULL && (exists_in(call, NULL, build) || exists_in(call, NULL, rules));
        aember_status_t status = AEMBER_OK;
        if (found) {
            status = reply_system(call, "ninja", "Ninja", (const char *const[]){build, rules, NULL}, folders[i]);
        }
        free(build);
        free(rules);
        if (found) {
            return status;
        }
    }
    return aember_reply_null(call);
}

/// @brief Builds with ninja -C; tests with ctest when CMake made the
/// folder, else with ninja's test target.
/// @param call {"system", "action", "config", "filter", "outputDirectory",
/// "tools"}
/// @return AEMBER_OK
static aember_status_t ninja_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *directory = build_directory(input, ".");
    const char *action = aember_json_get_string(input, "action");
    aember_status_t status;
    if (action != NULL && strcmp(action, "build") == 0) {
        status = reply_single(call, "ninja", "ninja", (const char *const[]){"-C", directory, NULL});
    } else if (exists_in(call, directory, "CTestTestfile.cmake")) {
        status = reply_ctest(call, input, directory, "ninja");
    } else {
        status = reply_single(call, "ninja", "ninja", (const char *const[]){"-C", directory, "test", NULL});
    }
    aember_json_free(input);
    return status;
}

/// @brief Sends text to the host's output() a line at a time.
static void output_lines(aember_call_t *call, const char *text, size_t length) {
    char *copy = aember_copy(text, length);
    if (copy == NULL) {
        return;
    }
    char *line = copy;
    while (*line != '\0') {
        char *end = line;
        while (*end != '\0' && *end != '\n' && *end != '\r') {
            end++;
        }
        char next = *end;
        *end = '\0';
        if (end > line) {
            call->host->output(call, line);
        }
        line = next != '\0' ? end + 1 : end;
    }
    free(copy);
}

/// @brief Writes what `ninja -C folder -t compdb` prints into .aember.
/// @param call {"system", "tools"}
/// @return AEMBER_OK
static aember_status_t ninja_compilation_database(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *directory = aember_json_get_string(aember_json_get(aember_json_get(input, "system"), "state"), "buildDirectory");
    char *folder = directory != NULL ? aember_project_path(call, directory) : aember_copy(call->project_root, strlen(call->project_root));
    char *ninja = NULL;
    aember_strings_t environment;
    aember_strings_init(&environment);
    aember_run_result_t result = {0};
    aember_status_t status;
    if (folder == NULL) {
        status = aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
        goto done;
    }
    if (!aember_exists(call, folder)) {
        status = reply_failed(call, "Ninja build directory not found at %s", folder);
        goto done;
    }
    call->host->output(call, "Running ninja to generate compilation database…");
    ninja = aember_find_tool(call, input, "ninja");
    if (ninja == NULL) {
        status = reply_tool_not_found(call, "ninja");
        goto done;
    }
    if (!environment_for(call, "ninja", &environment)) {
        status = aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
        goto done;
    }
    aember_launch_t launch = {
        .executable = ninja,
        .arguments = (const char *const[]){"-C", folder, "-t", "compdb", NULL},
        .environment = aember_strings_list(&environment),
        .error_output = AEMBER_ERROR_SEPARATE,
    };
    aember_status_t ran = call->host->run(call, &launch, 0, &result);
    if (ran != AEMBER_OK) {
        status = reply_failed(call, "Ninja compdb command failed: %s", ran == AEMBER_CANCELED ? "Canceled" : "Unknown error");
        goto done;
    }
    if (result.error_output != NULL && result.error_output_length > 0) {
        output_lines(call, result.error_output, result.error_output_length);
    }
    if (result.status != 0) {
        char *errors = result.error_output != NULL ? aember_copy(result.error_output, result.error_output_length) : NULL;
        status = reply_failed(call, "Ninja compdb command failed: %s", errors != NULL && errors[0] != '\0' ? errors : "Unknown error");
        free(errors);
        goto done;
    }
    if (result.output == NULL || result.output_length == 0) {
        status = aember_reply_error(call, AEMBER_FAILED, "failed", "No compilation commands found in build output");
        goto done;
    }
    status = aember_reply_compilation_database(call, result.output, result.output_length);
    if (status == AEMBER_OK) {
        call->host->output(call, "Generated compilation database");
    }
done:
    call->host->release(result.output);
    call->host->release(result.error_output);
    aember_strings_free(&environment);
    free(ninja);
    free(folder);
    aember_json_free(input);
    return status;
}

static const aember_build_system_t ninja_system = {
    .id = "ninja",
    .priority = 400,
    .detect = ninja_detect,
    .command = ninja_command,
    .compilation_database = ninja_compilation_database,
};

// MARK: - Make

static const char *const makefiles[] = {"Makefile", "makefile", "GNUmakefile", NULL};

/// @brief A Makefile, makefile or GNUmakefile in the root.
/// @param call {}
/// @return AEMBER_OK
static aember_status_t make_detect(aember_call_t *call) {
    for (size_t i = 0; makefiles[i] != NULL; i++) {
        if (exists_in(call, NULL, makefiles[i])) {
            return reply_system(call, "make", "Make", makefiles, NULL);
        }
    }
    return aember_reply_null(call);
}

/// @brief Builds with make and tests with make test, which takes no
/// filter.
/// @param call {"system", "action", "config", "filter", "outputDirectory",
/// "tools"}
/// @return AEMBER_OK, or AEMBER_FAILED with badFilter
static aember_status_t make_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *action = aember_json_get_string(input, "action");
    bool filtered = aember_json_get_string(input, "filter") != NULL;
    bool build = action != NULL && strcmp(action, "build") == 0;
    aember_json_free(input);
    if (filtered) {
        return aember_reply_error(call, AEMBER_FAILED, "badFilter", pack_text_make_test_takes_no_filter_add.english);
    }
    return reply_single(call, "make", "make", build ? (const char *const[]){NULL} : (const char *const[]){"test", NULL});
}

/// @brief What the resolver asks of a database's files: known to make,
/// or stat-ed as existing.
typedef struct known_files {
    aember_strings_t known;
    aember_strings_t existing;
} known_files_t;

static bool known_file_exists(const char *path, void *context) {
    const known_files_t *files = context;
    return aember_strings_contains(&files->known, path) || aember_strings_contains(&files->existing, path);
}

/// @brief Adds one database's compile commands to the JSON array.
/// @return The number added, or -1 out of memory
static long add_database_commands(aember_call_t *call, const make_database_t *database, aember_json_writer_t *writer) {
    const char *curdir = make_variable(database, "CURDIR");
    const char *directory = curdir != NULL ? curdir : call->project_root;
    known_files_t files;
    aember_strings_init(&files.known);
    aember_strings_init(&files.existing);
    aember_strings_t candidates;
    aember_strings_init(&candidates);
    make_rules_t resolved = {0};
    long added = 0;
    for (size_t i = 0; i < database->rules.count; i++) {
        aember_strings_add(&files.known, database->rules.items[i].target);
    }
    for (size_t i = 0; i < database->targets_without_commands.count; i++) {
        aember_strings_add(&files.known, database->targets_without_commands.items[i].target);
    }
    for (size_t i = 0; i < database->targets_without_commands.count; i++) {
        aember_strings_t found;
        aember_strings_init(&found);
        make_prerequisite_candidates(database, &database->targets_without_commands.items[i], &found);
        for (size_t j = 0; j < found.count; j++) {
            if (!aember_strings_contains(&files.known, found.items[j]) && !aember_strings_contains(&candidates, found.items[j])) {
                aember_strings_add(&candidates, found.items[j]);
            }
        }
        if (found.failed) {
            candidates.failed = true;
        }
        aember_strings_free(&found);
    }
    for (size_t i = 0; i < candidates.count; i++) {
        char *path = aember_path_join(directory, candidates.items[i]);
        if (path != NULL && aember_exists(call, path)) {
            aember_strings_add(&files.existing, candidates.items[i]);
        }
        free(path);
    }
    if (files.known.failed || files.existing.failed || candidates.failed) {
        added = -1;
        goto done;
    }
    for (size_t i = 0; i < database->targets_without_commands.count; i++) {
        make_rule_t rule;
        if (make_resolve(database, &database->targets_without_commands.items[i], known_file_exists, &files, &rule)) {
            make_rule_t *items = realloc(resolved.items, (resolved.count + 1) * sizeof(make_rule_t));
            if (items == NULL) {
                make_rule_free(&rule);
                added = -1;
                goto done;
            }
            resolved.items = items;
            resolved.items[resolved.count++] = rule;
        }
    }
    char *line = aember_format("Found %zu variables and %zu rules", database->names.count, database->rules.count + resolved.count);
    if (line != NULL) {
        call->host->output(call, line);
    }
    free(line);
    for (size_t pass = 0; pass < 2; pass++) {
        const make_rules_t *rules = pass == 0 ? &database->rules : &resolved;
        for (size_t i = 0; i < rules->count; i++) {
            const make_rule_t *rule = &rules->items[i];
            for (size_t j = 0; j < rule->commands.count; j++) {
                char *command = make_expand(database, rule->commands.items[j], rule->target, &rule->dependencies);
                if (command == NULL) {
                    added = -1;
                    goto done;
                }
                char *file = NULL;
                char *output = NULL;
                if (make_is_compilation_command(command) && make_compile_command(command, &file, &output)) {
                    aember_json_begin_object(writer);
                    aember_json_field_string(writer, "directory", directory);
                    aember_json_field_string(writer, "command", command);
                    aember_json_field_string(writer, "file", file);
                    if (output != NULL) {
                        aember_json_field_string(writer, "output", output);
                    }
                    aember_json_end_object(writer);
                    added++;
                }
                free(file);
                free(output);
                free(command);
            }
        }
    }
done:
    for (size_t i = 0; i < resolved.count; i++) {
        make_rule_free(&resolved.items[i]);
    }
    free(resolved.items);
    aember_strings_free(&candidates);
    aember_strings_free(&files.known);
    aember_strings_free(&files.existing);
    return added;
}

/// @brief Reads make's database (`make -e -p -n`, in the C locale) and
/// writes the compile commands its rules run into .aember.
/// @details
/// Targets make printed without commands get them from the database's
/// pattern rules, whose prerequisites are stat-ed in the directory make
/// ran in.
/// @param call {"system", "tools"}
/// @return AEMBER_OK
static aember_status_t make_compilation_database(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    char *make = NULL;
    aember_strings_t environment;
    aember_strings_init(&environment);
    aember_run_result_t result = {0};
    make_databases_t databases = {0};
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_status_t status;
    call->host->output(call, "Parsing Makefile database…");
    make = aember_find_tool(call, input, "make");
    if (make == NULL) {
        status = reply_tool_not_found(call, "make");
        goto done;
    }
    if (!environment_for(call, "make", &environment) || !aember_environment_set(&environment, "LC_ALL", "C")) {
        status = aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
        goto done;
    }
    aember_launch_t launch = {
        .executable = make,
        .arguments = (const char *const[]){"-e", "-p", "-n", NULL},
        .environment = aember_strings_list(&environment),
        .error_output = AEMBER_ERROR_DISCARDED,
    };
    aember_status_t ran = call->host->run(call, &launch, 0, &result);
    if (ran == AEMBER_NOT_FOUND) {
        status = reply_tool_not_found(call, "make");
        goto done;
    }
    if (ran != AEMBER_OK) {
        status = aember_reply_error(call, ran == AEMBER_CANCELED ? AEMBER_CANCELED : AEMBER_FAILED, "failed", "Invalid output from make command");
        goto done;
    }
    if (result.status != 0 && result.status != 2 && result.output_length == 0) {
        char *message = aember_format("Failed to execute 'make -n' (exit status: %d)", result.status);
        status = aember_reply_error(call, AEMBER_FAILED, "failed", message != NULL ? message : "make failed");
        free(message);
        goto done;
    }
    if (!make_parse_databases(result.output != NULL ? result.output : "", &databases)) {
        status = aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
        goto done;
    }
    aember_json_begin_array(&writer);
    long total = 0;
    for (size_t i = 0; i < databases.count; i++) {
        long added = add_database_commands(call, &databases.items[i], &writer);
        if (added < 0) {
            status = aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
            goto done;
        }
        total += added;
    }
    aember_json_end_array(&writer);
    if (total == 0) {
        status = aember_reply_error(call, AEMBER_FAILED, "failed", "No compilation commands found in build output");
        goto done;
    }
    char *line = aember_format("Extracted %ld compilation commands", total);
    if (line != NULL) {
        call->host->output(call, line);
    }
    free(line);
    size_t length = 0;
    const char *json = aember_json_writer_text(&writer, &length);
    status = json != NULL ? aember_reply_compilation_database(call, json, length) : aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    if (status == AEMBER_OK) {
        call->host->output(call, "Generated compilation database");
    }
done:
    aember_json_writer_free(&writer);
    make_databases_free(&databases);
    call->host->release(result.output);
    call->host->release(result.error_output);
    aember_strings_free(&environment);
    free(make);
    aember_json_free(input);
    return status;
}

static const aember_build_system_t make_system = {
    .id = "make",
    .priority = 600,
    .detect = make_detect,
    .command = make_command,
    .compilation_database = make_compilation_database,
};

// MARK: - The Pack

static const aember_language_t *const languages[] = {&c_language, &cpp_language, NULL};
static const aember_language_server_t *const language_servers[] = {&clangd, NULL};
static const aember_build_system_t *const build_systems[] = {&cmake_system, &ninja_system, &make_system, NULL};
static const aember_tool_t *const tools[] = {&clangd_tool, NULL};

static const aember_pack_t pack = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR,
    .id = "c-family",
    .name = {"C Family", NULL},
    .version = "2.0.0",
    .summary = {"C, C++ and Objective-C files, clangd, and CMake, Ninja and Make builds", pack_text_c_c_and_objective_c_files_translations},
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
