/**
    @file test_host.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief A host for the TypeScript pack's tests.
    @details
    Files go through POSIX (lstat, open, readdir, realpath); runs and
    URLs answer from tables the tests fill in.
*/

#define _XOPEN_SOURCE 700
// macOS declares mkdtemp, a POSIX function, only at its full level
#define _DARWIN_C_SOURCE

#include "test_host.h"
#include "aember_util.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_ENTRIES 32

/// @brief A canned answer for a command line.
typedef struct run_answer {
    char *command;
    int status;
    char *output;
    char *error;
    bool timed_out;
} run_answer_t;

/// @brief A canned answer for URLs containing a text.
typedef struct http_answer {
    char *contains;
    aember_status_t result;
    int status;
    char *body;
    int requests;
} http_answer_t;

/// @brief Everything the host answers with, and what it was asked.
static struct fake {
    char *environment;
    char *installed[MAX_ENTRIES];
    run_answer_t runs[MAX_ENTRIES];
    http_answer_t http[MAX_ENTRIES];
    int run_count;
    test_launch_t launch;
    char *last_url;
    char *last_accept;
    char *also[MAX_ENTRIES];
    char *reply;
    char *input;
} fake;

/// @brief A copy of a string, or NULL.
static char *copy_text(const char *text) {
    return text != NULL ? strdup(text) : NULL;
}

void test_host_reset(void) {
    free(fake.environment);
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        free(fake.installed[i]);
        free(fake.runs[i].command);
        free(fake.runs[i].output);
        free(fake.runs[i].error);
        free(fake.http[i].contains);
        free(fake.http[i].body);
        free(fake.also[i]);
    }
    free(fake.launch.command);
    free(fake.launch.directory);
    free(fake.launch.path_prefix);
    free(fake.last_url);
    free(fake.last_accept);
    free(fake.reply);
    free(fake.input);
    memset(&fake, 0, sizeof(fake));
    fake.environment = copy_text("{\"HOME\": \"/home/me\"}");
}

void test_host_free(void) {
    test_host_reset();
    free(fake.environment);
    fake.environment = NULL;
}

void test_host_environment(const char *json) {
    free(fake.environment);
    fake.environment = copy_text(json);
}

void test_host_install(const char *name) {
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        if (fake.installed[i] == NULL) {
            fake.installed[i] = copy_text(name);
            return;
        }
    }
}

void test_host_answer_run(const char *command, int status, const char *output, const char *error, bool timed_out) {
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        if (fake.runs[i].command == NULL || strcmp(fake.runs[i].command, command) == 0) {
            free(fake.runs[i].command);
            free(fake.runs[i].output);
            free(fake.runs[i].error);
            fake.runs[i] = (run_answer_t){copy_text(command), status, copy_text(output), copy_text(error), timed_out};
            return;
        }
    }
}

void test_host_answer_http(const char *contains, aember_status_t result, int status, const char *body) {
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        if (fake.http[i].contains == NULL) {
            fake.http[i] = (http_answer_t){copy_text(contains), result, status, copy_text(body), 0};
            return;
        }
    }
}

int test_host_run_count(void) {
    return fake.run_count;
}

const test_launch_t *test_host_last_launch(void) {
    return &fake.launch;
}

int test_host_requests(const char *contains) {
    int count = 0;
    for (size_t i = 0; i < MAX_ENTRIES && fake.http[i].contains != NULL; i++) {
        if (strstr(fake.http[i].contains, contains) != NULL) {
            count += fake.http[i].requests;
        }
    }
    return count;
}

const char *test_host_last_url(void) {
    return fake.last_url;
}

const char *test_host_last_accept(void) {
    return fake.last_accept;
}

const char *const *test_host_last_also(void) {
    return (const char *const *)fake.also;
}

const char *test_host_reply(void) {
    return fake.reply;
}

// MARK: - The Host's Functions

/// @brief Frees what the host returned.
static void host_release(void *pointer) {
    free(pointer);
}

/// @brief Keeps a call's reply.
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

/// @brief The kind of a stat's mode.
static aember_file_kind_t kind_of(mode_t mode) {
    if (S_ISREG(mode)) {
        return AEMBER_FILE_REGULAR;
    }
    if (S_ISDIR(mode)) {
        return AEMBER_FILE_DIRECTORY;
    }
    if (S_ISLNK(mode)) {
        return AEMBER_FILE_SYMBOLIC_LINK;
    }
    return AEMBER_FILE_OTHER;
}

/// @brief Stats a path on this machine.
static aember_status_t host_stat(aember_call_t *call, const char *path, aember_file_info_t *info) {
    (void)call;
    memset(info, 0, sizeof(*info));
    struct stat status;
    if (lstat(path, &status) != 0) {
        return errno == ENOENT || errno == ENOTDIR ? AEMBER_NOT_FOUND : AEMBER_FAILED;
    }
    info->kind = kind_of(status.st_mode);
    struct stat resolved;
    info->resolved_kind = stat(path, &resolved) == 0 ? kind_of(resolved.st_mode) : info->kind;
    info->size = (uint64_t)status.st_size;
    return AEMBER_OK;
}

/// @brief Reads a file on this machine.
static aember_status_t host_read(aember_call_t *call, const char *path, char **data, size_t *length) {
    (void)call;
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return errno == ENOENT || errno == ENOTDIR ? AEMBER_NOT_FOUND : AEMBER_FAILED;
    }
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    char chunk[4096];
    size_t read;
    while ((read = fread(chunk, 1, sizeof(chunk), file)) > 0) {
        aember_buffer_append(&buffer, chunk, read);
    }
    fclose(file);
    *length = buffer.length;
    *data = aember_buffer_take(&buffer);
    if (*data == NULL) {
        *data = copy_text("");
    }
    return AEMBER_OK;
}

/// @brief The name of a kind, for a listing.
static const char *kind_name(aember_file_kind_t kind) {
    switch (kind) {
    case AEMBER_FILE_REGULAR:
        return "file";
    case AEMBER_FILE_DIRECTORY:
        return "directory";
    case AEMBER_FILE_SYMBOLIC_LINK:
        return "symbolicLink";
    default:
        return "other";
    }
}

/// @brief Lists a folder on this machine.
static aember_status_t host_list(aember_call_t *call, const char *path, char **json) {
    DIR *folder = opendir(path);
    if (folder == NULL) {
        return errno == ENOENT || errno == ENOTDIR ? AEMBER_NOT_FOUND : AEMBER_FAILED;
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    struct dirent *entry;
    while ((entry = readdir(folder)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        char *child = aember_path_join(path, entry->d_name);
        aember_file_info_t info;
        aember_status_t status = host_stat(call, child, &info);
        free(child);
        if (status != AEMBER_OK) {
            continue;
        }
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "name", entry->d_name);
        aember_json_field_string(&writer, "kind", kind_name(info.kind));
        aember_json_field_string(&writer, "resolvedKind", kind_name(info.resolved_kind));
        aember_json_field_integer(&writer, "size", (int64_t)info.size);
        aember_json_field_integer(&writer, "modified", 0);
        aember_json_field_bool(&writer, "executable", false);
        aember_json_end_object(&writer);
    }
    closedir(folder);
    aember_json_end_array(&writer);
    size_t length = 0;
    const char *text = aember_json_writer_text(&writer, &length);
    *json = text != NULL ? aember_copy(text, length) : NULL;
    aember_json_writer_free(&writer);
    return *json != NULL ? AEMBER_OK : AEMBER_FAILED;
}

/// @brief Resolves a path on this machine.
static aember_status_t host_real_path(aember_call_t *call, const char *path, char **real) {
    (void)call;
    *real = realpath(path, NULL);
    return *real != NULL ? AEMBER_OK : AEMBER_NOT_FOUND;
}

/// @brief Gives the environment the test set.
static aember_status_t host_environment(aember_call_t *call, char **json) {
    (void)call;
    *json = copy_text(fake.environment);
    return AEMBER_OK;
}

/// @brief Finds the tools the test installed, in /fake/bin.
static aember_status_t host_find_executable(aember_call_t *call, const char *name, const char *const *also, char **path) {
    (void)call;
    for (size_t i = 0; i < MAX_ENTRIES; i++) {
        free(fake.also[i]);
        fake.also[i] = NULL;
    }
    for (size_t i = 0; also != NULL && also[i] != NULL && i + 1 < MAX_ENTRIES; i++) {
        fake.also[i] = copy_text(also[i]);
    }
    for (size_t i = 0; i < MAX_ENTRIES && fake.installed[i] != NULL; i++) {
        if (strcmp(fake.installed[i], name) == 0) {
            *path = aember_format("/fake/bin/%s", name);
            return AEMBER_OK;
        }
    }
    return AEMBER_NOT_FOUND;
}

/// @brief Answers a command from the table, keeping what it was given.
static aember_status_t host_run(aember_call_t *call, const aember_launch_t *launch, uint32_t timeout_ms, aember_run_result_t *result) {
    (void)call;
    fake.run_count++;
    aember_buffer_t command;
    aember_buffer_init(&command);
    aember_buffer_append_string(&command, launch->executable);
    for (size_t i = 0; launch->arguments != NULL && launch->arguments[i] != NULL; i++) {
        aember_buffer_appendf(&command, " %s", launch->arguments[i]);
    }
    free(fake.launch.command);
    free(fake.launch.directory);
    free(fake.launch.path_prefix);
    fake.launch.command = aember_buffer_take(&command);
    fake.launch.directory = copy_text(launch->directory);
    fake.launch.path_prefix = copy_text(launch->path_prefix != NULL ? launch->path_prefix[0] : NULL);
    fake.launch.error_output = launch->error_output;
    fake.launch.timeout_ms = timeout_ms;
    memset(result, 0, sizeof(*result));
    for (size_t i = 0; i < MAX_ENTRIES && fake.runs[i].command != NULL; i++) {
        const run_answer_t *answer = &fake.runs[i];
        if (strcmp(answer->command, fake.launch.command) == 0) {
            result->status = answer->status;
            result->timed_out = answer->timed_out;
            result->output = copy_text(answer->output != NULL ? answer->output : "");
            result->output_length = strlen(result->output);
            if (launch->error_output == AEMBER_ERROR_SEPARATE) {
                result->error_output = copy_text(answer->error != NULL ? answer->error : "");
                result->error_output_length = strlen(result->error_output);
            }
            return answer->timed_out ? AEMBER_TIMED_OUT : AEMBER_OK;
        }
    }
    return AEMBER_NOT_FOUND;
}

/// @brief Answers a URL from the table, keeping the URL.
static aember_status_t host_http_get(aember_call_t *call, const char *url, const char *accept, aember_http_response_t *response) {
    (void)call;
    free(fake.last_url);
    free(fake.last_accept);
    fake.last_url = copy_text(url);
    fake.last_accept = copy_text(accept);
    memset(response, 0, sizeof(*response));
    for (size_t i = 0; i < MAX_ENTRIES && fake.http[i].contains != NULL; i++) {
        http_answer_t *answer = &fake.http[i];
        if (strstr(url, answer->contains) != NULL) {
            answer->requests++;
            if (answer->result != AEMBER_OK) {
                return answer->result;
            }
            response->status = answer->status;
            response->body = copy_text(answer->body != NULL ? answer->body : "");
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

static aember_call_t the_call;

aember_call_t *test_host_call(const char *input) {
    free(fake.input);
    fake.input = copy_text(input != NULL ? input : "{}");
    the_call = (aember_call_t){.host = &host, .input = fake.input, .input_length = strlen(fake.input), .project_root = "/work"};
    return &the_call;
}

aember_json_t *test_host_invoke(aember_call_fn function, const char *input, aember_status_t *status) {
    free(fake.reply);
    fake.reply = NULL;
    aember_status_t result = function(test_host_call(input));
    if (status != NULL) {
        *status = result;
    }
    return fake.reply != NULL ? aember_json_parse(fake.reply, strlen(fake.reply)) : NULL;
}

// MARK: - Folders

char *temp_folder(void) {
    char *path = strdup("/tmp/typescript-pack-test-XXXXXX");
    if (path == NULL || mkdtemp(path) == NULL) {
        fprintf(stderr, "Can't make a temporary folder.\n");
        exit(2);
    }
    // The real path, as the host gives it (/tmp is a link on macOS)
    char *real = realpath(path, NULL);
    free(path);
    return real;
}

void temp_write(const char *root, const char *path, const char *text) {
    char *full = aember_path_join(root, path);
    for (char *slash = strchr(full + strlen(root) + 1, '/'); slash != NULL; slash = strchr(slash + 1, '/')) {
        *slash = '\0';
        mkdir(full, 0755);
        *slash = '/';
    }
    FILE *file = fopen(full, "wb");
    if (file == NULL) {
        fprintf(stderr, "Can't write %s.\n", full);
        exit(2);
    }
    fwrite(text, 1, strlen(text), file);
    fclose(file);
    free(full);
}

/// @brief Removes a folder's contents and the folder.
static void remove_tree(const char *path) {
    struct stat status;
    if (lstat(path, &status) != 0) {
        return;
    }
    if (S_ISDIR(status.st_mode)) {
        DIR *folder = opendir(path);
        struct dirent *entry;
        while (folder != NULL && (entry = readdir(folder)) != NULL) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
                continue;
            }
            char *child = aember_path_join(path, entry->d_name);
            remove_tree(child);
            free(child);
        }
        if (folder != NULL) {
            closedir(folder);
        }
        rmdir(path);
    } else {
        unlink(path);
    }
}

void temp_remove(char *root) {
    if (root != NULL && strncmp(root, "/", 1) == 0 && strstr(root, "typescript-pack-test-") != NULL) {
        remove_tree(root);
    }
    free(root);
}
