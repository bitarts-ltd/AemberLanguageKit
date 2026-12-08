/**
    @file rust_pack.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Aember's Rust language pack, written in C.
    @details
    The port of ../Sources/ to aember_pack.h, with what it gives:
    - A language: .rs files, with the tree-sitter-rust grammar compiled in
      (../Grammar/), its highlights query (../Queries/, in pack_data.h)
      and its code graph rules (PackCodeGraph.swift).
    - A language server: rust-analyzer, a toolchain tool that rustup
      installs in ~/.cargo/bin.
    - A build system: Cargo packages and workspaces (Cargo.toml), built
      with `cargo build --message-format=json` and tested with `cargo test
      [F]` (CargoBuildSystem.swift); rust-analyzer reads Cargo.toml itself.
    - An output parser, "cargo", for rustc's and Cargo's output
      (cargo_output.c).
    - A package manager: Cargo (CargoBackend.swift), reading Cargo.toml
      with `cargo metadata` and Cargo.lock, changing them with cargo add,
      remove, update and fetch, checking for updates and advisories with
      `cargo update --dry-run` and cargo-audit (CargoChecks.swift), and
      searching crates.io (CratesIOSearch.swift). What it reads and makes
      is in cargo_backend.c; this file runs the tools and reads the files
      through the host.

    Its text is the Swift pack's Strings.xcstrings and its queries are
    ../Queries, both turned into pack_data.h by the SDK's
    C/Scripts/pack-c-data.py. Messages in replies and progress lines are
    English. Build it with the Makefile beside it.
*/

#include "aember_json.h"
#include "aember_util.h"
#include "cargo_backend.h"
#include "cargo_output.h"
#include "pack_data.h"

#include <stdlib.h>
#include <string.h>

const void *tree_sitter_rust(void);

// MARK: - Language

static const aember_symbol_rule_t rust_symbols[] = {
    {"const_item", AEMBER_SYMBOL_CONSTANT},
    {"enum_item", AEMBER_SYMBOL_ENUM},
    {"field_declaration", AEMBER_SYMBOL_PROPERTY},
    {"function_item", AEMBER_SYMBOL_FUNCTION},
    {"function_signature_item", AEMBER_SYMBOL_METHOD},
    {"impl_item", AEMBER_SYMBOL_CLASS},
    {"let_declaration", AEMBER_SYMBOL_VARIABLE},
    {"macro_definition", AEMBER_SYMBOL_MACRO},
    {"mod_item", AEMBER_SYMBOL_MODULE},
    {"struct_item", AEMBER_SYMBOL_STRUCT},
    {"trait_item", AEMBER_SYMBOL_PROTOCOL},
    {NULL, AEMBER_SYMBOL_OTHER},
};

// An impl block is named after the implementing type (its type field), not
// the trait in `impl Trait for Type`, so its methods are qualified by the
// type; that name is a use of the type, so it still counts as one.
static const aember_code_graph_t rust_code_graph = {
    .symbols = rust_symbols,
    .name_fields = (const aember_pair_t[]){{"impl_item", "type"}, {NULL, NULL}},
    .names_are_uses = (const char *const[]){"impl_item", NULL},
    .imports = (const char *const[]){"extern_crate_declaration", "use_declaration", NULL},
    .anonymous_functions = (const char *const[]){"closure_expression", NULL},
};

static const aember_language_t rust_language = {
    .id = "rust",
    .display_name = {"Rust", NULL},
    .extensions = (const char *const[]){"rs", NULL},
    .lsp_language_id = "rust",
    .line_comment = "//",
    .block_comment_start = "/*",
    .block_comment_end = "*/",
    .doc_comment = "///",
    .grammar = tree_sitter_rust,
    .grammar_abi = 15,
    .queries = {.highlights = pack_query_highlights},
    .code_graph = &rust_code_graph,
};

// MARK: - Language Server

static const aember_language_server_t rust_analyzer = {
    .name = "rust-analyzer",
    .executable = "rust-analyzer",
    .languages = (const char *const[]){"rust", NULL},
    .search_directories = (const char *const[]){"~/.cargo/bin", NULL},
    .install_guidance = {"Install rust-analyzer for Rust support:\n\n  brew install rust-analyzer\n\nOr via rustup:\n\n  rustup component add rust-analyzer", pack_text_install_rust_analyzer_for_rust_support_translations},
    .tool = "rust-analyzer",
};

// MARK: - Tools

static const aember_tool_guidance_t rust_analyzer_brew = {"brew", "brew install rust-analyzer"};
static const aember_tool_guidance_t rust_analyzer_rustup = {"rustup", "rustup component add rust-analyzer"};
static const aember_tool_guidance_t rust_analyzer_dnf = {"dnf", "sudo dnf install rust-analyzer"};
static const aember_tool_guidance_t rust_analyzer_pacman = {"pacman", "sudo pacman -S rust-analyzer"};
static const aember_tool_guidance_t rust_analyzer_any = {"any", "Install Rust with rustup, from rustup.rs, then: rustup component add rust-analyzer"};

static const aember_tool_t rust_analyzer_tool = {
    .id = "rust-analyzer",
    .display_name = {"rust-analyzer", NULL},
    .kind = AEMBER_TOOL_TOOLCHAIN,
    .executable = "rust-analyzer",
    .search_directories = (const char *const[]){"~/.cargo/bin", NULL},
    .guidance = (const aember_tool_guidance_t *const[]){&rust_analyzer_brew, &rust_analyzer_rustup, &rust_analyzer_dnf, &rust_analyzer_pacman, &rust_analyzer_any, NULL},
};

// MARK: - Build System

/// @brief Detects a Cargo package or workspace by Cargo.toml in the root.
/// @param call {}
/// @return AEMBER_OK
static aember_status_t cargo_detect(aember_call_t *call) {
    char *path = aember_project_path(call, "Cargo.toml");
    if (path == NULL) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    bool found = aember_exists(call, path);
    free(path);
    if (!found) {
        return aember_reply_null(call);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "id", "cargo");
    aember_json_field_string(&writer, "displayName", pack_text_cargo.english);
    aember_json_field_strings(&writer, "buildFiles", (const char *const[]){"Cargo.toml", NULL});
    aember_json_key(&writer, "state");
    aember_json_begin_object(&writer);
    aember_json_end_object(&writer);
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Builds with `cargo build --message-format=json`; tests with
/// `cargo test [filter]`.
/// @param call {"system", "action", "config", "filter",
/// "outputDirectory", "tools"}
/// @return AEMBER_OK
static aember_status_t cargo_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *action = aember_json_get_string(input, "action");
    const char *filter = aember_json_get_string(input, "filter");
    bool build = action != NULL && strcmp(action, "build") == 0;
    const char *const build_arguments[] = {"build", "--message-format=json", NULL};
    const char *const test_arguments[] = {"test", filter, NULL};
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "steps");
    aember_json_begin_array(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "executable", "cargo");
    aember_json_field_strings(&writer, "arguments", build ? build_arguments : test_arguments);
    aember_json_end_object(&writer);
    aember_json_end_array(&writer);
    aember_json_field_string(&writer, "environment", "cargo");
    aember_json_key(&writer, "report");
    aember_json_null_value(&writer);
    aember_json_end_object(&writer);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const aember_build_system_t cargo_build_system = {
    .id = "cargo",
    .priority = 200,
    .detect = cargo_detect,
    .command = cargo_command,
};

// MARK: - Output Parser

/// @brief Makes the parser for one run.
/// @param call {}
/// @return The parser
static void *output_create(aember_call_t *call) {
    (void)call;
    return cargo_output_create();
}

/// @brief Reads a line, if it is rustc's or Cargo's.
/// @param call The line's text
/// @param parser The parser
/// @return AEMBER_OK
static aember_status_t output_read(aember_call_t *call, void *parser) {
    cargo_output_parser_t *state = parser;
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "records");
    aember_json_begin_array(&writer);
    bool taken = cargo_output_read(state, call->input, call->input_length, &writer);
    aember_json_end_array(&writer);
    aember_json_field_bool(&writer, "taken", taken);
    aember_json_field_bool(&writer, "readingBlock", cargo_output_reading_block(state));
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

/// @brief Frees the parser.
static void output_destroy(void *parser) {
    cargo_output_destroy(parser);
}

static const aember_output_parser_t cargo_output_parser = {
    .id = "cargo",
    .create = output_create,
    .read = output_read,
    .finish = output_finish,
    .destroy = output_destroy,
};

// MARK: - Running Tools

/// The longest a package tool runs, in milliseconds
#define TOOL_TIMEOUT_MS 120000

/// Where tools install themselves besides the common folders, as
/// ProcessPackageToolRunner looks
static const char *const tool_directories[] = {"~/.cargo/bin", "~/.volta/bin", "~/.bun/bin", NULL};

/// @brief What a tool printed and how it exited.
typedef struct tool_result {
    int status;
    char *output;
    size_t output_length;
    char *error_text;
} tool_result_t;

/// @brief Frees a tool's result.
static void tool_result_free(tool_result_t *result) {
    free(result->output);
    free(result->error_text);
    memset(result, 0, sizeof(*result));
}

/// @brief The command a tool and its arguments make, as a shell shows it.
static char *command_line(const char *tool, const char *const *arguments) {
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    aember_buffer_append_string(&buffer, tool);
    for (size_t i = 0; arguments[i] != NULL; i++) {
        aember_buffer_appendf(&buffer, " %s", arguments[i]);
    }
    return aember_buffer_take(&buffer);
}

/// @brief Finds a tool on the host's PATH and in the folders tools
/// install themselves in.
/// @return Its path, the host's to release, or NULL when missing
static char *find_tool_path(aember_call_t *call, const char *tool) {
    char *path = NULL;
    if (call->host->find_executable(call, tool, tool_directories, &path) != AEMBER_OK) {
        return NULL;
    }
    return path;
}

/// @brief Runs a tool in a folder, with its own folder first on the PATH,
/// for at most two minutes.
/// @param call The call
/// @param tool The tool's name ("cargo")
/// @param arguments Its arguments, NULL-ended
/// @param folder The folder it runs in
/// @param result Set to what it printed and how it exited
/// @param error Set to toolMissing or timedOut when it didn't run to its
/// end
/// @return AEMBER_OK, AEMBER_CANCELED, or AEMBER_FAILED with error set
static aember_status_t run_tool(aember_call_t *call, const char *tool, const char *const *arguments, const char *folder, tool_result_t *result, cargo_error_t *error) {
    const aember_host_t *host = call->host;
    memset(result, 0, sizeof(*result));
    char *path = find_tool_path(call, tool);
    if (path == NULL) {
        char *message = aember_format("%s not found", tool);
        cargo_error_set(error, "toolMissing", message, "tool", tool);
        free(message);
        return AEMBER_FAILED;
    }
    char *tool_folder = aember_copy(path, strlen(path));
    char *slash = tool_folder != NULL ? strrchr(tool_folder, '/') : NULL;
    if (slash != NULL) {
        *slash = '\0';
    }
    const char *path_prefix[] = {tool_folder, NULL};
    aember_launch_t launch = {
        .executable = path,
        .arguments = arguments,
        .directory = folder,
        .path_prefix = slash != NULL ? path_prefix : NULL,
        .error_output = AEMBER_ERROR_SEPARATE,
    };
    aember_run_result_t run;
    memset(&run, 0, sizeof(run));
    aember_status_t status = host->run(call, &launch, TOOL_TIMEOUT_MS, &run);
    host->release(path);
    free(tool_folder);
    if (status == AEMBER_OK) {
        result->status = run.status;
        result->output = aember_copy(run.output != NULL ? run.output : "", run.output != NULL ? run.output_length : 0);
        result->output_length = run.output != NULL ? run.output_length : 0;
        result->error_text = aember_copy(run.error_output != NULL ? run.error_output : "", run.error_output != NULL ? run.error_output_length : 0);
    }
    host->release(run.output);
    host->release(run.error_output);
    if (status == AEMBER_OK) {
        if (result->output == NULL || result->error_text == NULL) {
            tool_result_free(result);
            cargo_error_set(error, "failed", NULL, NULL, NULL);
            return AEMBER_FAILED;
        }
        return AEMBER_OK;
    }
    if (status == AEMBER_CANCELED) {
        return AEMBER_CANCELED;
    }
    char *command = command_line(tool, arguments);
    if (status == AEMBER_TIMED_OUT) {
        char *message = aember_format("%s took too long", command != NULL ? command : tool);
        cargo_error_set(error, "timedOut", message, "command", command != NULL ? command : tool);
        free(message);
    } else {
        char *message = aember_format("%s not found", tool);
        cargo_error_set(error, "toolMissing", message, "tool", tool);
        free(message);
    }
    free(command);
    return AEMBER_FAILED;
}

// MARK: - Replies

/// @brief Replies an error.
/// @param call The call
/// @param status AEMBER_FAILED, or AEMBER_CANCELED for a canceled call
/// @param error The error, freed
/// @return status
static aember_status_t reply_cargo_error(aember_call_t *call, aember_status_t status, cargo_error_t *error) {
    if (status == AEMBER_CANCELED) {
        cargo_error_free(error);
        return aember_reply_error(call, AEMBER_CANCELED, "canceled", NULL);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    cargo_error_write(&writer, error);
    cargo_error_free(error);
    aember_json_reply(call, &writer, status);
    return status;
}

/// @brief Replies a string.
static aember_status_t reply_string(aember_call_t *call, const char *text) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_string_value(&writer, text);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief The folder a manifest is in.
static char *manifest_folder(const char *manifest) {
    const char *slash = strrchr(manifest, '/');
    if (slash == NULL) {
        return aember_copy(".", 1);
    }
    return aember_copy(manifest, slash == manifest ? 1 : (size_t)(slash - manifest));
}

// MARK: - Package Manager

/// @brief The Cargo.toml in a folder.
/// @param call {"folder"}
/// @return AEMBER_OK
static aember_status_t packages_manifest(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *folder = aember_json_get_string(input, "folder");
    char *path = folder != NULL ? aember_path_join(folder, "Cargo.toml") : NULL;
    aember_status_t status = path != NULL && aember_exists(call, path) ? reply_string(call, path) : aember_reply_null(call);
    free(path);
    aember_json_free(input);
    return status;
}

/// @brief Cargo.lock beside the manifest.
/// @param call {"manifest"}
/// @return AEMBER_OK, or AEMBER_FAILED with unreadable
static aember_status_t packages_lockfiles(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *manifest = aember_json_get_string(input, "manifest");
    if (manifest == NULL) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "unreadable", "No manifest was given.");
    }
    char *folder = manifest_folder(manifest);
    char *lock = folder != NULL ? aember_path_join(folder, "Cargo.lock") : NULL;
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    aember_json_string_value(&writer, lock);
    aember_json_end_array(&writer);
    free(folder);
    free(lock);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Finds cargo on the PATH and in ~/.cargo/bin.
/// @param call {"manifest"}
/// @return AEMBER_OK
static aember_status_t packages_find_tool(aember_call_t *call) {
    char *path = find_tool_path(call, "cargo");
    if (path == NULL) {
        return aember_reply_null(call);
    }
    aember_status_t status = reply_string(call, path);
    call->host->release(path);
    return status;
}

/// @brief Cargo's home on the project's host: $CARGO_HOME, else ~/.cargo.
/// @param call The call
/// @return The folder, the caller's to free, or NULL when the host has
/// neither
static char *cargo_home(aember_call_t *call) {
    char *json = NULL;
    if (call->host->environment(call, &json) != AEMBER_OK || json == NULL) {
        return NULL;
    }
    aember_json_t *environment = aember_json_parse(json, strlen(json));
    call->host->release(json);
    const char *cargo = aember_json_get_string(environment, "CARGO_HOME");
    const char *home = aember_json_get_string(environment, "HOME");
    char *result = NULL;
    if (cargo != NULL && cargo[0] != '\0') {
        result = aember_copy(cargo, strlen(cargo));
    } else if (home != NULL && home[0] != '\0') {
        result = aember_path_join(home, ".cargo");
    }
    aember_json_free(environment);
    return result;
}

/// @brief The folders in a folder, by name.
/// @param call The call
/// @param folder The folder
/// @param names Gets the names; nothing when it is missing
static void list_folders(aember_call_t *call, const char *folder, aember_strings_t *names) {
    char *json = NULL;
    if (call->host->list(call, folder, &json) != AEMBER_OK || json == NULL) {
        return;
    }
    aember_json_t *entries = aember_json_parse(json, strlen(json));
    call->host->release(json);
    for (size_t i = 0; i < aember_json_count(entries); i++) {
        const aember_json_t *entry = aember_json_at(entries, i);
        const char *name = aember_json_get_string(entry, "name");
        const char *kind = aember_json_get_string(entry, "resolvedKind");
        if (kind == NULL) {
            kind = aember_json_get_string(entry, "kind");
        }
        if (name != NULL && kind != NULL && strcmp(kind, "directory") == 0) {
            aember_strings_add(names, name);
        }
    }
    aember_json_free(entries);
}

/// @brief Lists the folders Cargo keeps sources in, a level at a time:
/// registry/src and git/checkouts, then the folders in them.
/// @param call The call
/// @param home Cargo's home
/// @param checkouts Set to what was found; empty where nothing is there
static void read_checkouts(aember_call_t *call, const char *home, cargo_checkouts_t *checkouts) {
    memset(checkouts, 0, sizeof(*checkouts));
    static const char *const tops[] = {"registry/src", "git/checkouts"};
    for (size_t t = 0; t < 2; t++) {
        char *top = aember_path_join(home, tops[t]);
        aember_strings_t folders;
        aember_strings_init(&folders);
        if (top != NULL) {
            list_folders(call, top, &folders);
        }
        for (size_t i = 0; i < folders.count; i++) {
            char *path = aember_path_join(top, folders.items[i]);
            cargo_folder_t *folder = path != NULL ? (t == 0 ? cargo_checkouts_add(&checkouts->registry, &checkouts->registry_count, path) : cargo_checkouts_add(&checkouts->git, &checkouts->git_count, path)) : NULL;
            if (folder != NULL) {
                list_folders(call, path, &folder->names);
            }
            free(path);
        }
        aember_strings_free(&folders);
        free(top);
    }
}

/// @brief Reads the direct dependencies from `cargo metadata --no-deps
/// --offline` and the resolved graph from Cargo.lock.
/// @param call {"manifest"}
/// @return AEMBER_OK, or AEMBER_FAILED with toolMissing, toolFailed,
/// timedOut or unreadable
static aember_status_t packages_read_graph(aember_call_t *call) {
    static const char *const arguments[] = {"metadata", "--format-version", "1", "--no-deps", "--offline", NULL};
    aember_json_t *input = aember_json_parse_input(call);
    const char *manifest = aember_json_get_string(input, "manifest");
    if (manifest == NULL) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "unreadable", "No manifest was given.");
    }
    cargo_error_t error;
    memset(&error, 0, sizeof(error));
    char *folder = manifest_folder(manifest);
    tool_result_t result;
    aember_status_t status = folder != NULL ? run_tool(call, "cargo", arguments, folder, &result, &error) : AEMBER_FAILED;
    if (folder == NULL) {
        cargo_error_set(&error, "failed", NULL, NULL, NULL);
    }
    if (status == AEMBER_OK && result.status != 0) {
        char *command = command_line("cargo", arguments);
        char *message = result.error_text[0] != '\0' ? aember_copy(result.error_text, strlen(result.error_text)) : aember_format("%s failed", command != NULL ? command : "cargo");
        cargo_error_set(&error, "toolFailed", message, "command", command);
        free(message);
        free(command);
        tool_result_free(&result);
        status = AEMBER_FAILED;
    }
    if (status != AEMBER_OK) {
        free(folder);
        aember_json_free(input);
        return reply_cargo_error(call, status, &error);
    }
    char *real = NULL;
    if (call->host->real_path(call, manifest, &real) != AEMBER_OK) {
        real = NULL;
    }
    cargo_metadata_t metadata;
    bool parsed = cargo_parse_metadata(result.output, result.output_length, manifest, real, &metadata, &error);
    call->host->release(real);
    tool_result_free(&result);
    if (!parsed) {
        free(folder);
        aember_json_free(input);
        return reply_cargo_error(call, AEMBER_FAILED, &error);
    }
    char *lock_path = aember_path_join(folder, "Cargo.lock");
    char *lock_text = lock_path != NULL ? aember_read_file(call, lock_path, NULL) : NULL;
    cargo_lock_t lock;
    bool locked = lock_text != NULL && cargo_parse_lock(lock_text, &lock);
    cargo_checkouts_t checkouts;
    memset(&checkouts, 0, sizeof(checkouts));
    char *home = locked ? cargo_home(call) : NULL;
    if (home != NULL) {
        read_checkouts(call, home, &checkouts);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    cargo_write_graph(&writer, &metadata, locked ? &lock : NULL, &checkouts);
    if (locked) {
        cargo_lock_free(&lock);
    }
    cargo_checkouts_free(&checkouts);
    cargo_metadata_free(&metadata);
    free(home);
    free(lock_text);
    free(lock_path);
    free(folder);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief The line declaring a dependency in Cargo.toml.
/// @param call {"manifest", "dependency", "manifestText"}
/// @return AEMBER_OK
static aember_status_t packages_declaration_line(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const aember_json_t *dependency = aember_json_get(input, "dependency");
    const char *name = aember_json_get_string(dependency, "name");
    const char *kind = aember_json_get_string(dependency, "kind");
    const char *text = aember_json_get_string(input, "manifestText");
    int64_t line = name != NULL && text != NULL ? cargo_declaration_line(name, kind != NULL ? kind : "normal", text) : 0;
    aember_json_free(input);
    if (line == 0) {
        return aember_reply_null(call);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_integer_value(&writer, line);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief The command for a change: cargo add, remove, update or fetch.
/// @param call {"manifest", "change", "graph", "manifestText", "member"}
/// @return AEMBER_OK, or AEMBER_FAILED with invalidArgument or cannotMake
static aember_status_t packages_command(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    cargo_error_t error;
    memset(&error, 0, sizeof(error));
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_status_t status;
    if (cargo_write_command(&writer, aember_json_get(input, "change"), aember_json_get(input, "graph"), aember_json_get(input, "member"), &error)) {
        status = aember_json_reply(call, &writer, AEMBER_OK);
    } else {
        aember_json_writer_free(&writer);
        status = reply_cargo_error(call, AEMBER_FAILED, &error);
    }
    aember_json_free(input);
    return status;
}

/// @brief Checks for updates with `cargo update --dry-run --verbose` and
/// for advisories with `cargo audit --json`, when cargo-audit is
/// installed.
/// @param call {"manifest", "graph"}
/// @return AEMBER_OK, or AEMBER_CANCELED
static aember_status_t packages_check(aember_call_t *call) {
    static const char *const dry_run[] = {"update", "--dry-run", "--verbose", NULL};
    static const char *const audit[] = {"audit", "--json", NULL};
    aember_json_t *input = aember_json_parse_input(call);
    const char *manifest = aember_json_get_string(input, "manifest");
    const aember_json_t *graph = aember_json_get(input, "graph");
    char *folder = manifest != NULL ? manifest_folder(manifest) : aember_copy(call->project_root != NULL ? call->project_root : ".", strlen(call->project_root != NULL ? call->project_root : "."));
    aember_strings_t problems;
    aember_strings_init(&problems);
    cargo_error_t error;
    memset(&error, 0, sizeof(error));
    tool_result_t result;
    char *updates_text = NULL;
    aember_json_t *report = NULL;
    aember_status_t status = run_tool(call, "cargo", dry_run, folder, &result, &error);
    if (status == AEMBER_OK) {
        if (result.status == 0) {
            updates_text = result.error_text;
            result.error_text = NULL;
        } else {
            aember_strings_add_owned(&problems, cargo_tool_problem("cargo update --dry-run --verbose", result.error_text));
        }
        tool_result_free(&result);
    } else if (status != AEMBER_CANCELED) {
        aember_strings_add(&problems, error.message != NULL ? error.message : "cargo failed");
        cargo_error_free(&error);
    }
    char *audit_path = status != AEMBER_CANCELED ? find_tool_path(call, "cargo-audit") : NULL;
    if (status == AEMBER_CANCELED) {
        // Stop at once
    } else if (audit_path == NULL) {
        aember_strings_add(&problems, pack_text_advisories_weren_t_checked_cargo_audit.english);
    } else {
        call->host->release(audit_path);
        status = run_tool(call, "cargo", audit, folder, &result, &error);
        if (status == AEMBER_OK) {
            report = aember_json_parse(result.output, result.output_length);
            if (aember_json_type(report) != AEMBER_JSON_OBJECT) {
                aember_json_free(report);
                report = NULL;
                aember_strings_add_owned(&problems, cargo_tool_problem("cargo audit --json", result.error_text));
            }
            tool_result_free(&result);
        } else if (status != AEMBER_CANCELED) {
            aember_strings_add(&problems, error.message != NULL ? error.message : "cargo failed");
            cargo_error_free(&error);
            status = AEMBER_OK;
        }
    }
    aember_status_t reply;
    if (status == AEMBER_CANCELED) {
        reply = aember_reply_error(call, AEMBER_CANCELED, "canceled", NULL);
    } else {
        aember_json_writer_t writer;
        aember_json_writer_init(&writer);
        aember_json_begin_object(&writer);
        aember_json_key(&writer, "updates");
        aember_json_begin_array(&writer);
        if (updates_text != NULL) {
            cargo_write_dry_run(&writer, updates_text, graph);
        }
        aember_json_end_array(&writer);
        aember_json_key(&writer, "advisories");
        aember_json_begin_array(&writer);
        if (report != NULL) {
            cargo_write_audit(&writer, report, graph);
        }
        aember_json_end_array(&writer);
        aember_json_field_strings(&writer, "problems", aember_strings_list(&problems));
        aember_json_end_object(&writer);
        reply = aember_json_reply(call, &writer, AEMBER_OK);
    }
    aember_json_free(report);
    free(updates_text);
    aember_strings_free(&problems);
    free(folder);
    aember_json_free(input);
    return reply;
}

/// crates.io's API
#define CRATES_IO_API "https://crates.io/api/v1"

/// crates.io's host, for errors
#define CRATES_IO_HOST "crates.io"

/// @brief Fetches a crates.io URL's JSON object.
/// @param call The call
/// @param url The URL
/// @param answer Set to the object, the caller's to free
/// @return AEMBER_OK, or another status with offline, status, needsLogin,
/// unreadable or canceled replied
static aember_status_t fetch_object(aember_call_t *call, const char *url, aember_json_t **answer) {
    *answer = NULL;
    aember_http_response_t response;
    memset(&response, 0, sizeof(response));
    aember_status_t status = call->host->http_get(call, url, NULL, &response);
    if (status == AEMBER_CANCELED) {
        call->host->release(response.body);
        return aember_reply_error(call, AEMBER_CANCELED, "canceled", NULL);
    }
    if (status != AEMBER_OK) {
        call->host->release(response.body);
        return aember_reply_error(call, AEMBER_FAILED, "offline", "Couldn\xE2\x80\x99t reach " CRATES_IO_HOST ".");
    }
    if (response.status < 200 || response.status >= 300) {
        call->host->release(response.body);
        if (response.status == 401 || response.status == 403) {
            return aember_reply_error(call, AEMBER_FAILED, "needsLogin", CRATES_IO_HOST " needs a login; type the version.");
        }
        char *message = aember_format(CRATES_IO_HOST " answered with error %d.", response.status);
        aember_json_writer_t writer;
        aember_json_writer_init(&writer);
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "error", "status");
        aember_json_field_integer(&writer, "status", response.status);
        aember_json_field_string(&writer, "message", message != NULL ? message : "Out of memory.");
        aember_json_end_object(&writer);
        free(message);
        aember_json_reply(call, &writer, AEMBER_FAILED);
        return AEMBER_FAILED;
    }
    *answer = aember_json_parse(response.body != NULL ? response.body : "", response.body != NULL ? response.body_length : 0);
    call->host->release(response.body);
    if (aember_json_type(*answer) != AEMBER_JSON_OBJECT) {
        aember_json_free(*answer);
        *answer = NULL;
        return aember_reply_error(call, AEMBER_FAILED, "unreadable", "Couldn\xE2\x80\x99t read the answer from " CRATES_IO_HOST ".");
    }
    return AEMBER_OK;
}

/// @brief Searches crates.io: its 25 best matches, with their newest
/// stable versions.
/// @param call {"source", "folder", "query"}
/// @return AEMBER_OK, or AEMBER_FAILED with offline, status, needsLogin or
/// unreadable
static aember_status_t packages_search(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *query = aember_json_get_string(input, "query");
    char *component = cratesio_url_component(query != NULL ? query : "");
    char *url = component != NULL ? aember_format(CRATES_IO_API "/crates?per_page=25&q=%s", component) : NULL;
    free(component);
    aember_json_free(input);
    if (url == NULL) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    aember_json_t *answer = NULL;
    aember_status_t status = fetch_object(call, url, &answer);
    free(url);
    if (status != AEMBER_OK) {
        return status;
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    if (!cratesio_write_search(&writer, answer)) {
        aember_json_writer_free(&writer);
        aember_json_free(answer);
        return aember_reply_error(call, AEMBER_FAILED, "unreadable", "Couldn\xE2\x80\x99t read the answer from " CRATES_IO_HOST ".");
    }
    aember_json_free(answer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief A crate's versions that aren't yanked, newest first.
/// @param call {"source", "folder", "result"}
/// @return AEMBER_OK, or AEMBER_FAILED with offline, status, needsLogin or
/// unreadable
static aember_status_t packages_search_details(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const aember_json_t *result = aember_json_get(input, "result");
    const char *location = aember_json_get_string(result, "location");
    char *component = cratesio_url_component(location != NULL ? location : "");
    char *url = component != NULL ? aember_format(CRATES_IO_API "/crates/%s/versions", component) : NULL;
    free(component);
    if (url == NULL) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    aember_json_t *answer = NULL;
    aember_status_t status = fetch_object(call, url, &answer);
    free(url);
    if (status != AEMBER_OK) {
        aember_json_free(input);
        return status;
    }
    aember_strings_t versions;
    aember_strings_init(&versions);
    bool read = cratesio_versions(answer, &versions);
    aember_json_free(answer);
    if (!read) {
        aember_strings_free(&versions);
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "unreadable", "Couldn\xE2\x80\x99t read the answer from " CRATES_IO_HOST ".");
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "summary");
    aember_json_string_value(&writer, aember_json_get_string(result, "summary"));
    aember_json_field_strings(&writer, "versions", aember_strings_list(&versions));
    aember_json_field_strings(&writer, "products", NULL);
    aember_json_end_object(&writer);
    aember_strings_free(&versions);
    aember_json_free(input);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

static const aember_package_backend_t cargo_backend = {
    .id = "cargo",
    .display_name = {"Cargo", pack_text_cargo_translations},
    .tool_name = "cargo",
    .install_hint = {"Install Rust with rustup, from rustup.rs.", pack_text_install_rust_with_rustup_from_rustup_translations},
    .package_file_names = (const char *const[]){"Cargo.toml", "Cargo.lock", NULL},
    .dependency_kinds = (const char *const[]){"normal", "dev", "build", "optional", NULL},
    .bare_version_is_exact = false,
    .add_style = AEMBER_ADD_REQUIREMENT,
    .manifest = packages_manifest,
    .lockfiles = packages_lockfiles,
    .find_tool = packages_find_tool,
    .read_graph = packages_read_graph,
    .declaration_line = packages_declaration_line,
    .command = packages_command,
    .check = packages_check,
    .search = packages_search,
    .search_details = packages_search_details,
};

// MARK: - The Pack

static const aember_language_t *const languages[] = {&rust_language, NULL};
static const aember_language_server_t *const language_servers[] = {&rust_analyzer, NULL};
static const aember_build_system_t *const build_systems[] = {&cargo_build_system, NULL};
static const aember_package_backend_t *const package_backends[] = {&cargo_backend, NULL};
static const aember_output_parser_t *const output_parsers[] = {&cargo_output_parser, NULL};
static const aember_tool_t *const tools[] = {&rust_analyzer_tool, NULL};

static const aember_pack_t pack = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR,
    .id = "rust",
    .name = {"Rust", NULL},
    .version = "2.0.0",
    .summary = {"Rust files, rust-analyzer, Cargo builds and crates", pack_text_rust_files_rust_analyzer_cargo_builds_translations},
    .author = "BitArts",
    .homepage = "https://bitarts.us/aember",
    .languages = languages,
    .language_servers = language_servers,
    .build_systems = build_systems,
    .package_backends = package_backends,
    .output_parsers = output_parsers,
    .tools = tools,
};

AEMBER_PACK_EXPORT const aember_pack_t *aember_pack_entry(const aember_host_t *host) {
    (void)host;
    return &pack;
}
