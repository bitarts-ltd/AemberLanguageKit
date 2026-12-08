/**
    @file rust_pack_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for rust_pack.c: the descriptor, and the contributions'
    functions called through a host of canned answers.
    @details
    The cases of the Swift pack's RustPackTests, and those of
    CargoBackendTests, CargoChecksTests and CratesIOSearchTests that ran
    the backend with a fake tool runner, a folder on disk or a stub
    server: the language, server and backend declared; Cargo's build and
    test commands; reading the graph with cargo metadata run offline, with
    and without Cargo.lock; Cargo's home from the host's environment and
    the source folders listed in it; the check running the dry run and
    cargo audit; and crates.io asked for a search and a crate's versions,
    with its errors. The host here answers from tables the tests fill in;
    the grammar is tests/grammar_stub.c, since only the descriptor's
    pointer to it is checked.
*/

#define _POSIX_C_SOURCE 200809L

#include "aember_pack.h"
#include "test_support.h"

const aember_pack_t *aember_pack_entry(const aember_host_t *host);

// MARK: - The Host

#define MAX_ENTRIES 16

/// @brief A canned answer for a command.
typedef struct run_answer {
    /// The command, as "cargo metadata ..."
    char *command;
    int status;
    char *output;
    char *error;
    bool timed_out;
} run_answer_t;

/// @brief A canned answer for a URL.
typedef struct http_answer {
    /// What the URL contains
    char *contains;
    aember_status_t result;
    int status;
    char *body;
} http_answer_t;

/// @brief Everything the host answers with, and what it was asked.
static struct fake {
    char *environment;
    char *files[MAX_ENTRIES][2];
    char *folders[MAX_ENTRIES][2];
    char *installed[MAX_ENTRIES];
    run_answer_t runs[MAX_ENTRIES];
    http_answer_t http[MAX_ENTRIES];
    int list_calls;
    char *listed[MAX_ENTRIES * 2];
    char *last_directory;
    char *last_prefix;
    char *last_url;
    int run_count;
    char *reply;
    size_t reply_length;
} fake;

/// @brief A copy of a string, or NULL.
static char *dup(const char *text) {
    return text != NULL ? strdup(text) : NULL;
}

/// @brief Frees what the host holds and starts it again empty.
static void fake_reset(void) {
    free(fake.environment);
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        free(fake.files[i][0]);
        free(fake.files[i][1]);
        free(fake.folders[i][0]);
        free(fake.folders[i][1]);
        free(fake.installed[i]);
        free(fake.runs[i].command);
        free(fake.runs[i].output);
        free(fake.runs[i].error);
        free(fake.http[i].contains);
        free(fake.http[i].body);
    }
    for (size_t i = 0; i < MAX_ENTRIES * 2; i++) {
        free(fake.listed[i]);
    }
    free(fake.last_directory);
    free(fake.last_prefix);
    free(fake.last_url);
    free(fake.reply);
    memset(&fake, 0, sizeof(fake));
    fake.environment = dup("{\"HOME\": \"/home/me\"}");
}

/// @brief Puts a path and a value in a table, replacing one of the path.
static void put(char *table[MAX_ENTRIES][2], const char *path, const char *value) {
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        if (table[i][0] == NULL || strcmp(table[i][0], path) == 0) {
            free(table[i][0]);
            free(table[i][1]);
            table[i][0] = dup(path);
            table[i][1] = dup(value);
            return;
        }
    }
}

/// @brief A table's value for a path, or NULL.
static const char *lookup(char *table[MAX_ENTRIES][2], const char *path) {
    for (size_t i = 0; i < MAX_ENTRIES && table[i][0] != NULL; i++) {
        if (strcmp(table[i][0], path) == 0) {
            return table[i][1];
        }
    }
    return NULL;
}

/// @brief Makes a tool found, at /fake/bin/<name>.
static void install(const char *name) {
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        if (fake.installed[i] == NULL) {
            fake.installed[i] = dup(name);
            return;
        }
    }
}

/// @brief Answers a command, replacing an earlier answer for it.
static void answer_run(const char *command, int status, const char *output, const char *error) {
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        if (fake.runs[i].command == NULL || strcmp(fake.runs[i].command, command) == 0) {
            free(fake.runs[i].command);
            free(fake.runs[i].output);
            free(fake.runs[i].error);
            fake.runs[i] = (run_answer_t){dup(command), status, dup(output), dup(error), false};
            return;
        }
    }
}

/// @brief Answers URLs that contain a text.
static void answer_http(const char *contains, aember_status_t result, int status, const char *body) {
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        if (fake.http[i].contains == NULL) {
            fake.http[i] = (http_answer_t){dup(contains), result, status, dup(body)};
            return;
        }
    }
}

/// @brief Frees what the host returned.
static void host_release(void *pointer) {
    free(pointer);
}

/// @brief Keeps a call's reply for the test to read.
static void host_reply(aember_call_t *call, const char *json, size_t length) {
    (void)call;
    free(fake.reply);
    fake.reply = malloc(length + 1);
    memcpy(fake.reply, json, length);
    fake.reply[length] = '\0';
    fake.reply_length = length;
}

/// @brief Drops log lines.
static void host_log(aember_call_t *call, aember_log_level_t level, const char *message) {
    (void)call;
    (void)level;
    (void)message;
}

/// @brief Drops progress lines.
static void host_output(aember_call_t *call, const char *line) {
    (void)call;
    (void)line;
}

/// @brief No call is canceled.
static bool host_canceled(aember_call_t *call) {
    (void)call;
    return false;
}

/// @brief Finds the files and folders the test put in the tables.
static aember_status_t host_stat(aember_call_t *call, const char *path, aember_file_info_t *info) {
    (void)call;
    memset(info, 0, sizeof(*info));
    if (lookup(fake.files, path) != NULL) {
        return AEMBER_OK;
    }
    if (lookup(fake.folders, path) != NULL) {
        info->kind = AEMBER_FILE_DIRECTORY;
        info->resolved_kind = AEMBER_FILE_DIRECTORY;
        return AEMBER_OK;
    }
    return AEMBER_NOT_FOUND;
}

/// @brief Reads a file from the table.
static aember_status_t host_read(aember_call_t *call, const char *path, char **data, size_t *length) {
    (void)call;
    const char *text = lookup(fake.files, path);
    if (text == NULL) {
        return AEMBER_NOT_FOUND;
    }
    *data = dup(text);
    *length = strlen(text);
    return AEMBER_OK;
}

/// @brief Lists a folder from the table, counting the listings.
static aember_status_t host_list(aember_call_t *call, const char *path, char **json) {
    (void)call;
    if (fake.list_calls < MAX_ENTRIES * 2) {
        fake.listed[fake.list_calls] = dup(path);
    }
    fake.list_calls++;
    const char *listing = lookup(fake.folders, path);
    if (listing == NULL) {
        return AEMBER_NOT_FOUND;
    }
    *json = dup(listing);
    return AEMBER_OK;
}

/// @brief Gives a path as it is, as if it had no links.
static aember_status_t host_real_path(aember_call_t *call, const char *path, char **real) {
    (void)call;
    *real = dup(path);
    return AEMBER_OK;
}

/// @brief Gives the environment the test set.
static aember_status_t host_environment(aember_call_t *call, char **json) {
    (void)call;
    *json = dup(fake.environment);
    return AEMBER_OK;
}

/// @brief Finds the tools the test installed, in /fake/bin.
static aember_status_t host_find_executable(aember_call_t *call, const char *name, const char *const *also, char **path) {
    (void)call;
    // The folders tools install themselves in are looked in too
    CHECK(also != NULL && same(also[0], "~/.cargo/bin"));
    for (size_t i = 0; i < MAX_ENTRIES && fake.installed[i] != NULL; i++) {
        if (strcmp(fake.installed[i], name) == 0) {
            size_t length = strlen(name) + sizeof("/fake/bin/");
            *path = malloc(length);
            snprintf(*path, length, "/fake/bin/%s", name);
            return AEMBER_OK;
        }
    }
    return AEMBER_NOT_FOUND;
}

/// @brief Answers a command from the table, keeping its folder and PATH.
static aember_status_t host_run(aember_call_t *call, const aember_launch_t *launch, uint32_t timeout_ms, aember_run_result_t *result) {
    (void)call;
    CHECK(timeout_ms == 120000);
    CHECK(launch->error_output == AEMBER_ERROR_SEPARATE);
    fake.run_count++;
    char command[1024];
    snprintf(command, sizeof(command), "%s", last_path_component(launch->executable));
    for (size_t i = 0; launch->arguments != NULL && launch->arguments[i] != NULL; i++) {
        size_t used = strlen(command);
        snprintf(command + used, sizeof(command) - used, " %s", launch->arguments[i]);
    }
    free(fake.last_directory);
    free(fake.last_prefix);
    fake.last_directory = dup(launch->directory);
    fake.last_prefix = dup(launch->path_prefix != NULL ? launch->path_prefix[0] : NULL);
    for (size_t i = 0; i < MAX_ENTRIES && fake.runs[i].command != NULL; i++) {
        const run_answer_t *answer = &fake.runs[i];
        if (strcmp(answer->command, command) == 0) {
            memset(result, 0, sizeof(*result));
            result->status = answer->status;
            result->timed_out = answer->timed_out;
            result->output = dup(answer->output != NULL ? answer->output : "");
            result->output_length = strlen(result->output);
            result->error_output = dup(answer->error != NULL ? answer->error : "");
            result->error_output_length = strlen(result->error_output);
            return answer->timed_out ? AEMBER_TIMED_OUT : AEMBER_OK;
        }
    }
    return AEMBER_NOT_FOUND;
}

/// @brief Answers a URL from the table, keeping the URL.
static aember_status_t host_http_get(aember_call_t *call, const char *url, const char *accept, aember_http_response_t *response) {
    (void)call;
    (void)accept;
    free(fake.last_url);
    fake.last_url = dup(url);
    for (size_t i = 0; i < MAX_ENTRIES && fake.http[i].contains != NULL; i++) {
        if (strstr(url, fake.http[i].contains) != NULL) {
            if (fake.http[i].result != AEMBER_OK) {
                return fake.http[i].result;
            }
            response->status = fake.http[i].status;
            response->body = dup(fake.http[i].body != NULL ? fake.http[i].body : "");
            response->body_length = strlen(response->body);
            return AEMBER_OK;
        }
    }
    return AEMBER_FAILED;
}

static const aember_host_t host = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR,
    .app_version = "test",
    .platform = "macos-arm64",
    .release = host_release,
    .reply = host_reply,
    .log = host_log,
    .output = host_output,
    .canceled = host_canceled,
    .stat = host_stat,
    .read = host_read,
    .list = host_list,
    .real_path = host_real_path,
    .environment = host_environment,
    .find_executable = host_find_executable,
    .run = host_run,
    .http_get = host_http_get,
};

/// @brief Calls a pack function with an input, giving its reply parsed.
/// @param function The function
/// @param input The input
/// @param status Set to what it returned
/// @return The reply, to free
static aember_json_t *call_function(aember_call_fn function, const char *input, aember_status_t *status) {
    aember_call_t call = {.host = &host, .input = input, .input_length = strlen(input), .project_root = "/proj"};
    free(fake.reply);
    fake.reply = NULL;
    *status = function(&call);
    return fake.reply != NULL ? aember_json_parse(fake.reply, fake.reply_length) : NULL;
}

/// @brief The pack's Cargo backend.
static const aember_package_backend_t *backend(void) {
    return aember_pack_entry(&host)->package_backends[0];
}

// MARK: - The Descriptor

/// @brief The language, server, tool, build system, parser and backend
/// declared, as RustPackTests.definesRust.
static void defines_rust(void) {
    const aember_pack_t *pack = aember_pack_entry(&host);
    CHECK(pack->abi_major == AEMBER_PACK_ABI_MAJOR && pack->abi_minor == AEMBER_PACK_ABI_MINOR);
    CHECK(same(pack->id, "rust") && same(pack->version, "1.0.0") && same(pack->author, "BitArts"));
    CHECK(same(pack->summary.english, "Rust files, rust-analyzer, Cargo builds and crates") && pack->summary.translations != NULL);
    const aember_language_t *rust = pack->languages[0];
    CHECK(rust != NULL && pack->languages[1] == NULL);
    CHECK(same(rust->id, "rust") && same(rust->display_name.english, "Rust"));
    CHECK(same(rust->extensions[0], "rs") && rust->extensions[1] == NULL);
    CHECK(rust->file_names == NULL && rust->shebang_interpreters == NULL);
    CHECK(same(rust->lsp_language_id, "rust"));
    CHECK(same(rust->line_comment, "//") && same(rust->block_comment_start, "/*") && same(rust->block_comment_end, "*/"));
    CHECK(same(rust->doc_comment, "///"));
    CHECK(rust->grammar != NULL && rust->grammar() != NULL && rust->grammar_abi == 15);
    CHECK(rust->queries.highlights != NULL && strstr(rust->queries.highlights, "(type_identifier) @type") != NULL);
    const aember_code_graph_t *graph = rust->code_graph;
    CHECK(graph != NULL);
    size_t symbols = 0;
    bool impl_is_class = false;
    for (; graph->symbols[symbols].node_type != NULL; symbols++) {
        impl_is_class = impl_is_class || (same(graph->symbols[symbols].node_type, "impl_item") && graph->symbols[symbols].kind == AEMBER_SYMBOL_CLASS);
    }
    CHECK(symbols == 11 && impl_is_class);
    CHECK(same(graph->name_fields[0].key, "impl_item") && same(graph->name_fields[0].value, "type") && graph->name_fields[1].key == NULL);
    CHECK(same(graph->names_are_uses[0], "impl_item") && graph->names_are_uses[1] == NULL);
    CHECK(same(graph->imports[0], "extern_crate_declaration") && same(graph->imports[1], "use_declaration") && graph->imports[2] == NULL);
    CHECK(same(graph->anonymous_functions[0], "closure_expression") && graph->anonymous_functions[1] == NULL);

    const aember_language_server_t *server = pack->language_servers[0];
    CHECK(same(server->name, "rust-analyzer") && same(server->executable, "rust-analyzer"));
    CHECK(same(server->languages[0], "rust") && server->languages[1] == NULL);
    CHECK(same(server->search_directories[0], "~/.cargo/bin") && server->search_directories[1] == NULL);
    CHECK(same(server->tool, "rust-analyzer") && strstr(server->install_guidance.english, "rustup component add rust-analyzer") != NULL);
    const aember_tool_t *tool = pack->tools[0];
    CHECK(same(tool->id, "rust-analyzer") && tool->kind == AEMBER_TOOL_TOOLCHAIN && same(tool->search_directories[0], "~/.cargo/bin"));

    CHECK(same(pack->build_systems[0]->id, "cargo") && pack->build_systems[0]->priority == 200);
    CHECK(same(pack->output_parsers[0]->id, "cargo"));
    const aember_package_backend_t *cargo = backend();
    CHECK(same(cargo->id, "cargo") && pack->package_backends[1] == NULL);
    CHECK(same(cargo->tool_name, "cargo") && same(cargo->display_name.english, "Cargo"));
    CHECK(same(cargo->install_hint.english, "Install Rust with rustup, from rustup.rs."));
    CHECK(same(cargo->package_file_names[0], "Cargo.toml") && same(cargo->package_file_names[1], "Cargo.lock") && cargo->package_file_names[2] == NULL);
    CHECK(same(cargo->dependency_kinds[0], "normal") && same(cargo->dependency_kinds[3], "optional"));
    CHECK(!cargo->bare_version_is_exact && cargo->add_style == AEMBER_ADD_REQUIREMENT);
    CHECK(cargo->search != NULL && cargo->search_details != NULL);
}

// MARK: - Build System

/// @brief Detecting Cargo.toml, and the build and test commands, as
/// RustPackTests.cargoBuildsAndTests.
static void cargo_builds_and_tests(void) {
    fake_reset();
    const aember_build_system_t *system = aember_pack_entry(&host)->build_systems[0];
    aember_status_t status;
    aember_json_t *reply = call_function(system->detect, "{}", &status);
    CHECK(status == AEMBER_OK && aember_json_type(reply) == AEMBER_JSON_NULL);
    aember_json_free(reply);
    put(fake.files, "/proj/Cargo.toml", "[package]\n");
    reply = call_function(system->detect, "{}", &status);
    CHECK(same(aember_json_get_string(reply, "id"), "cargo") && same(aember_json_get_string(reply, "displayName"), "Cargo"));
    CHECK(strings_are(aember_json_get(reply, "buildFiles"), (const char *const[]){"Cargo.toml", NULL}));
    aember_json_free(reply);

    reply = call_function(system->command, "{\"action\": \"build\", \"outputDirectory\": \"/proj\"}", &status);
    const aember_json_t *step = aember_json_at(aember_json_get(reply, "steps"), 0);
    CHECK(same(aember_json_get_string(step, "executable"), "cargo"));
    CHECK(strings_are(aember_json_get(step, "arguments"), (const char *const[]){"build", "--message-format=json", NULL}));
    CHECK(same(aember_json_get_string(reply, "environment"), "cargo"));
    aember_json_free(reply);
    reply = call_function(system->command, "{\"action\": \"test\", \"filter\": \"adds\", \"outputDirectory\": \"/proj\"}", &status);
    step = aember_json_at(aember_json_get(reply, "steps"), 0);
    CHECK(strings_are(aember_json_get(step, "arguments"), (const char *const[]){"test", "adds", NULL}));
    aember_json_free(reply);
    reply = call_function(system->command, "{\"action\": \"test\"}", &status);
    CHECK(strings_are(aember_json_get(aember_json_at(aember_json_get(reply, "steps"), 0), "arguments"), (const char *const[]){"test", NULL}));
    aember_json_free(reply);
}

// MARK: - Output Parser

/// @brief The output parser made, fed and freed through its
/// functions.
static void output_parser_through_the_abi(void) {
    const aember_output_parser_t *parser = aember_pack_entry(&host)->output_parsers[0];
    aember_call_t call = {.host = &host, .input = "{}", .input_length = 2};
    void *state = parser->create(&call);
    CHECK(state != NULL);
    const char *lines[] = {"thread 'a::b' panicked at src/a.rs:3:4:", "boom", "plain text"};
    bool taken[3];
    bool block[3];
    for (size_t i = 0; i < 3; i++) {
        call.input = lines[i];
        call.input_length = strlen(lines[i]);
        free(fake.reply);
        fake.reply = NULL;
        CHECK(parser->read(&call, state) == AEMBER_OK);
        aember_json_t *reply = aember_json_parse(fake.reply, fake.reply_length);
        taken[i] = aember_json_bool(aember_json_get(reply, "taken"), false);
        block[i] = aember_json_bool(aember_json_get(reply, "readingBlock"), false);
        if (i == 1) {
            const aember_json_t *result = aember_json_get(aember_json_at(aember_json_get(reply, "records"), 0), "result");
            CHECK(same(aember_json_get_string(result, "name"), "a::b") && same(aember_json_get_string(result, "message"), "boom"));
        }
        aember_json_free(reply);
    }
    CHECK(taken[0] && block[0]);
    CHECK(taken[1] && !block[1]);
    CHECK(!taken[2]);
    call.input = "{}";
    call.input_length = 2;
    CHECK(parser->finish(&call, state) == AEMBER_OK && same(fake.reply, "{\"records\":[]}"));
    parser->destroy(state);
}

// MARK: - The Graph

/// @brief The graph from cargo metadata run offline, with and
/// without Cargo.lock, and cargo's errors.
static void read_graph_runs_metadata_offline(void) {
    fake_reset();
    install("cargo");
    put(fake.files, "/tmp/appy/Cargo.toml", "[package]\nname = \"appy\"\n");
    char *metadata = read_fixture("cargo-metadata-appy.json", NULL);
    // The fixture's folder is where the manifest is
    for (char *at = strstr(metadata, "/work/appy"); at != NULL; at = strstr(at, "/work/appy")) {
        memcpy(at, "/tmp//appy", 10);
    }
    answer_run("cargo metadata --format-version 1 --no-deps --offline", 0, metadata, "");
    free(metadata);
    aember_status_t status;
    aember_json_t *unlocked = call_function(backend()->read_graph, "{\"manifest\": \"/tmp/appy/Cargo.toml\"}", &status);
    CHECK(status == AEMBER_OK);
    CHECK(same(aember_json_get_string(unlocked, "rootName"), "appy"));
    CHECK(!aember_json_bool(aember_json_get(unlocked, "isResolved"), true));
    CHECK(same(fake.last_directory, "/tmp/appy") && same(fake.last_prefix, "/fake/bin"));
    // Without a lock, Cargo's folders aren't listed
    CHECK(fake.list_calls == 0);
    aember_json_free(unlocked);

    char *lock = read_fixture("cargo-lock-appy.lock", NULL);
    put(fake.files, "/tmp/appy/Cargo.lock", lock);
    free(lock);
    aember_json_t *locked = call_function(backend()->read_graph, "{\"manifest\": \"/tmp/appy/Cargo.toml\"}", &status);
    CHECK(aember_json_bool(aember_json_get(locked, "isResolved"), false));
    CHECK(fields_are(aember_json_get(locked, "dependencies"), "resolvedID", (const char *const[]){"midy 0.1.0", "leafy 0.1.0", NULL}));
    const aember_json_t *midy = find_by(aember_json_get(locked, "packages"), "id", "midy 0.1.0");
    CHECK(strings_are(aember_json_get(midy, "dependencies"), (const char *const[]){"leafy 0.1.0", NULL}));
    CHECK(find_by(aember_json_get(locked, "packages"), "id", "leafy 0.1.0") != NULL);
    aember_json_free(locked);

    // cargo failing is the tool's error, with its command
    answer_run("cargo metadata --format-version 1 --no-deps --offline", 101, "", "error: failed to parse manifest\n");
    aember_json_t *failed = call_function(backend()->read_graph, "{\"manifest\": \"/tmp/appy/Cargo.toml\"}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(failed, "error"), "toolFailed"));
    CHECK(same(aember_json_get_string(failed, "command"), "cargo metadata --format-version 1 --no-deps --offline"));
    CHECK(aember_json_get_string(failed, "message") != NULL && strstr(aember_json_get_string(failed, "message"), "failed to parse manifest") != NULL);
    aember_json_free(failed);
    answer_run("cargo metadata --format-version 1 --no-deps --offline", 0, "not json", "");
    failed = call_function(backend()->read_graph, "{\"manifest\": \"/tmp/appy/Cargo.toml\"}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(failed, "error"), "unreadable"));
    aember_json_free(failed);

    // Without cargo
    fake_reset();
    failed = call_function(backend()->read_graph, "{\"manifest\": \"/tmp/appy/Cargo.toml\"}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(failed, "error"), "toolMissing") && same(aember_json_get_string(failed, "tool"), "cargo"));
    aember_json_free(failed);
}

/// @brief Sets up the service crate with its lock, as read_graph reads it.
static void set_up_service(void) {
    install("cargo");
    put(fake.files, "/work/service/Cargo.toml", "[package]\n");
    char *metadata = read_fixture("cargo-metadata-service.json", NULL);
    answer_run("cargo metadata --format-version 1 --no-deps --offline", 0, metadata, "");
    free(metadata);
    char *lock = read_fixture("cargo-lock-service.lock", NULL);
    put(fake.files, "/work/service/Cargo.lock", lock);
    free(lock);
}

/// @brief Registry and git sources found in Cargo's home,
/// listed a level at a time.
static void graph_finds_sources_in_cargos_home(void) {
    fake_reset();
    set_up_service();
    put(fake.folders, "/home/me/.cargo/registry/src", "[{\"name\": \"index.crates.io-1949cf8c6b5b557f\", \"kind\": \"directory\", \"resolvedKind\": \"directory\"}, {\"name\": \"stray\", \"kind\": \"file\", \"resolvedKind\": \"file\"}]");
    put(fake.folders, "/home/me/.cargo/registry/src/index.crates.io-1949cf8c6b5b557f", "[{\"name\": \"serde-1.0.217\", \"kind\": \"directory\", \"resolvedKind\": \"directory\"}]");
    put(fake.folders, "/home/me/.cargo/git/checkouts", "[{\"name\": \"regex-0123456789abcdef\", \"kind\": \"symbolicLink\", \"resolvedKind\": \"directory\"}]");
    put(fake.folders, "/home/me/.cargo/git/checkouts/regex-0123456789abcdef", "[{\"name\": \"1a069b9\", \"kind\": \"directory\", \"resolvedKind\": \"directory\"}]");
    aember_status_t status;
    aember_json_t *graph = call_function(backend()->read_graph, "{\"manifest\": \"/work/service/Cargo.toml\"}", &status);
    CHECK(status == AEMBER_OK);
    // The top folders, then the folders in them: one listing each
    CHECK(fake.list_calls == 4);
    const aember_json_t *packages = aember_json_get(graph, "packages");
    CHECK(same(aember_json_get_string(find_by(packages, "id", "serde 1.0.217"), "checkout"), "/home/me/.cargo/registry/src/index.crates.io-1949cf8c6b5b557f/serde-1.0.217"));
    CHECK(same(aember_json_get_string(find_by(packages, "id", "regex 1.11.1"), "checkout"), "/home/me/.cargo/git/checkouts/regex-0123456789abcdef/1a069b9"));
    CHECK(same(aember_json_get_string(find_by(packages, "id", "kit 0.1.0"), "checkout"), "/work/kit"));
    aember_json_free(graph);
}

/// @brief Cargo's home is $CARGO_HOME, else ~/.cargo, on the
/// project's host.
static void cargo_home_is_the_hosts(void) {
    fake_reset();
    set_up_service();
    aember_status_t status;
    aember_json_t *graph = call_function(backend()->read_graph, "{\"manifest\": \"/work/service/Cargo.toml\"}", &status);
    CHECK(fake.list_calls == 2 && same(fake.listed[0], "/home/me/.cargo/registry/src") && same(fake.listed[1], "/home/me/.cargo/git/checkouts"));
    aember_json_free(graph);

    fake_reset();
    set_up_service();
    free(fake.environment);
    fake.environment = dup("{\"HOME\": \"/home/me\", \"CARGO_HOME\": \"/opt/cargo\"}");
    graph = call_function(backend()->read_graph, "{\"manifest\": \"/work/service/Cargo.toml\"}", &status);
    CHECK(fake.list_calls == 2 && same(fake.listed[0], "/opt/cargo/registry/src"));
    aember_json_free(graph);

    // Neither: nothing is listed
    fake_reset();
    set_up_service();
    free(fake.environment);
    fake.environment = dup("{\"CARGO_HOME\": \"\"}");
    graph = call_function(backend()->read_graph, "{\"manifest\": \"/work/service/Cargo.toml\"}", &status);
    CHECK(status == AEMBER_OK && fake.list_calls == 0);
    CHECK(aember_json_bool(aember_json_get(graph, "isResolved"), false));
    aember_json_free(graph);
}

// MARK: - Files and Commands

/// @brief The manifest, lockfiles, tool, declaration and commands
/// through the backend's functions.
static void manifests_lockfiles_and_lines(void) {
    fake_reset();
    aember_status_t status;
    aember_json_t *reply = call_function(backend()->manifest, "{\"folder\": \"/proj\"}", &status);
    CHECK(status == AEMBER_OK && aember_json_type(reply) == AEMBER_JSON_NULL);
    aember_json_free(reply);
    put(fake.files, "/proj/Cargo.toml", "");
    reply = call_function(backend()->manifest, "{\"folder\": \"/proj\"}", &status);
    CHECK(same(aember_json_string(reply), "/proj/Cargo.toml"));
    aember_json_free(reply);
    reply = call_function(backend()->lockfiles, "{\"manifest\": \"/proj/Cargo.toml\"}", &status);
    CHECK(strings_are(reply, (const char *const[]){"/proj/Cargo.lock", NULL}));
    aember_json_free(reply);
    reply = call_function(backend()->find_tool, "{\"manifest\": \"/proj/Cargo.toml\"}", &status);
    CHECK(aember_json_type(reply) == AEMBER_JSON_NULL);
    aember_json_free(reply);
    install("cargo");
    reply = call_function(backend()->find_tool, "{\"manifest\": \"/proj/Cargo.toml\"}", &status);
    CHECK(same(aember_json_string(reply), "/fake/bin/cargo"));
    aember_json_free(reply);
    reply = call_function(backend()->declaration_line, "{\"manifest\": \"/proj/Cargo.toml\", \"dependency\": {\"name\": \"tempfile\", \"kind\": \"dev\"}, \"manifestText\": \"[package]\\n[dev-dependencies]\\ntempfile = \\\"3\\\"\\n\"}", &status);
    CHECK(aember_json_integer(reply, 0) == 3);
    aember_json_free(reply);
    reply = call_function(backend()->declaration_line, "{\"manifest\": \"/proj/Cargo.toml\", \"dependency\": {\"name\": \"tempfile\", \"kind\": \"normal\"}, \"manifestText\": \"[dev-dependencies]\\ntempfile = \\\"3\\\"\\n\"}", &status);
    CHECK(aember_json_type(reply) == AEMBER_JSON_NULL);
    aember_json_free(reply);
    reply = call_function(backend()->command, "{\"manifest\": \"/proj/Cargo.toml\", \"change\": {\"type\": \"resolve\"}, \"graph\": {\"rootName\": \"app\", \"dependencies\": [], \"packages\": [], \"isWorkspaceOnly\": false}, \"manifestText\": \"\", \"member\": null}", &status);
    CHECK(status == AEMBER_OK && strings_are(aember_json_get(aember_json_at(aember_json_get(reply, "steps"), 0), "arguments"), (const char *const[]){"fetch", NULL}));
    aember_json_free(reply);
    reply = call_function(backend()->command, "{\"manifest\": \"/proj/Cargo.toml\", \"change\": {\"type\": \"remove\", \"name\": \"-x\", \"kind\": \"normal\"}, \"graph\": {\"rootName\": \"app\", \"dependencies\": [], \"packages\": []}, \"manifestText\": \"\"}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(reply, "error"), "invalidArgument") && same(aember_json_get_string(reply, "value"), "-x"));
    aember_json_free(reply);
    reply = call_function(backend()->command, "{\"manifest\": \"/proj/Cargo.toml\", \"change\": {\"type\": \"update\", \"names\": [\"a\", \"b\", \"c\"]}, \"graph\": {\"rootName\": \"app\", \"dependencies\": [], \"packages\": []}, \"manifestText\": \"\", \"member\": {\"name\": \"m\", \"path\": \"nowhere\"}}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(reply, "error"), "cannotMake") && same(aember_json_get_string(reply, "tool"), "Cargo"));
    CHECK(same(aember_json_get_string(reply, "message"), "Cargo can\xE2\x80\x99t do this: Update a, b, and c."));
    aember_json_free(reply);
}

// MARK: - Checks

static const char check_input[] = "{\"manifest\": \"/work/Cargo.toml\", \"graph\": {\"rootName\": \"c4\", \"dependencies\": [], \"packages\": ["
    "{\"id\": \"anyhow 1.0.80\", \"name\": \"anyhow\", \"version\": \"1.0.80\"}, {\"id\": \"rand 0.7.0\", \"name\": \"rand\", \"version\": \"0.7.0\"}, {\"id\": \"time 0.1.45\", \"name\": \"time\", \"version\": \"0.1.45\"}]}}";

/// @brief The check runs the dry run and cargo audit, as
/// CargoChecksTests.cargoCheckRunsTheTools.
static void cargo_check_runs_the_tools(void) {
    fake_reset();
    install("cargo");
    char *dry_run = read_fixture("cargo-update-dry-run.txt", NULL);
    answer_run("cargo update --dry-run --verbose", 0, "", dry_run);
    aember_status_t status;
    aember_json_t *result = call_function(backend()->check, check_input, &status);
    CHECK(status == AEMBER_OK);
    CHECK(same(fake.last_directory, "/work"));
    CHECK(aember_json_count(aember_json_get(result, "updates")) == 2);
    CHECK(aember_json_count(aember_json_get(result, "advisories")) == 0);
    // Without cargo-audit, it says how to get it
    const aember_json_t *problems = aember_json_get(result, "problems");
    CHECK(aember_json_count(problems) == 1 && strstr(aember_json_string(aember_json_at(problems, 0)), "cargo install cargo-audit") != NULL);
    aember_json_free(result);

    install("cargo-audit");
    char *audit = read_fixture("cargo-audit.json", NULL);
    answer_run("cargo audit --json", 1, audit, "");
    free(audit);
    result = call_function(backend()->check, check_input, &status);
    CHECK(aember_json_count(aember_json_get(result, "problems")) == 0);
    CHECK(fields_are(aember_json_get(result, "advisories"), "identifier", (const char *const[]){"RUSTSEC-2020-0071", NULL}));
    aember_json_free(result);

    // A failed dry run is a problem, not an error
    answer_run("cargo update --dry-run --verbose", 101, "", "error: failed to get `rand` as a dependency\n");
    result = call_function(backend()->check, check_input, &status);
    CHECK(status == AEMBER_OK);
    CHECK(aember_json_count(aember_json_get(result, "updates")) == 0);
    CHECK(same(aember_json_string(aember_json_at(aember_json_get(result, "problems"), 0)), "error: failed to get `rand` as a dependency"));
    aember_json_free(result);

    // An audit that isn't JSON is a problem too
    answer_run("cargo update --dry-run --verbose", 0, "", dry_run);
    answer_run("cargo audit --json", 2, "", "error: couldn't fetch advisory database\n");
    result = call_function(backend()->check, check_input, &status);
    CHECK(fields_are(aember_json_get(result, "updates"), "packageID", (const char *const[]){"anyhow 1.0.80", "rand 0.7.0", NULL}));
    CHECK(strings_are(aember_json_get(result, "problems"), (const char *const[]){"error: couldn't fetch advisory database", NULL}));
    aember_json_free(result);
    free(dry_run);

    // Without cargo, both say so
    fake_reset();
    result = call_function(backend()->check, check_input, &status);
    CHECK(status == AEMBER_OK);
    problems = aember_json_get(result, "problems");
    CHECK(aember_json_count(problems) == 2 && same(aember_json_string(aember_json_at(problems, 0)), "cargo not found"));
    aember_json_free(result);
}

// MARK: - crates.io

/// @brief Searching crates.io and listing a crate's versions, and
/// the errors of an answer.
static void crates_source_asks_the_api(void) {
    fake_reset();
    char *search = read_fixture("crates-search.json", NULL);
    answer_http("/api/v1/crates?", AEMBER_OK, 200, search);
    free(search);
    answer_http("/api/v1/crates/serde/versions", AEMBER_OK, 200, "{\"versions\": [{\"num\": \"1.0.1\", \"yanked\": false}]}");
    aember_status_t status;
    aember_json_t *found = call_function(backend()->search, "{\"source\": \"search\", \"folder\": \"/proj\", \"query\": \"serde json\"}", &status);
    CHECK(status == AEMBER_OK);
    const aember_json_t *results = aember_json_get(found, "results");
    CHECK(aember_json_count(results) == 3);
    CHECK(same(fake.last_url, "https://crates.io/api/v1/crates?per_page=25&q=serde%20json"));

    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "source", "search");
    aember_json_field_string(&writer, "folder", "/proj");
    aember_json_key(&writer, "result");
    aember_json_value(&writer, aember_json_at(results, 0));
    aember_json_end_object(&writer);
    const char *input = aember_json_writer_text(&writer, NULL);
    aember_json_t *details = call_function(backend()->search_details, input, &status);
    CHECK(status == AEMBER_OK);
    CHECK(same(fake.last_url, "https://crates.io/api/v1/crates/serde/versions"));
    CHECK(strings_are(aember_json_get(details, "versions"), (const char *const[]){"1.0.1", NULL}));
    CHECK(same(aember_json_get_string(details, "summary"), aember_json_get_string(aember_json_at(results, 0), "summary")));
    aember_json_free(details);
    aember_json_writer_free(&writer);
    aember_json_free(found);

    // Errors: no connection, a login, another status, an answer that isn't
    // a search's
    fake_reset();
    aember_json_t *reply = call_function(backend()->search, "{\"query\": \"x\"}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(reply, "error"), "offline"));
    aember_json_free(reply);
    answer_http("q=login", AEMBER_OK, 403, "");
    answer_http("q=missing", AEMBER_OK, 500, "");
    answer_http("q=odd", AEMBER_OK, 200, "{\"errors\": []}");
    answer_http("q=text", AEMBER_OK, 200, "<html>");
    reply = call_function(backend()->search, "{\"query\": \"login\"}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(reply, "error"), "needsLogin"));
    aember_json_free(reply);
    reply = call_function(backend()->search, "{\"query\": \"missing\"}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(reply, "error"), "status") && aember_json_integer(aember_json_get(reply, "status"), 0) == 500);
    aember_json_free(reply);
    reply = call_function(backend()->search, "{\"query\": \"odd\"}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(reply, "error"), "unreadable"));
    aember_json_free(reply);
    reply = call_function(backend()->search, "{\"query\": \"text\"}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(reply, "error"), "unreadable"));
    aember_json_free(reply);
    fake_reset();
}

/// @brief Runs the tests; the first argument is the Fixtures folder.
int main(int argc, char **argv) {
    use_arguments(argc, argv);
    fake_reset();
    defines_rust();
    cargo_builds_and_tests();
    output_parser_through_the_abi();
    read_graph_runs_metadata_offline();
    graph_finds_sources_in_cargos_home();
    cargo_home_is_the_hosts();
    manifests_lockfiles_and_lines();
    cargo_check_runs_the_tools();
    crates_source_asks_the_api();
    fake_reset();
    free(fake.environment);
    return finish("rust_pack_test");
}
