/**
    @file swift_pack_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for swift_pack.c: the descriptor, and the contributions'
    functions called through a host of canned answers.
    @details
    The cases of the Swift pack's SwiftPackTests, SwiftBuildSystemTests,
    XcodeResultBundleReaderTests, SwiftPMBackendTests, SwiftPMChecksTests
    and SwiftPackageSearchTests that ran with fake tools, a folder on disk
    or a stub server: the language, server, build systems and backend
    declared; sourcekit-lsp's arguments and where it is found; SwiftPM's
    and Xcode's detection and commands; a Swift package's database; a
    result bundle read through xcresulttool; the add sources with and
    without a registry; reading the graph with dump-package, and
    show-dependencies once resolved; the check listing git tags; and
    searching the package list, downloaded once a day, and a registry.
    The host answers from tables the tests fill in.
*/

#define _POSIX_C_SOURCE 200809L

#include "aember_pack.h"
#include "aember_util.h"
#include "test_support.h"

#include <time.h>

const aember_pack_t *aember_pack_entry(const aember_host_t *host);

// MARK: - The Host

#define MAX_ENTRIES 24

/// @brief A file the host has.
typedef struct file_entry {
    char *path;
    char *contents;
    bool executable;
    int64_t modified_ms;
} file_entry_t;

/// @brief A canned answer for a command.
typedef struct run_answer {
    /// The command: the executable's name and the arguments
    char *command;
    int status;
    char *output;
    char *error;
} run_answer_t;

/// @brief A canned answer for URLs ending in a text.
typedef struct http_answer {
    char *suffix;
    int status;
    char *body;
    int requests;
    char *accept;
} http_answer_t;

/// @brief Everything the host answers with, and what it was asked.
static struct fake {
    const char *platform;
    char *environment;
    file_entry_t files[MAX_ENTRIES];
    char *folders[MAX_ENTRIES][2];
    char *installed[MAX_ENTRIES];
    run_answer_t runs[MAX_ENTRIES];
    http_answer_t http[MAX_ENTRIES];
    char *commands[MAX_ENTRIES * 2];
    char *directories[MAX_ENTRIES * 2];
    size_t command_count;
    char *reply;
} fake;

/// @brief A copy of a string, or NULL.
static char *dup(const char *text) {
    return text != NULL ? strdup(text) : NULL;
}

/// @brief Frees what the host holds and starts it again empty.
static void fake_reset(void) {
    free(fake.environment);
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        free(fake.files[i].path);
        free(fake.files[i].contents);
        free(fake.folders[i][0]);
        free(fake.folders[i][1]);
        free(fake.installed[i]);
        free(fake.runs[i].command);
        free(fake.runs[i].output);
        free(fake.runs[i].error);
        free(fake.http[i].suffix);
        free(fake.http[i].body);
        free(fake.http[i].accept);
    }
    for (size_t i = 0; i < MAX_ENTRIES * 2; i++) {
        free(fake.commands[i]);
        free(fake.directories[i]);
    }
    free(fake.reply);
    memset(&fake, 0, sizeof(fake));
    fake.platform = "macos-arm64";
    fake.environment = dup("{\"HOME\": \"/home/me\"}");
}

/// @brief The file at a path, or NULL.
static file_entry_t *file_at(const char *path) {
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        if (fake.files[i].path != NULL && strcmp(fake.files[i].path, path) == 0) {
            return &fake.files[i];
        }
    }
    return NULL;
}

/// @brief Puts a file, replacing one at its path.
static void put_file(const char *path, const char *contents, bool executable) {
    file_entry_t *file = file_at(path);
    for (size_t i = 0; file == NULL && i < MAX_ENTRIES; i++) {
        if (fake.files[i].path == NULL) {
            file = &fake.files[i];
            file->path = dup(path);
        }
    }
    if (file != NULL) {
        free(file->contents);
        file->contents = dup(contents);
        file->executable = executable;
        file->modified_ms = (int64_t)time(NULL) * 1000;
    }
}

/// @brief Puts a folder with its listing's JSON.
static void put_folder(const char *path, const char *listing) {
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        if (fake.folders[i][0] == NULL) {
            fake.folders[i][0] = dup(path);
            fake.folders[i][1] = dup(listing);
            return;
        }
    }
}

/// @brief A folder's listing, or NULL.
static const char *folder_at(const char *path) {
    for (size_t i = 0; i < MAX_ENTRIES && fake.folders[i][0] != NULL; i++) {
        if (strcmp(fake.folders[i][0], path) == 0) {
            return fake.folders[i][1];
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
            fake.runs[i] = (run_answer_t){dup(command), status, dup(output), dup(error)};
            return;
        }
    }
}

/// @brief Answers URLs ending in a text, replacing an earlier answer.
static void answer_http(const char *suffix, int status, const char *body) {
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        if (fake.http[i].suffix == NULL || strcmp(fake.http[i].suffix, suffix) == 0) {
            int requests = fake.http[i].requests;
            free(fake.http[i].suffix);
            free(fake.http[i].body);
            free(fake.http[i].accept);
            fake.http[i] = (http_answer_t){dup(suffix), status, dup(body), requests, NULL};
            return;
        }
    }
}

/// @brief How many requests URLs ending in a text had.
static int requests_to(const char *suffix) {
    for (size_t i = 0; i < MAX_ENTRIES && fake.http[i].suffix != NULL; i++) {
        if (strcmp(fake.http[i].suffix, suffix) == 0) {
            return fake.http[i].requests;
        }
    }
    return 0;
}

/// @brief Whether a command ran, or one containing a text when partial.
static bool ran_command(const char *command, bool partial) {
    for (size_t i = 0; i < fake.command_count && i < MAX_ENTRIES * 2; i++) {
        if (partial ? strstr(fake.commands[i], command) != NULL : strcmp(fake.commands[i], command) == 0) {
            return true;
        }
    }
    return false;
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

/// @brief Gives a path with /var as the link it is on macOS, to
/// /private/var; others as they are.
static aember_status_t host_real_path(aember_call_t *call, const char *path, char **real) {
    (void)call;
    *real = aember_has_prefix(path, "/var/") ? aember_format("/private%s", path) : dup(path);
    return AEMBER_OK;
}

/// @brief Finds the files and folders the test put in the tables.
static aember_status_t host_stat(aember_call_t *call, const char *path, aember_file_info_t *info) {
    (void)call;
    memset(info, 0, sizeof(*info));
    const file_entry_t *file = file_at(path);
    if (file != NULL) {
        info->executable = file->executable;
        info->modified_ms = file->modified_ms;
        return AEMBER_OK;
    }
    if (folder_at(path) != NULL) {
        info->kind = AEMBER_FILE_DIRECTORY;
        info->resolved_kind = AEMBER_FILE_DIRECTORY;
        return AEMBER_OK;
    }
    return AEMBER_NOT_FOUND;
}

/// @brief Reads a file from the table.
static aember_status_t host_read(aember_call_t *call, const char *path, char **data, size_t *length) {
    (void)call;
    const file_entry_t *file = file_at(path);
    if (file == NULL) {
        return AEMBER_NOT_FOUND;
    }
    *data = dup(file->contents);
    *length = strlen(file->contents);
    return AEMBER_OK;
}

/// @brief Lists a folder from the table.
static aember_status_t host_list(aember_call_t *call, const char *path, char **json) {
    (void)call;
    const char *listing = folder_at(path);
    if (listing == NULL) {
        return AEMBER_NOT_FOUND;
    }
    *json = dup(listing);
    return AEMBER_OK;
}

/// @brief Writes a file into the table.
static aember_status_t host_write(aember_call_t *call, const char *path, const char *data, size_t length, uint32_t flags) {
    (void)call;
    (void)flags;
    char *text = malloc(length + 1);
    memcpy(text, data, length);
    text[length] = '\0';
    put_file(path, text, false);
    free(text);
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
    (void)also;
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

/// @brief Runs a command from the table: its executable's name and its
/// arguments; one without an answer exits 1. Records what ran and where.
static aember_status_t host_run(aember_call_t *call, const aember_launch_t *launch, uint32_t timeout_ms, aember_run_result_t *result) {
    (void)call;
    (void)timeout_ms;
    char command[2048];
    snprintf(command, sizeof(command), "%s", last_path_component(launch->executable));
    for (size_t i = 0; launch->arguments != NULL && launch->arguments[i] != NULL; i++) {
        size_t used = strlen(command);
        snprintf(command + used, sizeof(command) - used, " %s", launch->arguments[i]);
    }
    if (fake.command_count < MAX_ENTRIES * 2) {
        fake.commands[fake.command_count] = dup(command);
        fake.directories[fake.command_count] = dup(launch->directory);
    }
    fake.command_count++;
    memset(result, 0, sizeof(*result));
    result->status = 1;
    for (size_t i = 0; i < MAX_ENTRIES && fake.runs[i].command != NULL; i++) {
        if (strcmp(fake.runs[i].command, command) == 0) {
            result->status = fake.runs[i].status;
            result->output = dup(fake.runs[i].output != NULL ? fake.runs[i].output : "");
            result->output_length = strlen(result->output);
            result->error_output = dup(fake.runs[i].error != NULL ? fake.runs[i].error : "");
            result->error_output_length = strlen(result->error_output);
            return AEMBER_OK;
        }
    }
    return AEMBER_OK;
}

/// @brief Answers a URL from the table, counting requests; others can't
/// connect.
static aember_status_t host_http_get(aember_call_t *call, const char *url, const char *accept, aember_http_response_t *response) {
    (void)call;
    memset(response, 0, sizeof(*response));
    for (size_t i = 0; i < MAX_ENTRIES && fake.http[i].suffix != NULL; i++) {
        if (aember_has_suffix(url, fake.http[i].suffix)) {
            fake.http[i].requests++;
            free(fake.http[i].accept);
            fake.http[i].accept = dup(accept);
            response->status = fake.http[i].status;
            response->body = dup(fake.http[i].body);
            response->body_length = strlen(fake.http[i].body);
            return AEMBER_OK;
        }
    }
    return AEMBER_FAILED;
}

/// @brief The host.
static aember_host_t host;

/// @brief Fills in the host.
static void host_init(void) {
    memset(&host, 0, sizeof(host));
    host.abi_major = AEMBER_PACK_ABI_MAJOR;
    host.abi_minor = AEMBER_PACK_ABI_MINOR;
    host.app_version = "1.0";
    host.release = host_release;
    host.reply = host_reply;
    host.log = host_log;
    host.output = host_output;
    host.canceled = host_canceled;
    host.stat = host_stat;
    host.read = host_read;
    host.list = host_list;
    host.write = host_write;
    host.real_path = host_real_path;
    host.environment = host_environment;
    host.find_executable = host_find_executable;
    host.run = host_run;
    host.http_get = host_http_get;
}

/// @brief Calls a function with input in a project, giving its reply.
/// @param status Set to what it returned, when not NULL
/// @return The reply, parsed, to free
static aember_json_t *call_with(aember_call_fn function, const char *root, const char *input, aember_status_t *status) {
    host.platform = fake.platform;
    aember_call_t call = {&host, input, strlen(input), root, NULL};
    free(fake.reply);
    fake.reply = NULL;
    aember_status_t returned = function(&call);
    if (status != NULL) {
        *status = returned;
    }
    return fake.reply != NULL ? json(fake.reply) : NULL;
}

/// @brief The pack.
static const aember_pack_t *pack;

// MARK: - The Descriptor

/// @brief The Swift language with its grammar and queries.
static void test_defines_swift(void) {
    const aember_language_t *swift = pack->languages[0];
    CHECK(same(swift->id, "swift"));
    CHECK(same(swift->extensions[0], "swift") && swift->extensions[1] == NULL);
    CHECK(same(swift->doc_comment, "///"));
    CHECK(swift->grammar != NULL && swift->grammar() != NULL);
    CHECK(swift->queries.highlights != NULL && swift->queries.highlights[0] != '\0');
    CHECK(swift->code_graph != NULL && swift->code_graph->call_shape != NULL);
}

/// @brief sourcekit-lsp, with its tool, restarted when a build server is
/// configured.
static void test_sourcekit_lsp(void) {
    const aember_language_server_t *server = pack->language_servers[0];
    CHECK(same(server->name, "sourcekit-lsp"));
    CHECK(server->restart_triggers == AEMBER_RESTART_BUILD_SERVER);
    CHECK(server->locate != NULL);
    CHECK(same(server->tool, "sourcekit-lsp"));
    CHECK(same(pack->tools[0]->id, "sourcekit-lsp") && pack->tools[0]->kind == AEMBER_TOOL_TOOLCHAIN);
}

/// @brief sourcekit-lsp reads the database only when it needs to.
static void test_sourcekit_lsp_reads_the_database_only_when_needed(void) {
    aember_call_fn arguments = pack->language_servers[0]->project_arguments;
    fake_reset();
    aember_json_t *reply = call_with(arguments, "/work/Plain", "{\"arguments\": []}", NULL);
    CHECK(strings_are(reply, (const char *[]){"--compilation-db-search-path=.aember", NULL}));
    aember_json_free(reply);
    put_file("/work/Plain/buildServer.json", "{}", false);
    reply = call_with(arguments, "/work/Plain", "{\"arguments\": []}", NULL);
    CHECK(aember_json_count(reply) == 0);
    aember_json_free(reply);
    put_file("/work/Package/Package.swift", "", false);
    reply = call_with(arguments, "/work/Package", "{\"arguments\": []}", NULL);
    CHECK(aember_json_count(reply) == 0);
    aember_json_free(reply);
}

#define USR_BIN "/usr/bin/sourcekit-lsp"
#define XCODE "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/bin/sourcekit-lsp"

/// @brief Where sourcekit-lsp is found: /usr/bin's, else xcrun's, else
/// Xcode's.
static void test_locates_sourcekit_lsp_on_the_host(void) {
    aember_call_fn locate = pack->language_servers[0]->locate;
    fake_reset();
    put_file(USR_BIN, "", true);
    answer_run("xcrun --find sourcekit-lsp", 1, "", "");
    aember_json_t *reply = call_with(locate, "/work", "{}", NULL);
    CHECK(same(aember_json_string(reply), USR_BIN));
    aember_json_free(reply);

    fake_reset();
    put_file("/t/sourcekit-lsp", "", true);
    answer_run("xcrun --find sourcekit-lsp", 0, "/t/sourcekit-lsp\n", "");
    reply = call_with(locate, "/work", "{}", NULL);
    CHECK(same(aember_json_string(reply), "/t/sourcekit-lsp"));
    aember_json_free(reply);
    for (size_t i = 0; i < fake.command_count; i++) {
        CHECK(aember_has_prefix(fake.commands[i], "xcrun "));
    }

    fake_reset();
    put_file(XCODE, "", true);
    reply = call_with(locate, "/work", "{}", NULL);
    CHECK(same(aember_json_string(reply), XCODE));
    aember_json_free(reply);

    fake_reset();
    answer_run("xcrun --find sourcekit-lsp", 0, "/t/sourcekit-lsp\n", "");
    reply = call_with(locate, "/work", "{}", NULL);
    CHECK(aember_json_is_null(reply));
    aember_json_free(reply);

    // A folder xcrun names isn't sourcekit-lsp
    fake_reset();
    put_folder("/t/sourcekit-lsp", "[]");
    answer_run("xcrun --find sourcekit-lsp", 0, "/t/sourcekit-lsp", "");
    reply = call_with(locate, "/work", "{}", NULL);
    CHECK(aember_json_is_null(reply));
    aember_json_free(reply);
}

/// @brief Packages are detected before Xcode projects.
static void test_detects_packages_before_xcode_projects(void) {
    CHECK(same(pack->build_systems[0]->id, "swiftpm") && pack->build_systems[0]->priority == 100);
    CHECK(same(pack->build_systems[1]->id, "xcode") && pack->build_systems[1]->priority == 500);
    CHECK(pack->build_systems[2] == NULL);
}

/// @brief The SwiftPM backend, its files and how it adds packages.
static void test_adds_swift_packages(void) {
    const aember_package_backend_t *backend = pack->package_backends[0];
    CHECK(same(backend->id, "swiftpm") && pack->package_backends[1] == NULL);
    CHECK(backend->add_style == AEMBER_ADD_SWIFT_PACKAGE);
    CHECK(same(backend->package_file_names[0], "Package.swift") && same(backend->package_file_names[1], "Package.resolved") && backend->package_file_names[2] == NULL);

    fake_reset();
    put_file("/work/App/.swiftpm/configuration/registries.json", "{\"registries\": {\"[default]\": {\"url\": \"https://registry.test\"}}, \"version\": 1}", false);
    aember_json_t *sources = call_with(backend->add_sources, "/work/App", "{\"folder\": \"/work/App\"}", NULL);
    CHECK(fields_are(sources, "source", (const char *[]){"search", "url", "folder", "registry", NULL}));
    CHECK(!aember_json_bool(aember_json_get(aember_json_at(sources, 2), "searchable"), true));
    aember_json_free(sources);
    fake_reset();
    sources = call_with(backend->add_sources, "/work/None", "{\"folder\": \"/work/None\"}", NULL);
    CHECK(fields_are(sources, "source", (const char *[]){"search", "url", "folder", NULL}));
    aember_json_free(sources);
}

// MARK: - Build Systems

/// @brief Whether a command's first step is the NULL-ended executable
/// and arguments.
static bool first_step_is(const aember_json_t *command, const char *executable, const char *const *arguments) {
    const aember_json_t *step = aember_json_at(aember_json_get(command, "steps"), 0);
    return same(aember_json_get_string(step, "executable"), executable) && strings_are(aember_json_get(step, "arguments"), arguments);
}

/// @brief SwiftPM's commands and filters.
static void test_swiftpm_commands(void) {
    aember_call_fn command = pack->build_systems[0]->command;
    fake_reset();
    aember_json_t *build = call_with(command, "/work/App", "{\"action\": \"build\", \"outputDirectory\": \"/tmp/out\"}", NULL);
    CHECK(first_step_is(build, "swift", (const char *[]){"build", NULL}));
    aember_json_free(build);
    aember_json_t *test = call_with(command, "/work/App", "{\"action\": \"test\", \"filter\": \"M.S/t\", \"outputDirectory\": \"/tmp/out\"}", NULL);
    CHECK(first_step_is(test, "swift", (const char *[]){"test", "--filter", "M.S/t", NULL}));
    aember_json_free(test);
}

/// @brief xcodebuild with the scheme named like the project, a result
/// bundle and -only-testing; build.json's settings; no scheme.
static void test_xcode_commands(void) {
    aember_call_fn command = pack->build_systems[1]->command;
    fake_reset();
    answer_run("xcodebuild -list -json -project App.xcodeproj", 0, "{\"project\":{\"name\":\"App\",\"schemes\":[\"Other\",\"App\"]}}", "");
    aember_json_t *test = call_with(command, "/work/App", "{\"system\": {\"id\": \"xcode\", \"state\": {\"workspace\": null, \"project\": \"App.xcodeproj\", \"scheme\": null}}, \"action\": \"test\", \"filter\": \"AppTests/Suite\", \"outputDirectory\": \"/tmp/out\"}", NULL);
    CHECK(first_step_is(test, "xcodebuild", (const char *[]){"-project", "App.xcodeproj", "-scheme", "App", "test", "-resultBundlePath", "/tmp/out/Result.xcresult", "-only-testing:AppTests/Suite", NULL}));
    const aember_json_t *report = aember_json_get(test, "report");
    CHECK(same(aember_json_get_string(report, "path"), "/tmp/out/Result.xcresult"));
    CHECK(same(aember_json_get_string(report, "format"), "xcresult"));
    aember_json_free(test);
    // Listed in the root, as xcodebuild -list -json
    CHECK(fake.command_count == 1 && same(fake.directories[0], "/work/App"));

    aember_json_t *build = call_with(command, "/work/App", "{\"system\": {\"id\": \"xcode\", \"state\": {\"workspace\": \"W.xcworkspace\", \"project\": \"App.xcodeproj\", \"scheme\": null}}, \"action\": \"build\", \"config\": {\"scheme\": \"Mine\", \"destination\": \"platform=macOS\", \"configuration\": \"Release\"}, \"outputDirectory\": \"/tmp/out\"}", NULL);
    CHECK(first_step_is(build, "xcodebuild", (const char *[]){"-workspace", "W.xcworkspace", "-scheme", "Mine", "-configuration", "Release", "-destination", "platform=macOS", "build", "-resultBundlePath", "/tmp/out/Result.xcresult", NULL}));
    aember_json_free(build);

    fake_reset();
    answer_run("xcodebuild -list -json -project App.xcodeproj", 0, "{\"project\":{\"name\":\"App\",\"schemes\":[]}}", "");
    aember_status_t status;
    aember_json_t *error = call_with(command, "/work/App", "{\"system\": {\"id\": \"xcode\", \"state\": {\"project\": \"App.xcodeproj\"}}, \"action\": \"build\", \"outputDirectory\": \"/tmp/out\"}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(error, "error"), "noCommand"));
    aember_json_free(error);
}

/// @brief Detection lists the project folder: a package by Package.swift,
/// Xcode by its bundles, on a Mac only.
static void test_detection(void) {
    aember_call_fn swiftpm = pack->build_systems[0]->detect;
    aember_call_fn xcode = pack->build_systems[1]->detect;
    fake_reset();
    put_folder("/work/App", "[]");
    aember_json_t *none = call_with(swiftpm, "/work/App", "{}", NULL);
    CHECK(aember_json_is_null(none));
    aember_json_free(none);
    none = call_with(xcode, "/work/App", "{}", NULL);
    CHECK(aember_json_is_null(none));
    aember_json_free(none);

    fake_reset();
    put_file("/work/App/Package.swift", "", false);
    put_folder("/work/App", "[{\"name\": \"Package.swift\"}, {\"name\": \"App.xcodeproj\"}, {\"name\": \"App.xcworkspace\"}]");
    aember_json_t *package = call_with(swiftpm, "/work/App", "{}", NULL);
    CHECK(same(aember_json_get_string(package, "id"), "swiftpm"));
    aember_json_free(package);
    aember_json_t *project = call_with(xcode, "/work/App", "{}", NULL);
    const aember_json_t *state = aember_json_get(project, "state");
    CHECK(same(aember_json_get_string(state, "workspace"), "App.xcworkspace"));
    CHECK(same(aember_json_get_string(state, "project"), "App.xcodeproj"));
    // The project's build file first, since build settings live there
    CHECK(strings_are(aember_json_get(project, "buildFiles"), (const char *[]){"App.xcodeproj/project.pbxproj", "App.xcworkspace/contents.xcworkspacedata", NULL}));
    aember_json_free(project);

    // Xcode is the Mac's
    fake.platform = "linux-x86_64";
    aember_json_t *linux_project = call_with(xcode, "/work/App", "{}", NULL);
    CHECK(aember_json_is_null(linux_project));
    aember_json_free(linux_project);
}

/// @brief A Swift package needs no database.
static void test_swift_package_database(void) {
    fake_reset();
    put_file("/work/App/Package.swift", "// swift-tools-version:5.9\n", false);
    aember_json_t *database = call_with(pack->build_systems[0]->compilation_database, "/work/App", "{\"tools\": {\"xcode-build-server\": \"/work/App/tools/none\"}}", NULL);
    CHECK(same(aember_json_get_string(database, "kind"), "native"));
    CHECK(same(aember_json_get_string(database, "path"), "/work/App/Package.swift"));
    aember_json_free(database);
}

// MARK: - Output and Reports

/// @brief The parser and reader are declared under their ids.
static void test_output_parser_and_report_reader(void) {
    CHECK(same(pack->output_parsers[0]->id, "swift-tests"));
    CHECK(same(pack->report_readers[0]->id, "xcresult"));
}

/// @brief A bundle is read with build-results and test-results.
static void test_reads_bundle_through_tool(void) {
    fake_reset();
    char *build = read_fixture("xcresult-build.json", NULL);
    answer_run("xcrun xcresulttool get build-results --path /tmp/R.xcresult --compact", 0, build, "");
    free(build);
    aember_json_t *result = call_with(pack->report_readers[0]->read, "/work", "{\"path\": \"/tmp/R.xcresult\"}", NULL);
    CHECK(aember_json_count(aember_json_get(result, "diagnostics")) == 3);
    CHECK(aember_json_is_null(aember_json_get(result, "tests")));
    CHECK(fake.command_count == 2);
    CHECK(fake.command_count == 2 && aember_has_prefix(fake.commands[0], "xcrun xcresulttool get build-results --path"));
    CHECK(fake.command_count == 2 && aember_has_prefix(fake.commands[1], "xcrun xcresulttool get test-results tests"));
    aember_json_free(result);
}

// MARK: - The Graph

/// @brief show-dependencies runs only once the package was resolved.
static void test_read_graph_runs_show_dependencies_only_once_resolved(void) {
    aember_call_fn read_graph = pack->package_backends[0]->read_graph;
    fake_reset();
    install("swift");
    put_file("/work/App/Package.swift", "// swift-tools-version: 6.0\n", false);
    char *dump = read_fixture("swiftpm-dump-app.json", NULL);
    char *tree = read_fixture("swiftpm-show-dependencies.json", NULL);
    answer_run("swift package dump-package", 0, dump, "");
    answer_run("swift package show-dependencies --format json", 0, tree, "");
    free(dump);
    free(tree);
    aember_json_t *before = call_with(read_graph, "/work/App", "{\"manifest\": \"/work/App/Package.swift\"}", NULL);
    CHECK(!aember_json_bool(aember_json_get(before, "hasEdges"), true));
    CHECK(fake.command_count == 1 && same(fake.commands[0], "swift package dump-package"));
    CHECK(fake.command_count == 1 && same(fake.directories[0], "/work/App"));
    aember_json_free(before);

    put_file("/work/App/.build/workspace-state.json", "{}", false);
    aember_json_t *after = call_with(read_graph, "/work/App", "{\"manifest\": \"/work/App/Package.swift\"}", NULL);
    CHECK(aember_json_bool(aember_json_get(after, "hasEdges"), false));
    CHECK(fake.command_count == 3 && same(fake.commands[2], "swift package show-dependencies --format json"));
    aember_json_free(after);
}

/// @brief Pins and checkouts are read through the host.
static void test_read_graph_reads_pins_and_checkouts(void) {
    fake_reset();
    install("swift");
    put_file("/work/Forms/Package.swift", "// swift-tools-version: 6.0\n", false);
    char *resolved = read_fixture("swiftpm-resolved-forms.json", NULL);
    put_file("/work/Forms/Package.resolved", resolved, false);
    free(resolved);
    put_folder("/work/Forms/.build/checkouts", "[{\"name\": \"swift-collections\", \"kind\": \"directory\"}]");
    char *dump = read_fixture("swiftpm-dump-forms.json", NULL);
    answer_run("swift package dump-package", 0, dump, "");
    free(dump);
    aember_json_t *graph = call_with(pack->package_backends[0]->read_graph, "/work/Forms", "{\"manifest\": \"/work/Forms/Package.swift\"}", NULL);
    const aember_json_t *packages = aember_json_get(graph, "packages");
    CHECK(same(last_path_component(aember_json_get_string(find_by(packages, "id", "swift-collections"), "checkout")), "swift-collections"));
    CHECK(aember_json_get_string(find_by(packages, "id", "swift-algorithms"), "checkout") == NULL);
    aember_json_free(graph);
}

/// @brief A path dependency is shown relative to the manifest's
/// folder when the folder is reached through a link: dump-package gives
/// the path with links resolved.
static void test_read_graph_shows_a_path_dependency_through_a_link(void) {
    fake_reset();
    install("swift");
    put_file("/var/t/App/Package.swift", "// swift-tools-version: 6.0\n", false);
    answer_run("swift package dump-package", 0, "{\"name\": \"App\", \"dependencies\": [{\"fileSystem\": [{\"identity\": \"leaf\", \"path\": \"/private/var/t/Leaf\"}]}], \"targets\": []}", "");
    aember_json_t *graph = call_with(pack->package_backends[0]->read_graph, "/var/t/App", "{\"manifest\": \"/var/t/App/Package.swift\"}", NULL);
    const aember_json_t *rule = aember_json_get(aember_json_at(aember_json_get(graph, "dependencies"), 0), "rule");
    CHECK(same(aember_json_get_string(rule, "type"), "path"));
    CHECK(same(aember_json_get_string(rule, "value"), "../Leaf"));
    aember_json_free(graph);
}

/// @brief A path dependency's declaration is found when the manifest's
/// folder is reached through a link and its location has links resolved.
static void test_declaration_line_of_a_path_dependency_through_a_link(void) {
    fake_reset();
    const char *input = "{\"manifest\": \"/var/t/App/Package.swift\", \"manifestText\": \"let package = Package(\\n    name: \\\"App\\\",\\n    dependencies: [\\n        .package(path: \\\"../Leaf\\\"),\\n    ]\\n)\\n\", \"dependency\": {\"name\": \"leaf\", \"rule\": {\"type\": \"path\", \"value\": \"../Leaf\"}, \"location\": \"/private/var/t/Leaf\"}}";
    aember_json_t *line = call_with(pack->package_backends[0]->declaration_line, "/var/t/App", input, NULL);
    CHECK(aember_json_type(line) == AEMBER_JSON_NUMBER && aember_json_integer(line, 0) == 4);
    aember_json_free(line);
}

/// @brief A failing or missing swift is reported.
static void test_read_graph_reports_the_tool(void) {
    aember_call_fn read_graph = pack->package_backends[0]->read_graph;
    fake_reset();
    install("swift");
    answer_run("swift package dump-package", 1, "", "error: manifest parse error\n");
    aember_status_t status;
    aember_json_t *error = call_with(read_graph, "/work/App", "{\"manifest\": \"/work/App/Package.swift\"}", &status);
    CHECK(status == AEMBER_FAILED);
    CHECK(same(aember_json_get_string(error, "error"), "toolFailed"));
    CHECK(same(aember_json_get_string(error, "command"), "swift package dump-package"));
    CHECK(same(aember_json_get_string(error, "message"), "error: manifest parse error\n"));
    aember_json_free(error);

    fake_reset();
    aember_json_t *tool = call_with(pack->package_backends[0]->find_tool, "/work/App", "{\"manifest\": \"/work/App/Package.swift\"}", NULL);
    CHECK(aember_json_is_null(tool));
    aember_json_free(tool);
    error = call_with(read_graph, "/work/App", "{\"manifest\": \"/work/App/Package.swift\"}", &status);
    CHECK(status == AEMBER_FAILED);
    CHECK(same(aember_json_get_string(error, "error"), "toolMissing"));
    CHECK(same(aember_json_get_string(error, "tool"), "swift"));
    aember_json_free(error);
}

// MARK: - Checks

/// @brief The check lists git tags in the package's folder.
static void test_swift_check_lists_tags(void) {
    fake_reset();
    install("git");
    answer_run("git ls-remote --tags --refs https://github.com/apple/swift-nio.git", 0, "abc\trefs/tags/2.70.0\nabc\trefs/tags/2.72.0\nabc\trefs/tags/3.0.0\nabc\trefs/tags/3.1.0-beta.1", "");
    answer_run("git ls-remote --tags --refs https://github.com/apple/swift-atomics.git", 0, "abc\trefs/tags/1.2.0\n", "");
    const char *input = "{\"manifest\": \"/work/App/Package.swift\", \"graph\": {\"rootName\": \"App\", \"dependencies\": [{\"name\": \"swift-nio\", \"rule\": {\"type\": \"upToNextMajor\", \"value\": \"2.65.0\"}, \"kind\": \"normal\", \"location\": \"https://github.com/apple/swift-nio.git\", \"resolvedID\": \"swift-nio\"}, {\"name\": \"kit\", \"rule\": {\"type\": \"path\", \"value\": \"../kit\"}, \"kind\": \"normal\", \"resolvedID\": \"kit\"}], \"packages\": [{\"id\": \"swift-nio\", \"name\": \"swift-nio\", \"version\": \"2.70.0\", \"source\": {\"type\": \"git\", \"value\": \"https://github.com/apple/swift-nio.git\"}}, {\"id\": \"swift-atomics\", \"name\": \"swift-atomics\", \"version\": \"1.2.0\", \"source\": {\"type\": \"git\", \"value\": \"https://github.com/apple/swift-atomics.git\"}}, {\"id\": \"branchy\", \"name\": \"branchy\", \"branch\": \"main\", \"source\": {\"type\": \"git\", \"value\": \"https://x.test/branchy.git\"}}, {\"id\": \"kit\", \"name\": \"kit\", \"source\": {\"type\": \"path\", \"value\": \"../kit\"}}, {\"id\": \"broken\", \"name\": \"broken\", \"version\": \"1.0.0\", \"source\": {\"type\": \"git\", \"value\": \"https://x.test/broken.git\"}}]}}";
    aember_json_t *result = call_with(pack->package_backends[0]->check, "/work/App", input, NULL);
    const aember_json_t *updates = aember_json_get(result, "updates");
    CHECK(aember_json_count(updates) == 1);
    const aember_json_t *update = aember_json_at(updates, 0);
    CHECK(same(aember_json_get_string(update, "packageID"), "swift-nio"));
    CHECK(same(aember_json_get_string(update, "current"), "2.70.0"));
    CHECK(same(aember_json_get_string(update, "compatible"), "2.72.0"));
    CHECK(same(aember_json_get_string(update, "latest"), "3.0.0"));
    const aember_json_t *problems = aember_json_get(result, "problems");
    CHECK(aember_json_count(problems) == 1);
    CHECK(same(aember_json_string(aember_json_at(problems, 0)), "Couldn’t list the versions of broken."));
    // Branches and folders aren't asked about
    CHECK(!ran_command("branchy", true));
    // git runs in the package's folder, on the project's host
    for (size_t i = 0; i < fake.command_count; i++) {
        CHECK(same(fake.directories[i], "/work/App"));
    }
    CHECK(aember_json_count(aember_json_get(result, "advisories")) == 0);
    aember_json_free(result);
}

// MARK: - Search

/// @brief Searches a source for a query.
static aember_json_t *search(const char *source, const char *query, aember_status_t *status) {
    char input[512];
    snprintf(input, sizeof(input), "{\"source\": \"%s\", \"folder\": \"/work/App\", \"query\": \"%s\"}", source, query);
    return call_with(pack->package_backends[0]->search, "/work/App", input, status);
}

/// @brief The list is downloaded once a day, kept in the host's data
/// folder.
static void test_list_is_downloaded_once_a_day(void) {
    fake_reset();
    answer_http("/packages.json", 200, "[\"https://github.com/apple/swift-nio.git\"]");
    aember_json_t *found = search("search", "nio", NULL);
    CHECK(fields_are(aember_json_get(found, "results"), "name", (const char *[]){"apple/swift-nio", NULL}));
    CHECK(aember_json_get_string(found, "listDate") != NULL);
    CHECK(aember_json_is_null(aember_json_get(found, "listNotice")));
    CHECK(requests_to("/packages.json") == 1);
    aember_json_free(found);
    CHECK(file_at("/home/me/Library/Application Support/Aember/Packages/swift-packages.json") != NULL);
    // Within the day, the copy is read
    answer_http("/packages.json", 200, "[\"https://github.com/apple/swift-collections.git\"]");
    found = search("search", "nio", NULL);
    CHECK(aember_json_count(aember_json_get(found, "results")) == 1);
    CHECK(requests_to("/packages.json") == 1);
    aember_json_free(found);
    // A day later it downloads again
    file_at("/home/me/Library/Application Support/Aember/Packages/swift-packages.json")->modified_ms -= 25LL * 60 * 60 * 1000;
    found = search("search", "collections", NULL);
    CHECK(fields_are(aember_json_get(found, "results"), "name", (const char *[]){"apple/swift-collections", NULL}));
    CHECK(requests_to("/packages.json") == 2);
    aember_json_free(found);

    // On Linux, the data folder
    fake_reset();
    fake.platform = "linux-x86_64";
    answer_http("/packages.json", 200, "[\"https://github.com/apple/swift-nio.git\"]");
    found = search("search", "nio", NULL);
    aember_json_free(found);
    CHECK(file_at("/home/me/.local/share/aember/packages/swift-packages.json") != NULL);
}

/// @brief A failed or malformed download uses the last copy.
static void test_failed_or_malformed_downloads_use_the_last_copy(void) {
    fake_reset();
    answer_http("/packages.json", 200, "{\"not\": \"a list\"}");
    aember_status_t status;
    aember_json_t *error = search("search", "nio", &status);
    CHECK(status == AEMBER_FAILED);
    CHECK(same(aember_json_get_string(error, "error"), "unreadable"));
    CHECK(same(aember_json_get_string(error, "host"), "raw.githubusercontent.com"));
    aember_json_free(error);
    answer_http("/packages.json", 200, "[\"https://github.com/apple/swift-nio.git\"]");
    aember_json_free(search("search", "nio", NULL));
    file_at("/home/me/Library/Application Support/Aember/Packages/swift-packages.json")->modified_ms -= 2 * 24LL * 60 * 60 * 1000;
    answer_http("/packages.json", 500, "{}");
    aember_json_t *failed = search("search", "nio", &status);
    CHECK(status == AEMBER_OK && aember_json_count(aember_json_get(failed, "results")) == 1);
    const char *notice = aember_json_get_string(failed, "listNotice");
    CHECK(notice != NULL && aember_has_prefix(notice, "Couldn’t update the package list: "));
    aember_json_free(failed);
}

/// @brief A URL is a result of its own; nothing typed finds nothing.
static void test_urls_are_results_of_their_own(void) {
    fake_reset();
    aember_json_t *found = search("url", "  https://example.com/team/kit.git ", NULL);
    const aember_json_t *results = aember_json_get(found, "results");
    CHECK(fields_are(results, "name", (const char *[]){"team/kit", NULL}));
    CHECK(fields_are(results, "location", (const char *[]){"https://example.com/team/kit.git", NULL}));
    CHECK(requests_to("/packages.json") == 0);
    CHECK(aember_json_is_null(aember_json_get(found, "listDate")));
    aember_json_free(found);
    found = search("search", "  ", NULL);
    CHECK(aember_json_count(aember_json_get(found, "results")) == 0);
    aember_json_free(found);
}

/// @brief Details: the owner's collection, else the tags, listed in the
/// project's folder.
static void test_details_from_the_collection_else_tags(void) {
    aember_call_fn details = pack->package_backends[0]->search_details;
    fake_reset();
    install("git");
    char *collection = read_fixture("spi-collection-vapor.json", NULL);
    answer_http("/vapor/collection.json", 200, collection);
    free(collection);
    aember_json_t *vapor = call_with(details, "/work/App", "{\"source\": \"search\", \"folder\": \"/work/App\", \"result\": {\"name\": \"vapor/vapor\", \"location\": \"https://github.com/vapor/vapor.git\"}}", NULL);
    bool has_vapor = false;
    const aember_json_t *products = aember_json_get(vapor, "products");
    for (size_t i = 0; i < aember_json_count(products); i++) {
        has_vapor = has_vapor || same(aember_json_string(aember_json_at(products, i)), "Vapor");
    }
    CHECK(has_vapor);
    CHECK(requests_to("/vapor/collection.json") == 1);
    aember_json_free(vapor);

    // Not in the collection: its tags; the collection is kept a day
    answer_run("git ls-remote --tags --refs https://github.com/vapor/other.git", 0, "1\trefs/tags/v0.3.0\n", "");
    aember_json_t *tags = call_with(details, "/work/App", "{\"source\": \"search\", \"folder\": \"/work/App\", \"result\": {\"name\": \"vapor/other\", \"location\": \"https://github.com/vapor/other.git\"}}", NULL);
    CHECK(strings_are(aember_json_get(tags, "versions"), (const char *[]){"0.3.0", NULL}));
    CHECK(aember_json_count(aember_json_get(tags, "products")) == 0);
    CHECK(requests_to("/vapor/collection.json") == 1);
    aember_json_free(tags);

    // A collection that can't be fetched: tags too, in the folder
    answer_run("git ls-remote --tags --refs https://github.com/lone/kit.git", 0, "1\trefs/tags/1.0.0\n", "");
    aember_json_t *lone = call_with(details, "/work/App", "{\"source\": \"search\", \"folder\": \"/work/App\", \"result\": {\"name\": \"lone/kit\", \"location\": \"https://github.com/lone/kit.git\"}}", NULL);
    CHECK(strings_are(aember_json_get(lone, "versions"), (const char *[]){"1.0.0", NULL}));
    CHECK(same(fake.directories[fake.command_count - 1], "/work/App"));
    aember_json_free(lone);

    // git failing is toolFailed
    answer_run("git ls-remote --tags --refs https://example.com/gone.git", 128, "", "fatal: not found");
    aember_status_t status;
    aember_json_t *error = call_with(details, "/work/App", "{\"source\": \"url\", \"folder\": \"/work/App\", \"result\": {\"name\": \"gone\", \"location\": \"https://example.com/gone.git\"}}", &status);
    CHECK(status == AEMBER_FAILED);
    CHECK(same(aember_json_get_string(error, "error"), "toolFailed"));
    CHECK(same(aember_json_get_string(error, "command"), "git ls-remote --tags https://example.com/gone.git"));
    CHECK(same(aember_json_get_string(error, "message"), "fatal: not found"));
    aember_json_free(error);
}

/// @brief A registry's identities and releases, with its errors.
static void test_registry_releases(void) {
    aember_call_fn details = pack->package_backends[0]->search_details;
    fake_reset();
    put_file("/work/App/.swiftpm/configuration/registries.json", "{\"registries\": {\"acme\": {\"url\": \"https://registry.test/swift\"}}, \"version\": 1}", false);
    answer_http("/swift/acme/kit", 200, "{\"releases\": {\"1.0.0\": {\"url\": \"x\"}, \"1.1.0\": {\"url\": \"y\"}, \"1.2.0\": {\"url\": \"z\", \"problem\": {\"status\": 410}}}}");
    answer_http("/swift/acme/secret", 401, "{}");
    answer_http("/swift/acme/gone", 404, "{}");
    aember_json_t *found = search("registry", " acme.kit ", NULL);
    const aember_json_t *results = aember_json_get(found, "results");
    CHECK(fields_are(results, "name", (const char *[]){"acme.kit", NULL}));
    CHECK(fields_are(results, "summary", (const char *[]){"registry.test", NULL}));
    aember_json_free(found);
    found = search("registry", "not an identity", NULL);
    CHECK(aember_json_count(aember_json_get(found, "results")) == 0);
    aember_json_free(found);

    aember_json_t *kit = call_with(details, "/work/App", "{\"source\": \"registry\", \"folder\": \"/work/App\", \"result\": {\"name\": \"acme.kit\", \"location\": \"acme.kit\"}}", NULL);
    CHECK(strings_are(aember_json_get(kit, "versions"), (const char *[]){"1.1.0", "1.0.0", NULL}));
    aember_json_free(kit);
    CHECK(same(fake.http[0].accept, "application/vnd.swift.registry.v1+json"));
    aember_status_t status;
    aember_json_t *secret = call_with(details, "/work/App", "{\"source\": \"registry\", \"folder\": \"/work/App\", \"result\": {\"name\": \"acme.secret\", \"location\": \"acme.secret\"}}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(secret, "error"), "needsLogin") && same(aember_json_get_string(secret, "host"), "registry.test"));
    aember_json_free(secret);
    aember_json_t *gone = call_with(details, "/work/App", "{\"source\": \"registry\", \"folder\": \"/work/App\", \"result\": {\"name\": \"acme.gone\", \"location\": \"acme.gone\"}}", &status);
    CHECK(status == AEMBER_FAILED && same(aember_json_get_string(gone, "error"), "status") && aember_json_integer(aember_json_get(gone, "status"), 0) == 404);
    aember_json_free(gone);
    // No registry for the scope: nothing to list
    aember_json_t *other = call_with(details, "/work/App", "{\"source\": \"registry\", \"folder\": \"/work/App\", \"result\": {\"name\": \"other.kit\", \"location\": \"other.kit\"}}", NULL);
    CHECK(aember_json_count(aember_json_get(other, "versions")) == 0);
    aember_json_free(other);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    host_init();
    pack = aember_pack_entry(&host);
    CHECK(pack != NULL && pack->abi_major == AEMBER_PACK_ABI_MAJOR);
    test_defines_swift();
    test_sourcekit_lsp();
    test_sourcekit_lsp_reads_the_database_only_when_needed();
    test_locates_sourcekit_lsp_on_the_host();
    test_detects_packages_before_xcode_projects();
    test_adds_swift_packages();
    test_swiftpm_commands();
    test_xcode_commands();
    test_detection();
    test_swift_package_database();
    test_output_parser_and_report_reader();
    test_reads_bundle_through_tool();
    test_read_graph_runs_show_dependencies_only_once_resolved();
    test_read_graph_reads_pins_and_checkouts();
    test_read_graph_shows_a_path_dependency_through_a_link();
    test_declaration_line_of_a_path_dependency_through_a_link();
    test_read_graph_reports_the_tool();
    test_swift_check_lists_tags();
    test_list_is_downloaded_once_a_day();
    test_failed_or_malformed_downloads_use_the_last_copy();
    test_urls_are_results_of_their_own();
    test_details_from_the_collection_else_tags();
    test_registry_releases();
    fake_reset();
    return finish("swift_pack_test");
}
