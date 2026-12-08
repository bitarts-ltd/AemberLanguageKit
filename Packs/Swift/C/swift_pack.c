/**
    @file swift_pack.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief The Swift pack: Swift files, sourcekit-lsp, Swift packages and
    Xcode projects.
    @details
    The port of ../Sources/SwiftPack.swift and what it declares:
    - A language: Swift (.swift, swift scripts), with tree-sitter-swift
      compiled in (../Grammar/src) and the highlights query in
      ../Queries, and code graph rules that read calls by their argument
      labels (swift_call_shape.c).
    - A language server: sourcekit-lsp, found where Xcode or the Command
      Line Tools put it (/usr/bin, `xcrun --find`, Xcode's default
      toolchain), else as the sourcekit-lsp tool. A Swift package needs
      nothing more; another project without xcode-build-server's
      buildServer.json is told to read the compilation database in
      .aember. It restarts when xcode-build-server is configured.
    - Build systems: Swift packages (100) and Xcode projects and
      workspaces (500, on macOS hosts), each configuring
      xcode-build-server when it is installed; an Xcode project without
      it gets a compilation database from xcodebuild's log (xcode.c).
    - An output parser for `swift test` (swift_test_output.c) and a
      report reader for xcodebuild's result bundles (xcresult.c).
    - A package manager: SwiftPM (swiftpm_backend.c), searching the
      Swift Package Index and the registries SwiftPM is set up with
      (swift_package_search.c), checking for updates with git tags and
      registry releases, and removing dependencies from Package.swift
      itself (swiftpm_manifest_editor.c, which parses with the
      tree-sitter runtime compiled into the pack, ../Grammar/runtime).
    Everything of the project's goes through the host. The Swift Package
    Index's list and collections are cached in the host user's data
    folder, a day at a time.
*/

#define _POSIX_C_SOURCE 200809L

#include "aember_json.h"
#include "aember_util.h"
#include "pack_data.h"
#include "swift_call_shape.h"
#include "swift_common.h"
#include "swift_package_search.h"
#include "swift_test_output.h"
#include "swiftpm_backend.h"
#include "xcode.h"
#include "xcresult.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

const void *tree_sitter_swift(void);

// MARK: - Host Helpers

/// @brief Replies that memory ran out.
static aember_status_t out_of_memory(aember_call_t *call) {
    return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
}

/// @brief Whether a path is an executable file, not a folder.
static bool is_executable_file(aember_call_t *call, const char *path) {
    aember_file_info_t info;
    if (path == NULL || call->host->stat(call, path, &info) != AEMBER_OK) {
        return false;
    }
    return info.resolved_kind != AEMBER_FILE_DIRECTORY && !info.dangling && info.executable;
}

/// @brief A path in a folder: folder/name.
static char *in_folder(const char *folder, const char *name) {
    return aember_path_join(folder, name);
}

/// @brief The host's environment.
/// @return The parsed {name: value}, or NULL
static aember_json_t *host_environment(aember_call_t *call) {
    char *json = NULL;
    if (call->host->environment(call, &json) != AEMBER_OK || json == NULL) {
        return NULL;
    }
    aember_json_t *environment = aember_json_parse(json, strlen(json));
    call->host->release(json);
    return environment;
}

/// @brief The home of the user the host runs as.
/// @return HOME, the caller's, or NULL when the host has none
static char *host_home(aember_call_t *call) {
    aember_json_t *environment = host_environment(call);
    const char *home = aember_json_get_string(environment, "HOME");
    char *copy = home != NULL && home[0] != '\0' ? aember_copy(home, strlen(home)) : NULL;
    aember_json_free(environment);
    return copy;
}

/// @brief What a run printed, the pack's copies.
typedef struct ran {
    int status;
    char *output;
    size_t output_length;
    char *error_output;
    size_t error_output_length;
} ran_t;

/// @brief Frees what a run printed.
static void ran_free(ran_t *ran) {
    free(ran->output);
    free(ran->error_output);
    memset(ran, 0, sizeof(*ran));
}

/// @brief Runs a process to its end.
/// @param call The call
/// @param launch What to start
/// @param timeout_ms Its time limit, 0 for none
/// @param ran Set to its status and what it printed
/// @return The host's status: AEMBER_OK whatever its exit status
static aember_status_t run_process(aember_call_t *call, const aember_launch_t *launch, uint32_t timeout_ms, ran_t *ran) {
    memset(ran, 0, sizeof(*ran));
    aember_run_result_t result;
    memset(&result, 0, sizeof(result));
    aember_status_t status = call->host->run(call, launch, timeout_ms, &result);
    ran->status = result.status;
    ran->output = aember_copy(result.output != NULL ? result.output : "", result.output != NULL ? result.output_length : 0);
    ran->output_length = result.output != NULL ? result.output_length : 0;
    ran->error_output = aember_copy(result.error_output != NULL ? result.error_output : "", result.error_output != NULL ? result.error_output_length : 0);
    ran->error_output_length = result.error_output != NULL ? result.error_output_length : 0;
    call->host->release(result.output);
    call->host->release(result.error_output);
    if (ran->output == NULL || ran->error_output == NULL) {
        ran_free(ran);
        return AEMBER_FAILED;
    }
    if (status == AEMBER_OK && result.timed_out) {
        return AEMBER_TIMED_OUT;
    }
    return status;
}

/// @brief The names in a folder.
/// @param names Gets them; none when it can't be listed
static void folder_names(aember_call_t *call, const char *folder, aember_strings_t *names) {
    char *json = NULL;
    if (call->host->list(call, folder, &json) != AEMBER_OK || json == NULL) {
        return;
    }
    aember_json_t *list = aember_json_parse(json, strlen(json));
    call->host->release(json);
    for (size_t index = 0; index < aember_json_count(list); index++) {
        const char *name = aember_json_get_string(aember_json_at(list, index), "name");
        if (name != NULL) {
            aember_strings_add(names, name);
        }
    }
    aember_json_free(list);
}

/// @brief Reads a file through the host.
/// @return Its bytes, the caller's, or NULL when it can't be read
static char *read_host_file(aember_call_t *call, const char *path, size_t *length) {
    char *data = NULL;
    size_t size = 0;
    if (call->host->read(call, path, &data, &size) != AEMBER_OK || data == NULL) {
        return NULL;
    }
    char *copy = aember_copy(data, size);
    call->host->release(data);
    if (length != NULL) {
        *length = size;
    }
    return copy;
}

/// @brief Writes a string field, or null for NULL.
static void field_or_null(aember_json_writer_t *writer, const char *key, const char *value) {
    aember_json_key(writer, key);
    if (value != NULL) {
        aember_json_string_value(writer, value);
    } else {
        aember_json_null_value(writer);
    }
}

// MARK: - Language

static const char *const extensions[] = {"swift", NULL};
static const char *const shebangs[] = {"swift", NULL};

static const aember_symbol_rule_t symbols[] = {
    {"class_declaration", AEMBER_SYMBOL_CLASS},
    {"enum_entry", AEMBER_SYMBOL_ENUM_CASE},
    {"function_declaration", AEMBER_SYMBOL_FUNCTION},
    {"init_declaration", AEMBER_SYMBOL_INITIALIZER},
    {"macro_declaration", AEMBER_SYMBOL_MACRO},
    {"macro_definition", AEMBER_SYMBOL_MACRO},
    {"property_declaration", AEMBER_SYMBOL_PROPERTY},
    {"protocol_declaration", AEMBER_SYMBOL_PROTOCOL},
    {"protocol_function_declaration", AEMBER_SYMBOL_METHOD},
    {"protocol_property_declaration", AEMBER_SYMBOL_PROPERTY},
    {"typealias_declaration", AEMBER_SYMBOL_TYPE_ALIAS},
    {NULL, AEMBER_SYMBOL_OTHER},
};

static const aember_kind_keyword_t kind_keywords[] = {
    {"class_declaration", "class", AEMBER_SYMBOL_CLASS},
    {"class_declaration", "actor", AEMBER_SYMBOL_CLASS},
    {"class_declaration", "struct", AEMBER_SYMBOL_STRUCT},
    {"class_declaration", "enum", AEMBER_SYMBOL_ENUM},
    {"class_declaration", "extension", AEMBER_SYMBOL_EXTENSION},
    {NULL, NULL, AEMBER_SYMBOL_OTHER},
};

static const aember_pair_t name_child_types[] = {
    {"init_declaration", "init"},
    {NULL, NULL},
};

static const char *const imports[] = {"import_declaration", NULL};
static const char *const anonymous_functions[] = {"lambda_literal", NULL};
static const char *const file_scoped_modifiers[] = {"fileprivate", "private", NULL};
static const char *const call_node_types[] = {"call_expression", NULL};

static const aember_code_graph_t code_graph = {
    .symbols = symbols,
    .kind_keywords = kind_keywords,
    .name_child_types = name_child_types,
    .imports = imports,
    .anonymous_functions = anonymous_functions,
    .file_scoped_modifiers = file_scoped_modifiers,
    .call_node_types = call_node_types,
    .call_shape = swift_call_shape,
    .accepts = swift_call_accepts,
};

static const aember_language_t swift = {
    .id = "swift",
    .display_name = {"Swift", NULL},
    .extensions = extensions,
    .shebang_interpreters = shebangs,
    .lsp_language_id = "swift",
    .line_comment = "//",
    .block_comment_start = "/*",
    .block_comment_end = "*/",
    .doc_comment = "///",
    .grammar = tree_sitter_swift,
    .grammar_abi = 15,
    .queries = {.highlights = pack_query_highlights},
    .code_graph = &code_graph,
};

// MARK: - sourcekit-lsp

/// Where the active toolchain's sourcekit-lsp is
static const char usr_bin_sourcekit_lsp[] = "/usr/bin/sourcekit-lsp";

/// Where Xcode's default toolchain keeps sourcekit-lsp
static const char xcode_sourcekit_lsp[] = "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/bin/sourcekit-lsp";

/// @brief Replies with a path as a string.
static aember_status_t reply_path(aember_call_t *call, const char *path) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_string_value(&writer, path);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Finds sourcekit-lsp: /usr/bin's (the active toolchain's), else
/// the one `xcrun --find` names, else Xcode's default toolchain's.
/// @param call {}
/// @return AEMBER_OK with the path, or null when none is installed
static aember_status_t sourcekit_locate(aember_call_t *call) {
    if (is_executable_file(call, usr_bin_sourcekit_lsp)) {
        return reply_path(call, usr_bin_sourcekit_lsp);
    }
    static const char *const arguments[] = {"--find", "sourcekit-lsp", NULL};
    aember_launch_t launch = {.executable = "/usr/bin/xcrun", .arguments = arguments, .error_output = AEMBER_ERROR_DISCARDED};
    ran_t ran = {0};
    if (run_process(call, &launch, 0, &ran) == AEMBER_OK && ran.status == 0) {
        char *path = sw_trim(ran.output, ran.output_length, true);
        bool found = path != NULL && path[0] != '\0' && is_executable_file(call, path);
        aember_status_t status = found ? reply_path(call, path) : AEMBER_OK;
        free(path);
        ran_free(&ran);
        if (found) {
            return status;
        }
    } else {
        ran_free(&ran);
    }
    if (is_executable_file(call, xcode_sourcekit_lsp)) {
        return reply_path(call, xcode_sourcekit_lsp);
    }
    return aember_reply_null(call);
}

/// @brief sourcekit-lsp's arguments for a project: a Swift package, or a
/// project xcode-build-server is configured for (buildServer.json),
/// needs none; another reads the compilation database in .aember.
/// @param call {"arguments": [string]}
/// @return AEMBER_OK with the arguments
static aember_status_t sourcekit_project_arguments(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    char *package = aember_project_path(call, "Package.swift");
    char *server = aember_project_path(call, "buildServer.json");
    if (package == NULL || server == NULL) {
        free(package);
        free(server);
        aember_json_free(input);
        return out_of_memory(call);
    }
    bool marked = aember_exists(call, package) || aember_exists(call, server);
    free(package);
    free(server);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    const aember_json_t *arguments = aember_json_get(input, "arguments");
    for (size_t index = 0; index < aember_json_count(arguments); index++) {
        const char *argument = aember_json_string(aember_json_at(arguments, index));
        if (argument != NULL) {
            aember_json_string_value(&writer, argument);
        }
    }
    if (!marked) {
        aember_json_string_value(&writer, "--compilation-db-search-path=.aember");
    }
    aember_json_end_array(&writer);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const char *const server_languages[] = {"swift", NULL};

static const aember_language_server_t sourcekit_lsp = {
    .name = "sourcekit-lsp",
    .executable = "sourcekit-lsp",
    .languages = server_languages,
    .install_guidance = {"sourcekit-lsp is included with Xcode.\n\nInstall Xcode from the App Store, or install Command Line Tools:\n\n  xcode-select --install", pack_text_sourcekit_lsp_is_included_with_xcode_translations},
    .restart_triggers = AEMBER_RESTART_BUILD_SERVER,
    .locate = sourcekit_locate,
    .project_arguments = sourcekit_project_arguments,
    .tool = "sourcekit-lsp",
};

// MARK: - Tools

static const aember_tool_guidance_t sourcekit_apt = {"apt", "sudo apt install swiftlang"};
static const aember_tool_guidance_t sourcekit_dnf = {"dnf", "sudo dnf install swift-lang"};
static const aember_tool_guidance_t sourcekit_any = {"any", "Install Xcode or its Command Line Tools (xcode-select --install) on a Mac, or a Swift toolchain from swift.org (with swiftly) on Linux."};

static const aember_tool_t sourcekit_tool = {
    .id = "sourcekit-lsp",
    .display_name = {"sourcekit-lsp", NULL},
    .kind = AEMBER_TOOL_TOOLCHAIN,
    .executable = "sourcekit-lsp",
    .guidance = (const aember_tool_guidance_t *const[]){&sourcekit_apt, &sourcekit_dnf, &sourcekit_any, NULL},
};

// MARK: - Xcode Projects

/// The folders xcode-build-server is looked for in after the PATH
static const char *const build_server_folders[] = {"/opt/homebrew/bin", "/usr/local/bin", NULL};

/// @brief A tool the input's "tools" names, as tests give them.
static const char *input_tool(const aember_json_t *input, const char *name) {
    return aember_json_get_string(aember_json_get(input, "tools"), name);
}

/// @brief Finds xcode-build-server: the input's, when it gives one, else
/// on the host's PATH or in Homebrew's folders.
/// @return Its path, the caller's, or NULL when it isn't installed
static char *find_build_server(aember_call_t *call, const aember_json_t *input) {
    const char *given = input_tool(input, "xcode-build-server");
    if (given != NULL) {
        return is_executable_file(call, given) ? aember_copy(given, strlen(given)) : NULL;
    }
    char *path = NULL;
    if (call->host->find_executable(call, "xcode-build-server", build_server_folders, &path) != AEMBER_OK || path == NULL) {
        return NULL;
    }
    char *copy = aember_copy(path, strlen(path));
    call->host->release(path);
    return copy;
}

/// @brief xcodebuild: the input's, else the system's.
static const char *xcodebuild_path(const aember_json_t *input) {
    const char *given = input_tool(input, "xcodebuild");
    return given != NULL ? given : "/usr/bin/xcodebuild";
}

/// @brief The project root's workspace and project bundles, as Xcode's
/// detection picks them.
static void xcode_bundles(aember_call_t *call, char **workspace, char **project) {
    aember_strings_t names;
    aember_strings_init(&names);
    folder_names(call, call->project_root, &names);
    char *folder = sw_last_component(call->project_root);
    *workspace = folder != NULL ? xcode_preferred_bundle(aember_strings_list(&names), names.count, "xcworkspace", folder) : NULL;
    *project = folder != NULL ? xcode_preferred_bundle(aember_strings_list(&names), names.count, "xcodeproj", folder) : NULL;
    free(folder);
    aember_strings_free(&names);
}

/// @brief Whether the host is a Mac, where Xcode is.
static bool host_is_mac(aember_call_t *call) {
    return call->host->platform != NULL && aember_has_prefix(call->host->platform, "macos");
}

/// @brief Lists a project's schemes with `xcodebuild -list -json`, run
/// in the root with its xcode environment.
/// @param schemes Gets them; none when listing fails
static void list_schemes(aember_call_t *call, const char *xcodebuild, const char *workspace, const char *project, aember_strings_t *schemes) {
    const char *arguments[] = {"-list", "-json", NULL, NULL, NULL};
    if (workspace != NULL) {
        arguments[2] = "-workspace";
        arguments[3] = workspace;
    } else if (project != NULL) {
        arguments[2] = "-project";
        arguments[3] = project;
    }
    aember_strings_t environment;
    aember_strings_init(&environment);
    aember_build_environment(call, "xcode", &environment);
    aember_launch_t launch = {.executable = xcodebuild, .arguments = arguments, .directory = call->project_root, .environment = aember_strings_list(&environment)};
    ran_t ran = {0};
    if (run_process(call, &launch, 0, &ran) == AEMBER_OK) {
        xcode_schemes_from_list(ran.output, ran.output_length, schemes);
    }
    ran_free(&ran);
    aember_strings_free(&environment);
}

/// @brief The scheme a project lists for its container: the one named
/// like it, else the first.
/// @return The scheme, the caller's, or NULL for none
static char *lookup_scheme(aember_call_t *call, const char *xcodebuild, const char *workspace, const char *project) {
    aember_strings_t schemes;
    aember_strings_init(&schemes);
    list_schemes(call, xcodebuild, workspace, project, &schemes);
    const char *bundle = workspace != NULL ? workspace : project;
    char *container = bundle != NULL ? sw_delete_extension(bundle) : NULL;
    const char *scheme = xcode_preferred_scheme(&schemes, container);
    char *copy = scheme != NULL ? aember_copy(scheme, strlen(scheme)) : NULL;
    free(container);
    aember_strings_free(&schemes);
    return copy;
}

/// @brief The workspace or project to build: the one given, else the
/// root's.
/// @return false when there is none
static bool determine_container(aember_call_t *call, const char *workspace, const char *project, char **use_workspace, char **use_project) {
    *use_workspace = NULL;
    *use_project = NULL;
    if (workspace != NULL) {
        *use_workspace = aember_copy(workspace, strlen(workspace));
        return *use_workspace != NULL;
    }
    if (project != NULL) {
        *use_project = aember_copy(project, strlen(project));
        return *use_project != NULL;
    }
    char *found_workspace = NULL;
    char *found_project = NULL;
    xcode_bundles(call, &found_workspace, &found_project);
    if (found_workspace != NULL) {
        free(found_project);
        *use_workspace = found_workspace;
        return true;
    }
    if (found_project != NULL) {
        *use_project = found_project;
        return true;
    }
    return false;
}

/// @brief Configures xcode-build-server for the project, as
/// XcodeBuildServerManager.configure does.
/// @param call The call; progress goes to its output
/// @param server xcode-build-server's path
/// @param xcodebuild xcodebuild's path, to list schemes
/// @param workspace The workspace, or NULL
/// @param project The project, or NULL
/// @param scheme The scheme, or NULL to look it up
/// @param path Set to buildServer.json's path, the caller's
/// @param message Set to why it failed, the caller's
/// @return false when it failed
static bool configure_build_server(aember_call_t *call, const char *server, const char *xcodebuild, const char *workspace, const char *project, const char *scheme, char **path, char **message) {
    *path = NULL;
    *message = NULL;
    char *use_workspace = NULL;
    char *use_project = NULL;
    if (!determine_container(call, workspace, project, &use_workspace, &use_project)) {
        *message = aember_format("%s", "No .xcodeproj or .xcworkspace found");
        return false;
    }
    char *use_scheme = scheme != NULL ? aember_copy(scheme, strlen(scheme)) : NULL;
    if (use_scheme == NULL) {
        use_scheme = lookup_scheme(call, xcodebuild, use_workspace, use_project);
        if (use_scheme == NULL) {
            free(use_workspace);
            free(use_project);
            *message = aember_format("%s", "No build scheme available");
            return false;
        }
        char *line = aember_format("Detected scheme: %s", use_scheme);
        if (line != NULL) {
            call->host->output(call, line);
        }
        free(line);
    }
    char *line = aember_format("Configuring xcode-build-server with scheme: %s", use_scheme);
    if (line != NULL) {
        call->host->output(call, line);
    }
    free(line);
    char *bundle = in_folder(call->project_root, use_workspace != NULL ? use_workspace : use_project);
    const char *arguments[] = {"config", "-scheme", use_scheme, use_workspace != NULL ? "-workspace" : "-project", bundle, NULL};
    aember_launch_t launch = {.executable = server, .arguments = arguments, .directory = call->project_root};
    ran_t ran = {0};
    aember_status_t status = bundle != NULL ? run_process(call, &launch, 0, &ran) : AEMBER_FAILED;
    free(bundle);
    free(use_workspace);
    free(use_project);
    free(use_scheme);
    if (status != AEMBER_OK) {
        ran_free(&ran);
        *message = aember_format("xcode-build-server config failed: %s", "");
        return false;
    }
    if (ran.status != 0) {
        const char *output = ran.error_output_length > 0 ? ran.error_output : ran.output;
        *message = aember_format("xcode-build-server config failed: %s", output);
        ran_free(&ran);
        return false;
    }
    ran_free(&ran);
    char *json = aember_project_path(call, "buildServer.json");
    if (json == NULL || !aember_exists(call, json)) {
        free(json);
        *message = aember_format("xcode-build-server config failed: %s", "buildServer.json was not created");
        return false;
    }
    call->host->output(call, "xcode-build-server configured successfully. sourcekit-lsp will use Xcode's build system for indexing.");
    *path = json;
    return true;
}

/// @brief Replies with a compilation database's kind and path.
static aember_status_t reply_database(aember_call_t *call, const char *kind, const char *path) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "kind", kind);
    aember_json_field_string(&writer, "path", path);
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Writes .aember/compile_commands.json from a build's log, as
/// XcodeGenerator.generate does: it builds the project into a folder of
/// its own, emptied first so every file compiles and shows in the log.
/// @return AEMBER_OK with {"kind": "generated", "path"}, or an error
static aember_status_t generate_database(aember_call_t *call, const char *xcodebuild, const char *workspace, const char *project, const char *scheme) {
    char *use_workspace = NULL;
    char *use_project = NULL;
    if (!determine_container(call, workspace, project, &use_workspace, &use_project)) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "No .xcodeproj or .xcworkspace found");
    }
    char *use_scheme = scheme != NULL ? aember_copy(scheme, strlen(scheme)) : NULL;
    if (use_scheme == NULL) {
        use_scheme = lookup_scheme(call, xcodebuild, use_workspace, use_project);
        if (use_scheme == NULL) {
            free(use_workspace);
            free(use_project);
            return aember_reply_error(call, AEMBER_FAILED, "failed", "No build scheme available");
        }
        char *line = aember_format("Using scheme: %s", use_scheme);
        if (line != NULL) {
            call->host->output(call, line);
        }
        free(line);
    }
    call->host->output(call, "Running xcodebuild to extract compilation commands (this may take a moment if the project needs to be built)…");
    aember_json_t *environment = host_environment(call);
    char *root = xcode_default_derived_data_root(environment);
    aember_json_free(environment);
    char *derived = root != NULL ? xcode_derived_data_path(root, call->project_root) : NULL;
    free(root);
    if (derived == NULL) {
        free(use_workspace);
        free(use_project);
        free(use_scheme);
        return out_of_memory(call);
    }
    aember_status_t removed = call->host->remove(call, derived);
    if (removed != AEMBER_OK && removed != AEMBER_NOT_FOUND) {
        char *message = aember_format("Couldn’t empty the build folder %s.", derived);
        free(derived);
        free(use_workspace);
        free(use_project);
        free(use_scheme);
        aember_status_t status = aember_reply_error(call, AEMBER_FAILED, "failed", message != NULL ? message : "Out of memory.");
        free(message);
        return status;
    }
    aember_strings_t xcode_environment;
    aember_strings_init(&xcode_environment);
    aember_build_environment(call, "xcode", &xcode_environment);
    call->host->output(call, "Building to extract compilation commands…");
    const char *arguments[] = {use_workspace != NULL ? "-workspace" : "-project", use_workspace != NULL ? use_workspace : use_project, "-scheme", use_scheme, "-configuration", "Debug", "-derivedDataPath", derived, "build", NULL};
    aember_launch_t launch = {.executable = xcodebuild, .arguments = arguments, .directory = call->project_root, .environment = aember_strings_list(&xcode_environment)};
    ran_t ran = {0};
    aember_status_t ran_status = run_process(call, &launch, 0, &ran);
    aember_strings_free(&xcode_environment);
    free(derived);
    free(use_workspace);
    free(use_project);
    free(use_scheme);
    if (ran_status == AEMBER_CANCELED) {
        ran_free(&ran);
        return aember_reply_error(call, AEMBER_CANCELED, "failed", "Canceled.");
    }
    if (ran_status != AEMBER_OK || ran.status != 0) {
        char *message = aember_format("xcodebuild failed: %s", ran_status == AEMBER_OK && ran.error_output != NULL ? ran.error_output : "Unknown error");
        ran_free(&ran);
        aember_status_t status = aember_reply_error(call, AEMBER_FAILED, "failed", message != NULL ? message : "Out of memory.");
        free(message);
        return status;
    }
    aember_buffer_t log;
    aember_buffer_init(&log);
    aember_buffer_append(&log, ran.output, ran.output_length);
    aember_buffer_append(&log, ran.error_output, ran.error_output_length);
    ran_free(&ran);
    const char *text = log.data != NULL ? log.data : "";
    aember_strings_t list_paths;
    aember_strings_t list_texts;
    aember_strings_t wanted;
    aember_strings_init(&list_paths);
    aember_strings_init(&list_texts);
    aember_strings_init(&wanted);
    xcode_file_list_paths(text, &wanted);
    for (size_t index = 0; index < wanted.count; index++) {
        char *contents = read_host_file(call, wanted.items[index], NULL);
        if (contents != NULL) {
            aember_strings_add(&list_paths, wanted.items[index]);
            aember_strings_add_owned(&list_texts, contents);
        }
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    size_t count = xcode_write_compile_commands(text, call->project_root, &list_paths, &list_texts, &writer);
    aember_strings_free(&list_paths);
    aember_strings_free(&list_texts);
    aember_strings_free(&wanted);
    aember_buffer_free(&log);
    if (count == 0) {
        aember_json_writer_free(&writer);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "No compilation commands found in build output");
    }
    size_t length = 0;
    const char *json = aember_json_writer_text(&writer, &length);
    aember_status_t status = json != NULL ? aember_reply_compilation_database(call, json, length) : out_of_memory(call);
    aember_json_writer_free(&writer);
    if (status == AEMBER_OK) {
        call->host->output(call, "Generated compilation database");
    }
    return status;
}

/// @brief Detects an Xcode workspace or project in the root, on a Mac.
/// @details
/// Its state holds the bundles' names; the scheme is looked up later.
/// @param call {}
/// @return AEMBER_OK with the system, or null
static aember_status_t xcode_detect(aember_call_t *call) {
    if (!host_is_mac(call)) {
        return aember_reply_null(call);
    }
    char *workspace = NULL;
    char *project = NULL;
    xcode_bundles(call, &workspace, &project);
    if (workspace == NULL && project == NULL) {
        return aember_reply_null(call);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "id", "xcode");
    aember_json_field_string(&writer, "displayName", pack_text_xcode.english);
    aember_json_key(&writer, "buildFiles");
    aember_json_begin_array(&writer);
    if (project != NULL) {
        char *file = aember_format("%s/project.pbxproj", project);
        aember_json_string_value(&writer, file != NULL ? file : "");
        free(file);
    }
    if (workspace != NULL) {
        char *file = aember_format("%s/contents.xcworkspacedata", workspace);
        aember_json_string_value(&writer, file != NULL ? file : "");
        free(file);
    }
    aember_json_end_array(&writer);
    aember_json_key(&writer, "state");
    aember_json_begin_object(&writer);
    field_or_null(&writer, "workspace", workspace);
    field_or_null(&writer, "project", project);
    field_or_null(&writer, "scheme", NULL);
    aember_json_end_object(&writer);
    aember_json_end_object(&writer);
    free(workspace);
    free(project);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Builds or tests with xcodebuild, writing a result bundle; the
/// scheme is build.json's, else the system's, else the one named like
/// the workspace or project, else the first xcodebuild lists.
/// @param call {"system", "action", "config", "filter",
/// "outputDirectory", "tools"}
/// @return AEMBER_OK with the command, or AEMBER_FAILED with noCommand
static aember_status_t xcode_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const aember_json_t *state = aember_json_get(aember_json_get(input, "system"), "state");
    const aember_json_t *config = aember_json_get(input, "config");
    const char *workspace = aember_json_get_string(state, "workspace");
    const char *project = aember_json_get_string(state, "project");
    const char *action = aember_json_get_string(input, "action");
    const char *filter = aember_json_get_string(input, "filter");
    const char *output_directory = aember_json_get_string(input, "outputDirectory");
    if (action == NULL || (strcmp(action, "build") != 0 && strcmp(action, "test") != 0)) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "unsupported", "Xcode has no command for this action.");
    }
    char *scheme = NULL;
    const char *chosen = aember_json_get_string(config, "scheme");
    if (chosen == NULL) {
        chosen = aember_json_get_string(state, "scheme");
    }
    if (chosen != NULL) {
        scheme = aember_copy(chosen, strlen(chosen));
    } else {
        scheme = lookup_scheme(call, xcodebuild_path(input), workspace, project);
    }
    if (scheme == NULL) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "noCommand", pack_text_xcodebuild_lists_no_scheme_for_this.english);
    }
    aember_strings_t arguments;
    aember_strings_init(&arguments);
    if (workspace != NULL) {
        aember_strings_add(&arguments, "-workspace");
        aember_strings_add(&arguments, workspace);
    } else if (project != NULL) {
        aember_strings_add(&arguments, "-project");
        aember_strings_add(&arguments, project);
    }
    aember_strings_add(&arguments, "-scheme");
    aember_strings_add(&arguments, scheme);
    const char *configuration = aember_json_get_string(config, "configuration");
    if (configuration != NULL) {
        aember_strings_add(&arguments, "-configuration");
        aember_strings_add(&arguments, configuration);
    }
    const char *destination = aember_json_get_string(config, "destination");
    if (destination != NULL) {
        aember_strings_add(&arguments, "-destination");
        aember_strings_add(&arguments, destination);
    }
    char *bundle = in_folder(output_directory != NULL ? output_directory : call->project_root, "Result.xcresult");
    aember_strings_add(&arguments, action);
    aember_strings_add(&arguments, "-resultBundlePath");
    aember_strings_add(&arguments, bundle != NULL ? bundle : "");
    if (filter != NULL) {
        aember_strings_add_owned(&arguments, aember_format("-only-testing:%s", filter));
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "steps");
    aember_json_begin_array(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "executable", "xcodebuild");
    aember_json_field_strings(&writer, "arguments", aember_strings_list(&arguments));
    aember_json_end_object(&writer);
    aember_json_end_array(&writer);
    aember_json_field_string(&writer, "environment", "xcode");
    aember_json_key(&writer, "report");
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "path", bundle != NULL ? bundle : "");
    aember_json_field_string(&writer, "format", "xcresult");
    aember_json_end_object(&writer);
    aember_json_end_object(&writer);
    bool failed = bundle == NULL || arguments.failed;
    free(bundle);
    free(scheme);
    aember_strings_free(&arguments);
    aember_json_free(input);
    if (failed) {
        aember_json_writer_free(&writer);
        return out_of_memory(call);
    }
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Configures xcode-build-server when it is installed, else
/// writes compile_commands.json from xcodebuild's log.
/// @param call {"system", "tools"}
/// @return AEMBER_OK with the database, or AEMBER_FAILED with failed
static aember_status_t xcode_compilation_database(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const aember_json_t *state = aember_json_get(aember_json_get(input, "system"), "state");
    const char *workspace = aember_json_get_string(state, "workspace");
    const char *project = aember_json_get_string(state, "project");
    const char *scheme = aember_json_get_string(state, "scheme");
    const char *xcodebuild = xcodebuild_path(input);
    // xcode-build-server writes a buildServer.json that sourcekit-lsp
    // reads through the Build Server Protocol, which needs no
    // compilation database. Without it, xcodebuild's log gives one.
    char *server = find_build_server(call, input);
    if (server != NULL) {
        char *path = NULL;
        char *message = NULL;
        bool configured = configure_build_server(call, server, xcodebuild, workspace, project, scheme, &path, &message);
        free(server);
        if (configured) {
            aember_status_t status = reply_database(call, "buildServer", path);
            free(path);
            free(message);
            aember_json_free(input);
            return status;
        }
        char *line = aember_format("xcode-build-server failed: %s. Falling back to xcodebuild.", message != NULL ? message : "");
        if (line != NULL) {
            call->host->output(call, line);
        }
        free(line);
        free(message);
    }
    aember_status_t status = generate_database(call, xcodebuild, workspace, project, scheme);
    aember_json_free(input);
    return status;
}

static const aember_build_system_t xcode_build_system = {
    .id = "xcode",
    .priority = 500,
    .detect = xcode_detect,
    .command = xcode_command,
    .compilation_database = xcode_compilation_database,
};

// MARK: - Swift Packages

/// @brief Detects a Swift package: a Package.swift in the root.
/// @param call {}
/// @return AEMBER_OK with the system, or null
static aember_status_t swiftpm_detect(aember_call_t *call) {
    char *manifest = aember_project_path(call, "Package.swift");
    if (manifest == NULL) {
        return out_of_memory(call);
    }
    bool found = aember_exists(call, manifest);
    free(manifest);
    if (!found) {
        return aember_reply_null(call);
    }
    static const char *const build_files[] = {"Package.swift", NULL};
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "id", "swiftpm");
    aember_json_field_string(&writer, "displayName", pack_text_swift_package_manager.english);
    aember_json_field_strings(&writer, "buildFiles", build_files);
    aember_json_key(&writer, "state");
    aember_json_begin_object(&writer);
    aember_json_end_object(&writer);
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Builds with `swift build` and tests with `swift test [--filter
/// F]`.
/// @param call {"system", "action", "config", "filter",
/// "outputDirectory", "tools"}
/// @return AEMBER_OK with the command
static aember_status_t swiftpm_build_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *action = aember_json_get_string(input, "action");
    const char *filter = aember_json_get_string(input, "filter");
    const char *arguments[] = {"build", NULL, NULL, NULL};
    if (action != NULL && strcmp(action, "build") != 0) {
        arguments[0] = "test";
        if (filter != NULL) {
            arguments[1] = "--filter";
            arguments[2] = filter;
        }
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "steps");
    aember_json_begin_array(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "executable", "swift");
    aember_json_field_strings(&writer, "arguments", arguments);
    aember_json_end_object(&writer);
    aember_json_end_array(&writer);
    aember_json_field_string(&writer, "environment", "swiftpm");
    aember_json_key(&writer, "report");
    aember_json_null_value(&writer);
    aember_json_end_object(&writer);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief sourcekit-lsp reads Package.swift itself; when
/// xcode-build-server is installed and an Xcode project or workspace
/// sits beside the package, it is configured for its fuller index.
/// @param call {"system", "tools"}
/// @return AEMBER_OK with the database
static aember_status_t swiftpm_compilation_database(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    char *server = find_build_server(call, input);
    if (server != NULL && host_is_mac(call)) {
        char *workspace = NULL;
        char *project = NULL;
        xcode_bundles(call, &workspace, &project);
        if (workspace != NULL || project != NULL) {
            char *path = NULL;
            char *message = NULL;
            bool configured = configure_build_server(call, server, xcodebuild_path(input), workspace, project, NULL, &path, &message);
            free(message);
            if (configured) {
                aember_status_t status = reply_database(call, "buildServer", path);
                free(path);
                free(workspace);
                free(project);
                free(server);
                aember_json_free(input);
                return status;
            }
        }
        free(workspace);
        free(project);
    }
    free(server);
    aember_json_free(input);
    char *manifest = aember_project_path(call, "Package.swift");
    if (manifest == NULL) {
        return out_of_memory(call);
    }
    aember_status_t status = reply_database(call, "native", manifest);
    free(manifest);
    return status;
}

static const aember_build_system_t swiftpm_build_system = {
    .id = "swiftpm",
    .priority = 100,
    .detect = swiftpm_detect,
    .command = swiftpm_build_command,
    .compilation_database = swiftpm_compilation_database,
};

// MARK: - swift test Output

/// @brief Makes a parser for one run.
static void *tests_create(aember_call_t *call) {
    (void)call;
    swift_test_parser_t *parser = malloc(sizeof(swift_test_parser_t));
    if (parser != NULL) {
        swift_test_parser_init(parser);
    }
    return parser;
}

/// @brief Reads a line of `swift test`'s output.
/// @param call The line's text
/// @return AEMBER_OK with {"taken", "readingBlock", "records"}
static aember_status_t tests_read(aember_call_t *call, void *parser) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "records");
    aember_json_begin_array(&writer);
    bool taken = swift_test_parser_read(parser, call->input, call->input_length, &writer);
    aember_json_end_array(&writer);
    aember_json_field_bool(&writer, "taken", taken);
    aember_json_field_bool(&writer, "readingBlock", swift_test_parser_reading_block(parser));
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Ends the output.
/// @return AEMBER_OK with {"records": []}
static aember_status_t tests_finish(aember_call_t *call, void *parser) {
    swift_test_parser_finish(parser);
    static const char reply[] = "{\"records\":[]}";
    call->host->reply(call, reply, sizeof(reply) - 1);
    return AEMBER_OK;
}

/// @brief Frees a parser.
static void tests_destroy(void *parser) {
    if (parser != NULL) {
        swift_test_parser_free(parser);
        free(parser);
    }
}

static const aember_output_parser_t swift_tests_parser = {
    .id = "swift-tests",
    .create = tests_create,
    .read = tests_read,
    .finish = tests_finish,
    .destroy = tests_destroy,
};

// MARK: - Result Bundles

/// @brief Runs `xcrun xcresulttool` and parses what it prints.
/// @return The JSON, or NULL when it fails
static aember_json_t *run_xcresulttool(aember_call_t *call, const char *const *arguments) {
    aember_launch_t launch = {.executable = "/usr/bin/xcrun", .arguments = arguments};
    ran_t ran = {0};
    aember_json_t *json = NULL;
    if (run_process(call, &launch, 0, &ran) == AEMBER_OK && ran.status == 0) {
        json = aember_json_parse(ran.output, ran.output_length);
    }
    ran_free(&ran);
    return json;
}

/// @brief Reads an .xcresult bundle's diagnostics and tests.
/// @param call {"path": string}
/// @return AEMBER_OK with {"diagnostics", "tests"}
static aember_status_t xcresult_read(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *path = aember_json_get_string(input, "path");
    if (path == NULL) {
        aember_json_free(input);
        return aember_reply_null(call);
    }
    const char *build_arguments[] = {"xcresulttool", "get", "build-results", "--path", path, "--compact", NULL};
    const char *test_arguments[] = {"xcresulttool", "get", "test-results", "tests", "--path", path, "--compact", NULL};
    aember_json_t *build = run_xcresulttool(call, build_arguments);
    aember_json_t *tests = run_xcresulttool(call, test_arguments);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "diagnostics");
    if (build == NULL || !xcresult_write_diagnostics(build, &writer)) {
        aember_json_null_value(&writer);
    }
    aember_json_key(&writer, "tests");
    if (tests == NULL || !xcresult_write_tests(tests, &writer)) {
        aember_json_null_value(&writer);
    }
    aember_json_end_object(&writer);
    aember_json_free(build);
    aember_json_free(tests);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const aember_report_reader_t xcresult_reader = {
    .id = "xcresult",
    .read = xcresult_read,
};

// MARK: - SwiftPM: Tools

/// Where package managers install themselves besides the common folders
static const char *const tool_folders[] = {"~/.cargo/bin", "~/.volta/bin", "~/.bun/bin", NULL};

/// The most milliseconds one package command gets
#define TOOL_TIMEOUT_MS 120000

/// @brief Replies with an error a writer holds.
static aember_status_t reply_written_error(aember_call_t *call, aember_json_writer_t *writer, aember_status_t status) {
    return aember_json_reply(call, writer, status);
}

/// @brief Replies with an error.
static aember_status_t reply_package_error(aember_call_t *call, aember_status_t status, const char *code, const char *message, const char *key, const char *value) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    swiftpm_write_error(&writer, code, message, key, value);
    return reply_written_error(call, &writer, status);
}

/// @brief A command line as a shell shows it: the tool and its
/// arguments, joined with spaces.
static char *command_line(const char *tool, const char *const *arguments) {
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    aember_buffer_append_string(&buffer, tool);
    for (size_t index = 0; arguments[index] != NULL; index++) {
        aember_buffer_append_string(&buffer, " ");
        aember_buffer_append_string(&buffer, arguments[index]);
    }
    return aember_buffer_take(&buffer);
}

/// @brief A package tool's run that failed to happen: its error.
typedef struct tool_error {
    aember_status_t status;
    aember_json_writer_t writer;
} tool_error_t;

/// @brief Runs a package manager's tool in a folder, as
/// ProcessPackageToolRunner does: found on the host's PATH or in the
/// folders package managers install into, with its own folder first on
/// the PATH, for at most two minutes.
/// @param call The call
/// @param tool The tool ("swift", "git")
/// @param arguments Its arguments
/// @param folder Where it runs
/// @param ran Set to how it ended
/// @param error Set to toolMissing or timedOut when it couldn't run;
/// its writer is initialized either way and freed by the caller
/// @return true when it ran, whatever its status
static bool run_tool(aember_call_t *call, const char *tool, const char *const *arguments, const char *folder, ran_t *ran, tool_error_t *error) {
    aember_json_writer_init(&error->writer);
    error->status = AEMBER_FAILED;
    memset(ran, 0, sizeof(*ran));
    char *path = NULL;
    if (call->host->find_executable(call, tool, tool_folders, &path) != AEMBER_OK || path == NULL) {
        char *message = aember_format("%s not found", tool);
        swiftpm_write_error(&error->writer, "toolMissing", message != NULL ? message : "", "tool", tool);
        free(message);
        return false;
    }
    char *executable = aember_copy(path, strlen(path));
    call->host->release(path);
    char *parent = executable != NULL ? sw_parent_folder(executable) : NULL;
    const char *prefix[] = {parent, NULL};
    aember_launch_t launch = {.executable = executable, .arguments = arguments, .directory = folder, .path_prefix = parent != NULL ? prefix : NULL};
    aember_status_t status = executable != NULL ? run_process(call, &launch, TOOL_TIMEOUT_MS, ran) : AEMBER_FAILED;
    free(executable);
    free(parent);
    if (status == AEMBER_OK) {
        return true;
    }
    ran_free(ran);
    char *command = command_line(tool, arguments);
    if (status == AEMBER_TIMED_OUT) {
        char *message = aember_format("%s took too long", command != NULL ? command : tool);
        swiftpm_write_error(&error->writer, "timedOut", message != NULL ? message : "", "command", command != NULL ? command : tool);
        free(message);
        error->status = AEMBER_TIMED_OUT;
    } else if (status == AEMBER_CANCELED) {
        swiftpm_write_error(&error->writer, "canceled", "Canceled.", NULL, NULL);
        error->status = AEMBER_CANCELED;
    } else {
        char *message = aember_format("%s not found", tool);
        swiftpm_write_error(&error->writer, "toolMissing", message != NULL ? message : "", "tool", tool);
        free(message);
    }
    free(command);
    return false;
}

/// @brief Runs swift in the manifest's folder, as runTool does: its
/// output, or toolFailed when it exits with an error.
/// @return true with ran set; false with the error written
static bool run_swift(aember_call_t *call, const char *const *arguments, const char *folder, ran_t *ran, tool_error_t *error) {
    if (!run_tool(call, "swift", arguments, folder, ran, error)) {
        return false;
    }
    if (ran->status == 0) {
        return true;
    }
    char *command = command_line("swift", arguments);
    aember_json_begin_object(&error->writer);
    aember_json_field_string(&error->writer, "error", "toolFailed");
    aember_json_key(&error->writer, "message");
    aember_json_string_bytes(&error->writer, ran->error_output, ran->error_output_length);
    aember_json_field_string(&error->writer, "command", command != NULL ? command : "swift");
    aember_json_end_object(&error->writer);
    free(command);
    ran_free(ran);
    error->status = AEMBER_FAILED;
    return false;
}

/// @brief The manifest's folder from a package call's input.
/// @return The folder, the caller's, or NULL without a manifest
static char *manifest_folder(const aember_json_t *input) {
    const char *manifest = aember_json_get_string(input, "manifest");
    return manifest != NULL ? sw_parent_folder(manifest) : NULL;
}

/// @brief Loads the registries SwiftPM is set up with for a package: the
/// project's .swiftpm/configuration/registries.json over the host
/// user's.
static void load_registries(aember_call_t *call, const char *folder, swiftpm_registries_t *registries) {
    static const char file[] = ".swiftpm/configuration/registries.json";
    swiftpm_registries_init(registries);
    char *home = host_home(call);
    if (home != NULL) {
        char *path = in_folder(home, file);
        size_t length = 0;
        char *text = path != NULL ? read_host_file(call, path, &length) : NULL;
        if (text != NULL) {
            swiftpm_registries_parse(text, length, registries);
        }
        free(text);
        free(path);
        free(home);
    }
    char *path = in_folder(folder, file);
    size_t length = 0;
    char *text = path != NULL ? read_host_file(call, path, &length) : NULL;
    if (text != NULL) {
        swiftpm_registries_t project;
        swiftpm_registries_init(&project);
        swiftpm_registries_parse(text, length, &project);
        swiftpm_registries_over(&project, registries);
        swiftpm_registries_free(&project);
    }
    free(text);
    free(path);
}

// MARK: - SwiftPM: The Graph

/// @brief The manifest in a folder: its Package.swift.
/// @param call {"folder": string}
/// @return AEMBER_OK with the path, or null
static aember_status_t package_manifest(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *folder = aember_json_get_string(input, "folder");
    char *manifest = folder != NULL ? in_folder(folder, "Package.swift") : NULL;
    aember_status_t status = manifest != NULL && aember_exists(call, manifest) ? reply_path(call, manifest) : aember_reply_null(call);
    free(manifest);
    aember_json_free(input);
    return status;
}

/// @brief The file the resolved graph is read from: Package.resolved.
/// @param call {"manifest"}
/// @return AEMBER_OK with [path]
static aember_status_t package_lockfiles(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    char *folder = manifest_folder(input);
    char *resolved = folder != NULL ? in_folder(folder, "Package.resolved") : NULL;
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    if (resolved != NULL) {
        aember_json_string_value(&writer, resolved);
    }
    aember_json_end_array(&writer);
    free(resolved);
    free(folder);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Finds swift on the host.
/// @param call {"manifest"}
/// @return AEMBER_OK with its path, or null when it is missing
static aember_status_t package_find_tool(aember_call_t *call) {
    char *path = NULL;
    if (call->host->find_executable(call, "swift", tool_folders, &path) != AEMBER_OK || path == NULL) {
        return aember_reply_null(call);
    }
    aember_status_t status = reply_path(call, path);
    call->host->release(path);
    return status;
}

/// @brief A folder with its links resolved, as dump-package gives a
/// path dependency's path (/private/var for /var on macOS).
/// @param call The call, for the host
/// @param folder The folder
/// @return The real path, to free, or NULL when the host can't say
static char *real_folder(aember_call_t *call, const char *folder) {
    char *real = NULL;
    if (call->host->real_path(call, folder, &real) != AEMBER_OK || real == NULL) {
        return NULL;
    }
    char *copy = aember_format("%s", real);
    call->host->release(real);
    return copy;
}

/// @brief Reads the direct dependencies and the resolved graph without
/// the network: dump-package, Package.resolved, and show-dependencies
/// once the package has been resolved (.build/workspace-state.json
/// exists), which would otherwise resolve and fetch.
/// @param call {"manifest"}
/// @return AEMBER_OK with the graph, or an error
static aember_status_t package_read_graph(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    char *folder = manifest_folder(input);
    aember_json_free(input);
    if (folder == NULL) {
        return reply_package_error(call, AEMBER_FAILED, "unreadable", "Package.swift", NULL, NULL);
    }
    static const char *const dump_arguments[] = {"package", "dump-package", NULL};
    ran_t ran = {0};
    tool_error_t error;
    if (!run_swift(call, dump_arguments, folder, &ran, &error)) {
        free(folder);
        return reply_written_error(call, &error.writer, error.status);
    }
    aember_json_writer_free(&error.writer);
    // dump-package gives a path dependency's path with links resolved,
    // so it is shown relative to the folder's real path
    char *real = real_folder(call, folder);
    swiftpm_dump_t dump;
    bool read = swiftpm_parse_dump(ran.output, ran.output_length, real != NULL ? real : folder, &dump);
    free(real);
    ran_free(&ran);
    if (!read) {
        swiftpm_dump_free(&dump);
        free(folder);
        return reply_package_error(call, AEMBER_FAILED, "unreadable", "dump-package", NULL, NULL);
    }
    char *resolved_path = in_folder(folder, "Package.resolved");
    char *state_path = in_folder(folder, ".build/workspace-state.json");
    char *checkouts = in_folder(folder, ".build/checkouts");
    swiftpm_pins_t pins = {0};
    bool has_pins = false;
    size_t length = 0;
    char *resolved = resolved_path != NULL ? read_host_file(call, resolved_path, &length) : NULL;
    if (resolved != NULL) {
        has_pins = swiftpm_parse_resolved(resolved, length, &pins);
        free(resolved);
        if (!has_pins) {
            swiftpm_dump_free(&dump);
            free(resolved_path);
            free(state_path);
            free(checkouts);
            free(folder);
            return reply_package_error(call, AEMBER_FAILED, "unreadable", "Package.resolved", NULL, NULL);
        }
    }
    swiftpm_node_t tree;
    bool has_tree = false;
    if (state_path != NULL && aember_exists(call, state_path)) {
        static const char *const show_arguments[] = {"package", "show-dependencies", "--format", "json", NULL};
        if (run_swift(call, show_arguments, folder, &ran, &error)) {
            has_tree = swiftpm_parse_show_dependencies(ran.output, ran.output_length, &tree);
            if (!has_tree) {
                swiftpm_node_free(&tree);
            }
            ran_free(&ran);
        }
        aember_json_writer_free(&error.writer);
    }
    aember_strings_t checked_out;
    aember_strings_init(&checked_out);
    if (checkouts != NULL) {
        folder_names(call, checkouts, &checked_out);
    }
    swiftpm_registries_t registries;
    load_registries(call, folder, &registries);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    swiftpm_write_graph(&dump, has_pins ? &pins : NULL, has_tree ? &tree : NULL, checkouts != NULL ? checkouts : "", &checked_out, &registries, &writer);
    swiftpm_registries_free(&registries);
    aember_strings_free(&checked_out);
    if (has_tree) {
        swiftpm_node_free(&tree);
    }
    swiftpm_pins_free(&pins);
    swiftpm_dump_free(&dump);
    free(resolved_path);
    free(state_path);
    free(checkouts);
    free(folder);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief The line of a dependency's .package(...) in Package.swift.
/// @param call {"manifest", "dependency", "manifestText"}
/// @return AEMBER_OK with the 1-based line, or null
static aember_status_t package_declaration_line(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    char *folder = manifest_folder(input);
    const aember_json_t *dependency = aember_json_get(input, "dependency");
    const char *text = aember_json_get_string(input, "manifestText");
    const char *type = aember_json_get_string(aember_json_get(dependency, "rule"), "type");
    // A path dependency's location has its links resolved, so the
    // manifest's paths are resolved against the folder's real path
    char *real = folder != NULL ? real_folder(call, folder) : NULL;
    long line = folder != NULL && text != NULL ? swiftpm_declaration_line(aember_json_get_string(dependency, "location"), type != NULL && strcmp(type, "path") == 0, text, real != NULL ? real : folder) : 0;
    free(real);
    free(folder);
    aember_json_free(input);
    if (line == 0) {
        return aember_reply_null(call);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_integer_value(&writer, line);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief The command that makes a change: `swift package
/// add-dependency`, add-target-dependency per product, `update` and
/// `resolve`; SwiftPM has no remove-dependency, so Remove edits
/// Package.swift's text and resolves, and a rule change removes only
/// the declaration and adds it again with the new rule.
/// @param call {"manifest", "change", "graph", "manifestText", "member"}
/// @return AEMBER_OK with the command, or an error
static aember_status_t package_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    char *folder = manifest_folder(input);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_status_t status = swiftpm_command(input, folder != NULL ? folder : "", &writer);
    free(folder);
    aember_json_free(input);
    return aember_json_reply(call, &writer, status);
}

// MARK: - SwiftPM: Searches

/// Where the Swift Package Index's list is downloaded from
static const char package_list_url[] = "https://raw.githubusercontent.com/SwiftPackageIndex/PackageList/main/packages.json";

/// The index, for the owners' collections
static const char package_index_url[] = "https://swiftpackageindex.com";

/// How long a downloaded list or collection is used, in milliseconds
#define MAX_AGE_MS (24LL * 60 * 60 * 1000)

/// @brief Why a download failed.
typedef struct search_error {
    /// "offline", "status", "needsLogin" or "unreadable"; NULL for none
    const char *code;
    int status;
    char *host;
} search_error_t;

/// @brief Sets a download's error.
static void search_error_set(search_error_t *error, const char *code, int status, const char *url) {
    free(error->host);
    error->code = code;
    error->status = status;
    error->host = sw_url_host(url);
    if (error->host == NULL) {
        error->host = aember_copy(url, strlen(url));
    }
}

/// @brief A download's error in English, as Aember words it.
static char *search_error_description(const search_error_t *error) {
    const char *host = error->host != NULL ? error->host : "";
    if (error->code == NULL) {
        return aember_format("%s", "");
    }
    if (strcmp(error->code, "offline") == 0) {
        return aember_format("Couldn’t reach %s.", host);
    }
    if (strcmp(error->code, "status") == 0) {
        return aember_format("%s answered with error %d.", host, error->status);
    }
    if (strcmp(error->code, "needsLogin") == 0) {
        return aember_format("%s needs a login; type the version.", host);
    }
    return aember_format("Couldn’t read the answer from %s.", host);
}

/// @brief Replies with a download's error.
static aember_status_t reply_search_error(aember_call_t *call, const search_error_t *error) {
    char *message = search_error_description(error);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "error", error->code != NULL ? error->code : "failed");
    aember_json_field_string(&writer, "message", message != NULL ? message : "");
    if (error->code != NULL && strcmp(error->code, "status") == 0) {
        aember_json_field_integer(&writer, "status", error->status);
    }
    aember_json_field_string(&writer, "host", error->host != NULL ? error->host : "");
    aember_json_end_object(&writer);
    free(message);
    return aember_json_reply(call, &writer, AEMBER_FAILED);
}

/// @brief Fetches a URL, as PackageHTTP.get does.
/// @param body Set to a 2xx answer's body, the caller's
/// @param error Set when it fails: offline when it can't connect,
/// needsLogin for 401 and 403, status for other errors
/// @return false when it failed
static bool http_fetch(aember_call_t *call, const char *url, const char *accept, char **body, size_t *length, search_error_t *error) {
    *body = NULL;
    *length = 0;
    aember_http_response_t response;
    memset(&response, 0, sizeof(response));
    aember_status_t status = call->host->http_get(call, url, accept, &response);
    if (status != AEMBER_OK) {
        call->host->release(response.body);
        search_error_set(error, "offline", 0, url);
        return false;
    }
    int code = response.status;
    if (code >= 200 && code < 300) {
        *body = aember_copy(response.body != NULL ? response.body : "", response.body != NULL ? response.body_length : 0);
        *length = response.body != NULL ? response.body_length : 0;
        call->host->release(response.body);
        if (*body == NULL) {
            search_error_set(error, "offline", 0, url);
            return false;
        }
        return true;
    }
    call->host->release(response.body);
    search_error_set(error, code == 401 || code == 403 ? "needsLogin" : "status", code, url);
    return false;
}

/// @brief Where the list and collections are kept: the host user's
/// Application Support/Aember/Packages on a Mac, else
/// $XDG_DATA_HOME/aember/packages or ~/.local/share/aember/packages.
/// @return The folder, the caller's, or NULL without a home
static char *cache_folder(aember_call_t *call) {
    aember_json_t *environment = host_environment(call);
    const char *home = aember_json_get_string(environment, "HOME");
    const char *data = aember_json_get_string(environment, "XDG_DATA_HOME");
    char *folder = NULL;
    if (host_is_mac(call)) {
        folder = home != NULL ? aember_format("%s/Library/Application Support/Aember/Packages", home) : NULL;
    } else if (data != NULL && data[0] == '/') {
        folder = aember_format("%s/aember/packages", data);
    } else if (home != NULL) {
        folder = aember_format("%s/.local/share/aember/packages", home);
    }
    aember_json_free(environment);
    return folder;
}

/// @brief A cached file's contents and when it was written.
/// @return The contents, the caller's, or NULL when there is none
static char *read_cache(aember_call_t *call, const char *path, size_t *length, int64_t *modified_ms) {
    aember_file_info_t info;
    if (path == NULL || call->host->stat(call, path, &info) != AEMBER_OK) {
        return NULL;
    }
    *modified_ms = info.modified_ms;
    return read_host_file(call, path, length);
}

/// @brief Keeps a download in the cache; failures are left unsaid.
static void write_cache(aember_call_t *call, const char *path, const char *data, size_t length) {
    if (path != NULL) {
        call->host->write(call, path, data, length, AEMBER_WRITE_ATOMIC | AEMBER_WRITE_CREATE_FOLDERS);
    }
}

/// @brief Now, in milliseconds since 1970.
static int64_t now_ms(void) {
    return (int64_t)time(NULL) * 1000;
}

/// @brief A time as ISO 8601, in UTC.
static void iso_date(int64_t milliseconds, char text[32]) {
    time_t seconds = (time_t)(milliseconds / 1000);
    struct tm parts;
    if (gmtime_r(&seconds, &parts) == NULL || strftime(text, 32, "%Y-%m-%dT%H:%M:%SZ", &parts) == 0) {
        text[0] = '\0';
    }
}

/// @brief The package list: the copy on disk if less than a day old,
/// else a new download, else the old copy with a notice.
/// @param urls Gets the packages' git URLs
/// @param date Set to when the list was downloaded
/// @param notice Set to why an older list is in use, the caller's
/// @param error Set when there's no copy and the download fails
/// @return false when there's no list
static bool package_list(aember_call_t *call, aember_strings_t *urls, int64_t *date, char **notice, search_error_t *error) {
    *notice = NULL;
    char *folder = cache_folder(call);
    char *file = folder != NULL ? in_folder(folder, "swift-packages.json") : NULL;
    free(folder);
    size_t cached_length = 0;
    int64_t cached_date = 0;
    char *cached = read_cache(call, file, &cached_length, &cached_date);
    aember_strings_t cached_urls;
    aember_strings_init(&cached_urls);
    bool has_cached = cached != NULL && swift_parse_list(cached, cached_length, &cached_urls);
    free(cached);
    int64_t now = now_ms();
    if (has_cached && now - cached_date < MAX_AGE_MS) {
        for (size_t index = 0; index < cached_urls.count; index++) {
            aember_strings_add(urls, cached_urls.items[index]);
        }
        *date = cached_date;
        aember_strings_free(&cached_urls);
        free(file);
        return true;
    }
    char *body = NULL;
    size_t length = 0;
    if (http_fetch(call, package_list_url, NULL, &body, &length, error)) {
        aember_strings_t fresh;
        aember_strings_init(&fresh);
        if (swift_parse_list(body, length, &fresh)) {
            write_cache(call, file, body, length);
            for (size_t index = 0; index < fresh.count; index++) {
                aember_strings_add(urls, fresh.items[index]);
            }
            *date = now;
            aember_strings_free(&fresh);
            aember_strings_free(&cached_urls);
            free(body);
            free(file);
            return true;
        }
        aember_strings_free(&fresh);
        search_error_set(error, "unreadable", 0, package_list_url);
    }
    free(body);
    free(file);
    if (!has_cached) {
        aember_strings_free(&cached_urls);
        return false;
    }
    char *description = search_error_description(error);
    *notice = aember_format("Couldn’t update the package list: %s", description != NULL ? description : "");
    free(description);
    for (size_t index = 0; index < cached_urls.count; index++) {
        aember_strings_add(urls, cached_urls.items[index]);
    }
    *date = cached_date;
    aember_strings_free(&cached_urls);
    return true;
}

/// @brief An owner's package collection: the copy on disk if less than a
/// day old, else a download, else the old copy.
/// @return The collection, or NULL when there's none
static aember_json_t *package_collection(aember_call_t *call, const char *owner) {
    char *folder = cache_folder(call);
    char *lowered = sw_lowercase(owner);
    char *encoded = lowered != NULL ? sw_percent_encode(lowered) : NULL;
    char *name = encoded != NULL ? aember_format("collections/%s.json", encoded) : NULL;
    char *file = folder != NULL && name != NULL ? in_folder(folder, name) : NULL;
    free(folder);
    free(lowered);
    free(encoded);
    free(name);
    size_t length = 0;
    int64_t date = 0;
    char *text = read_cache(call, file, &length, &date);
    aember_json_t *cached = text != NULL ? aember_json_parse(text, length) : NULL;
    free(text);
    if (aember_json_type(cached) != AEMBER_JSON_OBJECT) {
        aember_json_free(cached);
        cached = NULL;
    }
    if (cached != NULL && now_ms() - date < MAX_AGE_MS) {
        free(file);
        return cached;
    }
    char *encoded_owner = sw_percent_encode(owner);
    const char *const components[] = {encoded_owner != NULL ? encoded_owner : owner, "collection.json", NULL};
    char *url = sw_url_append(package_index_url, components);
    free(encoded_owner);
    char *body = NULL;
    search_error_t error = {0};
    if (url != NULL && http_fetch(call, url, NULL, &body, &length, &error)) {
        aember_json_t *object = aember_json_parse(body, length);
        if (aember_json_type(object) == AEMBER_JSON_OBJECT) {
            write_cache(call, file, body, length);
            aember_json_free(cached);
            free(body);
            free(url);
            free(file);
            free(error.host);
            return object;
        }
        aember_json_free(object);
    }
    free(body);
    free(url);
    free(file);
    free(error.host);
    return cached;
}

/// @brief Lists a repository's version tags with `git ls-remote --tags
/// --refs`, run in the package's folder.
/// @param versions Gets the versions, newest first
/// @param error Set when git is missing or fails; its writer is
/// initialized either way and freed by the caller
/// @return false when they couldn't be listed
static bool git_versions(aember_call_t *call, const char *location, const char *folder, aember_strings_t *versions, tool_error_t *error) {
    aember_json_writer_init(&error->writer);
    error->status = AEMBER_FAILED;
    if (location == NULL || location[0] == '\0' || location[0] == '-' || strchr(location, '\n') != NULL || strchr(location, '\r') != NULL) {
        swiftpm_write_error(&error->writer, "invalidArgument", "The location can’t be passed to git.", "value", location != NULL ? location : "");
        return false;
    }
    aember_json_writer_free(&error->writer);
    const char *arguments[] = {"ls-remote", "--tags", "--refs", location, NULL};
    ran_t ran = {0};
    if (!run_tool(call, "git", arguments, folder, &ran, error)) {
        return false;
    }
    if (ran.status != 0) {
        char *command = aember_format("git ls-remote --tags %s", location);
        aember_json_begin_object(&error->writer);
        aember_json_field_string(&error->writer, "error", "toolFailed");
        aember_json_key(&error->writer, "message");
        aember_json_string_bytes(&error->writer, ran.error_output, ran.error_output_length);
        aember_json_field_string(&error->writer, "command", command != NULL ? command : "git");
        aember_json_end_object(&error->writer);
        free(command);
        ran_free(&ran);
        return false;
    }
    swift_git_tags(ran.output, versions);
    ran_free(&ran);
    return true;
}

/// @brief A registry package's releases: GET {registry}/{scope}/{name}.
/// @param versions Gets them, newest first; none when no registry
/// serves its scope
/// @param error Set when they can't be listed
/// @return false when they couldn't be listed
static bool registry_versions(aember_call_t *call, const swiftpm_registries_t *registries, const char *location, aember_strings_t *versions, search_error_t *error) {
    const char *registry = swiftpm_registry_for(registries, location);
    const char *dot = location != NULL ? strchr(location, '.') : NULL;
    if (registry == NULL || dot == NULL || dot == location || dot[1] == '\0') {
        return true;
    }
    char *scope = aember_copy(location, (size_t)(dot - location));
    char *encoded_scope = scope != NULL ? sw_percent_encode(scope) : NULL;
    char *encoded_name = sw_percent_encode(dot + 1);
    const char *const components[] = {encoded_scope != NULL ? encoded_scope : "", encoded_name != NULL ? encoded_name : "", NULL};
    char *url = sw_url_append(registry, components);
    free(scope);
    free(encoded_scope);
    free(encoded_name);
    if (url == NULL) {
        return false;
    }
    char *body = NULL;
    size_t length = 0;
    bool listed = false;
    if (http_fetch(call, url, "application/vnd.swift.registry.v1+json", &body, &length, error)) {
        aember_json_t *object = aember_json_parse(body, length);
        listed = aember_json_type(object) == AEMBER_JSON_OBJECT && swift_parse_releases(object, versions);
        if (!listed) {
            search_error_set(error, "unreadable", 0, url);
        }
        aember_json_free(object);
    }
    free(body);
    free(url);
    return listed;
}

/// @brief Whether text is a registry identity (scope.name).
static bool is_identity(const char *text) {
    return strcmp(swiftpm_source_type(text, NULL), "registry") == 0;
}

/// @brief Search, a git URL and a folder, and a registry identity when
/// SwiftPM is set up with a registry.
/// @param call {"folder": string}
/// @return AEMBER_OK with the sources
static aember_status_t package_add_sources(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *folder = aember_json_get_string(input, "folder");
    swiftpm_registries_t registries;
    load_registries(call, folder != NULL ? folder : call->project_root, &registries);
    bool registry = !swiftpm_registries_empty(&registries);
    swiftpm_registries_free(&registries);
    aember_json_free(input);
    static const char *const sources[][2] = {{"search", "true"}, {"url", "true"}, {"folder", "false"}, {"registry", "true"}};
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    for (size_t index = 0; index < (registry ? 4u : 3u); index++) {
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "source", sources[index][0]);
        aember_json_field_bool(&writer, "searchable", strcmp(sources[index][1], "true") == 0);
        aember_json_end_object(&writer);
    }
    aember_json_end_array(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Searches: the Swift Package Index for search and url (a URL
/// typed is a result of its own), a registry identity typed for
/// registry, nothing for folder.
/// @param call {"source", "folder", "query"}
/// @return AEMBER_OK with {"results", "listDate", "listNotice"}, or a
/// download's error
static aember_status_t package_search(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *source = aember_json_get_string(input, "source");
    const char *folder = aember_json_get_string(input, "folder");
    const char *raw = aember_json_get_string(input, "query");
    char *query = raw != NULL ? sw_trim(raw, strlen(raw), true) : aember_copy("", 0);
    if (source == NULL || query == NULL) {
        free(query);
        aember_json_free(input);
        return source == NULL ? aember_reply_error(call, AEMBER_FAILED, "failed", "search needs a source.") : out_of_memory(call);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "results");
    char *notice = NULL;
    bool dated = false;
    int64_t date = 0;
    if (strcmp(source, "registry") == 0) {
        aember_json_begin_array(&writer);
        if (is_identity(query)) {
            swiftpm_registries_t registries;
            load_registries(call, folder != NULL ? folder : call->project_root, &registries);
            const char *registry = swiftpm_registry_for(&registries, query);
            char *host = registry != NULL ? sw_url_host(registry) : NULL;
            aember_json_begin_object(&writer);
            aember_json_field_string(&writer, "name", query);
            aember_json_field_string(&writer, "location", query);
            if (host != NULL) {
                aember_json_field_string(&writer, "summary", host);
            }
            aember_json_end_object(&writer);
            free(host);
            swiftpm_registries_free(&registries);
        }
        aember_json_end_array(&writer);
    } else if (strcmp(source, "search") == 0 || strcmp(source, "url") == 0) {
        if (swift_is_url(query)) {
            aember_json_begin_array(&writer);
            swift_write_url_result(query, &writer);
            aember_json_end_array(&writer);
        } else if (query[0] == '\0') {
            aember_json_begin_array(&writer);
            aember_json_end_array(&writer);
        } else {
            aember_strings_t urls;
            aember_strings_init(&urls);
            search_error_t error = {0};
            if (!package_list(call, &urls, &date, &notice, &error)) {
                aember_strings_free(&urls);
                aember_json_writer_free(&writer);
                free(query);
                aember_json_free(input);
                aember_status_t status = reply_search_error(call, &error);
                free(error.host);
                return status;
            }
            free(error.host);
            dated = true;
            swift_rank(aember_strings_list(&urls), urls.count, query, &writer);
            aember_strings_free(&urls);
        }
    } else {
        aember_json_begin_array(&writer);
        aember_json_end_array(&writer);
    }
    char text[32] = "";
    if (dated) {
        iso_date(date, text);
    }
    field_or_null(&writer, "listDate", dated && text[0] != '\0' ? text : NULL);
    field_or_null(&writer, "listNotice", notice);
    aember_json_end_object(&writer);
    free(notice);
    free(query);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Writes a search result's details.
static aember_status_t reply_details(aember_call_t *call, const char *summary, const aember_strings_t *versions, const aember_strings_t *products) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    if (summary != NULL) {
        aember_json_field_string(&writer, "summary", summary);
    }
    aember_json_field_strings(&writer, "versions", aember_strings_list(versions));
    aember_json_field_strings(&writer, "products", aember_strings_list(products));
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief A selected result's details: for the index, its owner's
/// collection's, else its git tags listed in the package's folder; for
/// a registry, its releases.
/// @param call {"source", "folder", "result"}
/// @return AEMBER_OK with {"summary", "versions", "products"}, or an
/// error
static aember_status_t package_search_details(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *source = aember_json_get_string(input, "source");
    const char *folder = aember_json_get_string(input, "folder");
    const aember_json_t *result = aember_json_get(input, "result");
    const char *location = aember_json_get_string(result, "location");
    const char *summary = aember_json_get_string(result, "summary");
    if (folder == NULL) {
        folder = call->project_root;
    }
    aember_strings_t versions;
    aember_strings_t products;
    aember_strings_init(&versions);
    aember_strings_init(&products);
    aember_status_t status = AEMBER_OK;
    if (source != NULL && location != NULL && strcmp(source, "registry") == 0) {
        swiftpm_registries_t registries;
        load_registries(call, folder, &registries);
        search_error_t error = {0};
        if (registry_versions(call, &registries, location, &versions, &error)) {
            status = reply_details(call, summary, &versions, &products);
        } else {
            status = reply_search_error(call, &error);
        }
        free(error.host);
        swiftpm_registries_free(&registries);
    } else if (source != NULL && location != NULL && (strcmp(source, "search") == 0 || strcmp(source, "url") == 0)) {
        char *owner = NULL;
        char *repository = NULL;
        bool done = false;
        if (swift_owner_and_repository(location, &owner, &repository)) {
            aember_json_t *collection = package_collection(call, owner);
            swift_details_t details;
            if (collection != NULL && swift_collection_details(location, collection, &details)) {
                if (details.versions.count > 0) {
                    status = reply_details(call, details.summary, &details.versions, &details.products);
                    done = true;
                }
                swift_details_free(&details);
            }
            aember_json_free(collection);
        }
        free(owner);
        free(repository);
        if (!done) {
            tool_error_t error;
            if (git_versions(call, location, folder, &versions, &error)) {
                status = reply_details(call, summary, &versions, &products);
            } else {
                status = reply_written_error(call, &error.writer, error.status);
            }
            aember_json_writer_free(&error.writer);
        }
    } else {
        status = reply_details(call, summary, &versions, &products);
    }
    aember_strings_free(&versions);
    aember_strings_free(&products);
    aember_json_free(input);
    return status;
}

// MARK: - SwiftPM: Checks

/// @brief The rule of the direct dependency a package resolves.
static const aember_json_t *rule_for(const aember_json_t *graph, const char *id) {
    const aember_json_t *dependencies = aember_json_get(graph, "dependencies");
    for (size_t index = 0; index < aember_json_count(dependencies); index++) {
        const aember_json_t *dependency = aember_json_at(dependencies, index);
        const char *resolved = aember_json_get_string(dependency, "resolvedID");
        if (resolved != NULL && strcmp(resolved, id) == 0) {
            const aember_json_t *rule = aember_json_get(dependency, "rule");
            return aember_json_type(rule) == AEMBER_JSON_OBJECT ? rule : NULL;
        }
    }
    return NULL;
}

/// @brief Asks which pinned packages have newer versions: a git
/// package's tags, a registry package's releases, compared with the
/// pin; a direct dependency's rule says which it allows. Swift has no
/// audit.
/// @param call {"manifest", "graph"}
/// @return AEMBER_OK with {"updates", "advisories", "problems"}
static aember_status_t package_check(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    char *folder = manifest_folder(input);
    const aember_json_t *graph = aember_json_get(input, "graph");
    if (folder == NULL) {
        aember_json_free(input);
        return reply_package_error(call, AEMBER_FAILED, "unreadable", "Package.swift", NULL, NULL);
    }
    swiftpm_registries_t registries;
    load_registries(call, folder, &registries);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "updates");
    aember_json_begin_array(&writer);
    aember_strings_t failed;
    aember_strings_init(&failed);
    const aember_json_t *packages = aember_json_get(graph, "packages");
    bool canceled = false;
    for (size_t index = 0; index < aember_json_count(packages) && !canceled; index++) {
        const aember_json_t *package = aember_json_at(packages, index);
        const char *id = aember_json_get_string(package, "id");
        const char *name = aember_json_get_string(package, "name");
        const char *version = aember_json_get_string(package, "version");
        const aember_json_t *source = aember_json_get(package, "source");
        const char *type = aember_json_get_string(source, "type");
        if (id == NULL || version == NULL || type == NULL) {
            continue;
        }
        if (call->host->canceled(call)) {
            canceled = true;
            break;
        }
        aember_strings_t versions;
        aember_strings_init(&versions);
        bool listed = false;
        bool asked = false;
        if (strcmp(type, "git") == 0) {
            asked = true;
            tool_error_t error;
            listed = git_versions(call, aember_json_get_string(source, "value"), folder, &versions, &error);
            aember_json_writer_free(&error.writer);
        } else if (strcmp(type, "registry") == 0) {
            asked = true;
            search_error_t error = {0};
            listed = registry_versions(call, &registries, id, &versions, &error);
            free(error.host);
        }
        if (asked && listed) {
            swift_write_update(id, version, aember_strings_list(&versions), versions.count, rule_for(graph, id), &writer);
        } else if (asked) {
            aember_strings_add(&failed, name != NULL ? name : id);
        }
        aember_strings_free(&versions);
    }
    aember_json_end_array(&writer);
    aember_json_key(&writer, "advisories");
    aember_json_begin_array(&writer);
    aember_json_end_array(&writer);
    aember_json_key(&writer, "problems");
    aember_json_begin_array(&writer);
    if (failed.count > 0) {
        sw_sort(failed.items, failed.count, sw_compare_text, NULL);
        char *names = sw_english_list(aember_strings_list(&failed), failed.count);
        char *problem = names != NULL ? aember_format("Couldn’t list the versions of %s.", names) : NULL;
        aember_json_string_value(&writer, problem != NULL ? problem : "");
        free(problem);
        free(names);
    }
    aember_json_end_array(&writer);
    aember_json_end_object(&writer);
    aember_strings_free(&failed);
    swiftpm_registries_free(&registries);
    free(folder);
    aember_json_free(input);
    if (canceled) {
        aember_json_writer_free(&writer);
        return aember_reply_error(call, AEMBER_CANCELED, "canceled", "Canceled.");
    }
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const char *const package_file_names[] = {"Package.swift", "Package.resolved", NULL};

static const aember_package_backend_t swiftpm_backend = {
    .id = "swiftpm",
    .display_name = {"Swift", NULL},
    .tool_name = "swift",
    .install_hint = {"Install Xcode, or the Swift toolchain from swift.org.", pack_text_install_xcode_or_the_swift_toolchain_translations},
    .package_file_names = package_file_names,
    .bare_version_is_exact = false,
    .add_style = AEMBER_ADD_SWIFT_PACKAGE,
    .manifest = package_manifest,
    .lockfiles = package_lockfiles,
    .find_tool = package_find_tool,
    .read_graph = package_read_graph,
    .declaration_line = package_declaration_line,
    .command = package_command,
    .check = package_check,
    .add_sources = package_add_sources,
    .search = package_search,
    .search_details = package_search_details,
};

// MARK: - The Pack

static const aember_language_t *const languages[] = {&swift, NULL};
static const aember_language_server_t *const language_servers[] = {&sourcekit_lsp, NULL};
static const aember_build_system_t *const build_systems[] = {&swiftpm_build_system, &xcode_build_system, NULL};
static const aember_package_backend_t *const package_backends[] = {&swiftpm_backend, NULL};
static const aember_output_parser_t *const output_parsers[] = {&swift_tests_parser, NULL};
static const aember_report_reader_t *const report_readers[] = {&xcresult_reader, NULL};
static const aember_tool_t *const tools[] = {&sourcekit_tool, NULL};

static const aember_pack_t pack = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR,
    .id = "swift",
    .name = {"Swift", NULL},
    .version = "2.0.0",
    .summary = {"Swift files, sourcekit-lsp, Swift packages and Xcode projects", pack_text_swift_files_sourcekit_lsp_swift_packages_translations},
    .author = "BitArts",
    .homepage = "https://bitarts.us/aember",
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
