/**
    @file test_host.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    A host for the SDK's tests: loads a pack and makes every call.
    @details
    Implements the whole host table on POSIX, on the local disk: files,
    processes (posix_spawn, with pipes), settings in three scopes kept in
    memory, HTTP from a table of canned answers, and syntax nodes from a
    tree built by hand. It loads build/test_pack, checks the ABI and the
    descriptor's data, makes a project in a temporary folder, and calls
    every function of every contribution, checking each reply. It also
    loads build/old_pack, whose ABI it must refuse.

    Usage: test_host <test pack> <old pack>
*/

#define _GNU_SOURCE
#define _DARWIN_C_SOURCE

#include "aember_json.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

// Paths here are cut at PATH_MAX, which gcc warns may truncate: the tests'
// paths are short
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wformat-truncation"
#endif

// MARK: - Checks

static int checks;
static int failures;

#define CHECK(condition) check((condition), #condition, __FILE__, __LINE__)

/// @brief Counts a check, and reports it when it fails.
/// @param condition Whether it passed
/// @param text The condition's source
/// @param file The file
/// @param line The line
/// @return condition
static bool check(bool condition, const char *text, const char *file, int line) {
    checks++;
    if (!condition) {
        failures++;
        fprintf(stderr, "%s:%d: check failed: %s\n", file, line, text);
    }
    return condition;
}

// MARK: - Calls

/// @brief What the host keeps for one call
typedef struct call_state {
    char *reply;
    size_t reply_length;
    bool canceled;
    /// The progress lines it reported, newline-separated
    char output[1024];
    /// The text syntax nodes come from
    const char *text;
} call_state_t;

/// @brief Makes a call, keeping its reply.
/// @param call The call to fill in
/// @param state Its state
/// @param input The input
static void begin_call(aember_call_t *call, call_state_t *state, const char *input);

/// @brief The project's root for calls
static char project_root[PATH_MAX];

/// The host table, filled in by main()
static aember_host_t host;

static void begin_call(aember_call_t *call, call_state_t *state, const char *input) {
    memset(state, 0, sizeof(*state));
    call->host = &host;
    call->input = input;
    call->input_length = strlen(input);
    call->project_root = project_root;
    call->host_data = state;
}

/// @brief Calls a function and parses its reply.
/// @param function The function
/// @param input Its input
/// @param status Set to what it returned
/// @return The reply, parsed; NULL when there was none or it wasn't JSON
static aember_json_t *invoke(aember_call_fn function, const char *input, aember_status_t *status) {
    aember_call_t call;
    call_state_t state;
    begin_call(&call, &state, input);
    *status = function(&call);
    aember_json_t *reply = aember_json_parse(state.reply, state.reply_length);
    if (state.reply != NULL && reply == NULL) {
        fprintf(stderr, "reply isn't JSON: %.*s\n", (int)state.reply_length, state.reply);
    }
    free(state.reply);
    return reply;
}

/// @brief Calls a function that must succeed.
/// @param function The function
/// @param input Its input
/// @return The reply
static aember_json_t *invoke_ok(aember_call_fn function, const char *input) {
    aember_status_t status = AEMBER_FAILED;
    aember_json_t *reply = invoke(function, input, &status);
    CHECK(status == AEMBER_OK);
    return reply;
}

// MARK: - Host: Basics

static void host_release(void *pointer) {
    free(pointer);
}

static void host_reply(aember_call_t *call, const char *json, size_t length) {
    call_state_t *state = call->host_data;
    free(state->reply);
    state->reply = malloc(length + 1);
    memcpy(state->reply, json, length);
    state->reply[length] = '\0';
    state->reply_length = length;
}

/// The last line logged
static char last_log[256];

static void host_log(aember_call_t *call, aember_log_level_t level, const char *message) {
    (void)call;
    (void)level;
    snprintf(last_log, sizeof(last_log), "%s", message);
}

static void host_output(aember_call_t *call, const char *line) {
    call_state_t *state = call->host_data;
    size_t used = strlen(state->output);
    snprintf(state->output + used, sizeof(state->output) - used, "%s\n", line);
}

static bool host_canceled(aember_call_t *call) {
    call_state_t *state = call->host_data;
    return state->canceled;
}

/// @brief A copy of bytes, NUL-terminated.
/// @param bytes The bytes
/// @param length Their length
/// @return The copy, the caller's to free
static char *copy_bytes(const char *bytes, size_t length) {
    char *copy = malloc(length + 1);
    memcpy(copy, bytes, length);
    copy[length] = '\0';
    return copy;
}

/// @brief A path made absolute against the project's root.
/// @param call The call
/// @param path The path
/// @param out PATH_MAX bytes
/// @return out
static const char *absolute(aember_call_t *call, const char *path, char *out) {
    if (path[0] == '/' || call == NULL || call->project_root == NULL) {
        snprintf(out, PATH_MAX, "%s", path);
    } else {
        snprintf(out, PATH_MAX, "%s/%s", call->project_root, path);
    }
    return out;
}

/// @brief A status for errno.
/// @return The status
static aember_status_t status_for_errno(void) {
    switch (errno) {
        case ENOENT:
        case ENOTDIR:
            return AEMBER_NOT_FOUND;
        case EEXIST:
            return AEMBER_EXISTS;
        case EACCES:
        case EPERM:
            return AEMBER_DENIED;
        default:
            return AEMBER_FAILED;
    }
}

// MARK: - Host: Settings

/// @brief One setting in one scope
typedef struct setting {
    aember_scope_t scope;
    char key[64];
    char json[256];
} setting_t;

static setting_t settings[32];
static size_t setting_count;

static aember_status_t host_setting(aember_call_t *call, aember_scope_t scope, const char *key, char **json) {
    (void)call;
    *json = NULL;
    // Narrowest first: project, host, user
    static const aember_scope_t order[] = {AEMBER_SCOPE_PROJECT, AEMBER_SCOPE_HOST, AEMBER_SCOPE_USER};
    for (size_t step = 0; step < 3; step++) {
        if (scope != AEMBER_SCOPE_ANY && scope != order[step]) {
            continue;
        }
        for (size_t index = 0; index < setting_count; index++) {
            if (settings[index].scope == order[step] && strcmp(settings[index].key, key) == 0) {
                *json = copy_bytes(settings[index].json, strlen(settings[index].json));
                return AEMBER_OK;
            }
        }
    }
    return AEMBER_NOT_FOUND;
}

static aember_status_t host_set_setting(aember_call_t *call, aember_scope_t scope, const char *key, const char *json) {
    (void)call;
    if (scope == AEMBER_SCOPE_ANY) {
        return AEMBER_DENIED;
    }
    for (size_t index = 0; index < setting_count; index++) {
        if (settings[index].scope == scope && strcmp(settings[index].key, key) == 0) {
            if (json == NULL) {
                settings[index] = settings[--setting_count];
            } else {
                snprintf(settings[index].json, sizeof(settings[index].json), "%s", json);
            }
            return AEMBER_OK;
        }
    }
    if (json == NULL) {
        return AEMBER_OK;
    }
    if (setting_count == sizeof(settings) / sizeof(settings[0])) {
        return AEMBER_FAILED;
    }
    setting_t *setting = &settings[setting_count++];
    setting->scope = scope;
    snprintf(setting->key, sizeof(setting->key), "%s", key);
    snprintf(setting->json, sizeof(setting->json), "%s", json);
    return AEMBER_OK;
}

// MARK: - Host: Files

/// @brief The kind of a stat's mode.
/// @param mode The mode
/// @return The kind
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

static aember_status_t host_stat(aember_call_t *call, const char *path, aember_file_info_t *info) {
    char full[PATH_MAX];
    struct stat item;
    if (lstat(absolute(call, path, full), &item) != 0) {
        return status_for_errno();
    }
    memset(info, 0, sizeof(*info));
    info->kind = kind_of(item.st_mode);
    info->resolved_kind = info->kind;
    struct stat target = item;
    if (info->kind == AEMBER_FILE_SYMBOLIC_LINK) {
        if (stat(full, &target) == 0) {
            info->resolved_kind = kind_of(target.st_mode);
        } else {
            info->dangling = true;
        }
    }
    info->executable = (target.st_mode & 0111) != 0;
    info->size = (uint64_t)item.st_size;
    info->modified_ms = (int64_t)item.st_mtime * 1000;
    return AEMBER_OK;
}

static aember_status_t host_read(aember_call_t *call, const char *path, char **data, size_t *length) {
    char full[PATH_MAX];
    *data = NULL;
    *length = 0;
    FILE *file = fopen(absolute(call, path, full), "rb");
    if (file == NULL) {
        return status_for_errno();
    }
    size_t capacity = 4096;
    char *buffer = malloc(capacity + 1);
    size_t used = 0;
    size_t count = 0;
    while ((count = fread(buffer + used, 1, capacity - used, file)) > 0) {
        used += count;
        if (used == capacity) {
            capacity *= 2;
            buffer = realloc(buffer, capacity + 1);
        }
    }
    fclose(file);
    buffer[used] = '\0';
    *data = buffer;
    *length = used;
    return AEMBER_OK;
}

/// @brief The JSON name of a kind.
/// @param kind The kind
/// @return The name
static const char *kind_name(aember_file_kind_t kind) {
    static const char *const names[] = {"file", "directory", "symbolicLink", "other"};
    return names[kind];
}

static aember_status_t host_list(aember_call_t *call, const char *path, char **json) {
    char full[PATH_MAX];
    *json = NULL;
    DIR *directory = opendir(absolute(call, path, full));
    if (directory == NULL) {
        return status_for_errno();
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_array(&writer);
    struct dirent *entry = NULL;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        char item[PATH_MAX];
        snprintf(item, sizeof(item), "%s/%s", full, entry->d_name);
        aember_file_info_t info;
        if (host_stat(NULL, item, &info) != AEMBER_OK) {
            continue;
        }
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "name", entry->d_name);
        aember_json_field_string(&writer, "kind", kind_name(info.kind));
        aember_json_field_string(&writer, "resolvedKind", kind_name(info.resolved_kind));
        aember_json_field_integer(&writer, "size", (int64_t)info.size);
        aember_json_field_integer(&writer, "modified", info.modified_ms);
        aember_json_field_bool(&writer, "executable", info.executable);
        aember_json_end_object(&writer);
    }
    closedir(directory);
    aember_json_end_array(&writer);
    size_t length = 0;
    const char *text = aember_json_writer_text(&writer, &length);
    *json = copy_bytes(text, length);
    aember_json_writer_free(&writer);
    return AEMBER_OK;
}

/// @brief Makes a folder and those above it.
/// @param path The folder, absolute
/// @return AEMBER_OK, AEMBER_EXISTS, or another status
static aember_status_t make_directories(const char *path) {
    char partial[PATH_MAX];
    snprintf(partial, sizeof(partial), "%s", path);
    for (char *slash = strchr(partial + 1, '/'); slash != NULL; slash = strchr(slash + 1, '/')) {
        *slash = '\0';
        if (mkdir(partial, 0755) != 0 && errno != EEXIST) {
            return status_for_errno();
        }
        *slash = '/';
    }
    if (mkdir(partial, 0755) != 0) {
        if (errno != EEXIST) {
            return status_for_errno();
        }
        struct stat item;
        if (stat(partial, &item) != 0 || !S_ISDIR(item.st_mode)) {
            return AEMBER_EXISTS;
        }
    }
    return AEMBER_OK;
}

static aember_status_t host_write(aember_call_t *call, const char *path, const char *data, size_t length, uint32_t flags) {
    char full[PATH_MAX];
    absolute(call, path, full);
    if (flags & AEMBER_WRITE_CREATE_FOLDERS) {
        char folder[PATH_MAX];
        snprintf(folder, sizeof(folder), "%s", full);
        char *slash = strrchr(folder, '/');
        if (slash != NULL && slash != folder) {
            *slash = '\0';
            aember_status_t status = make_directories(folder);
            if (status != AEMBER_OK) {
                return status;
            }
        }
    }
    char target[PATH_MAX + 16];
    bool atomic = (flags & AEMBER_WRITE_ATOMIC) && !(flags & AEMBER_WRITE_EXCLUSIVE);
    snprintf(target, sizeof(target), atomic ? "%s.tmp-write" : "%s", full);
    int open_flags = O_WRONLY | O_CREAT | O_TRUNC;
    if (flags & AEMBER_WRITE_EXCLUSIVE) {
        open_flags |= O_EXCL;
    }
    int descriptor = open(target, open_flags, 0644);
    if (descriptor < 0) {
        return status_for_errno();
    }
    size_t written = 0;
    while (written < length) {
        ssize_t count = write(descriptor, data + written, length - written);
        if (count <= 0) {
            close(descriptor);
            return AEMBER_FAILED;
        }
        written += (size_t)count;
    }
    close(descriptor);
    if (atomic && rename(target, full) != 0) {
        return status_for_errno();
    }
    return AEMBER_OK;
}

static aember_status_t host_make_directory(aember_call_t *call, const char *path) {
    char full[PATH_MAX];
    return make_directories(absolute(call, path, full));
}

/// @brief Removes one item for nftw.
static int remove_item(const char *path, const struct stat *item, int flag, struct FTW *walk) {
    (void)item;
    (void)flag;
    (void)walk;
    return remove(path);
}

static aember_status_t host_remove(aember_call_t *call, const char *path) {
    char full[PATH_MAX];
    struct stat item;
    if (lstat(absolute(call, path, full), &item) != 0) {
        return status_for_errno();
    }
    if (nftw(full, remove_item, 16, FTW_DEPTH | FTW_PHYS) != 0) {
        return AEMBER_FAILED;
    }
    return AEMBER_OK;
}

static aember_status_t host_real_path(aember_call_t *call, const char *path, char **real) {
    char full[PATH_MAX];
    char resolved[PATH_MAX];
    *real = NULL;
    if (realpath(absolute(call, path, full), resolved) == NULL) {
        return status_for_errno();
    }
    *real = copy_bytes(resolved, strlen(resolved));
    return AEMBER_OK;
}

// MARK: - Host: Processes

static aember_status_t host_environment(aember_call_t *call, char **json) {
    (void)call;
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    for (char **variable = environ; *variable != NULL; variable++) {
        const char *equals = strchr(*variable, '=');
        if (equals == NULL) {
            continue;
        }
        char name[256];
        snprintf(name, sizeof(name), "%.*s", (int)(equals - *variable), *variable);
        aember_json_field_string(&writer, name, equals + 1);
    }
    aember_json_end_object(&writer);
    size_t length = 0;
    const char *text = aember_json_writer_text(&writer, &length);
    *json = copy_bytes(text, length);
    aember_json_writer_free(&writer);
    return AEMBER_OK;
}

/// @brief Whether a folder has an executable of a name.
/// @param folder The folder
/// @param name The name
/// @param out Set to its path when it has
/// @return Whether it has
static bool executable_in(const char *folder, const char *name, char *out) {
    snprintf(out, PATH_MAX, "%s/%s", folder, name);
    struct stat item;
    return stat(out, &item) == 0 && S_ISREG(item.st_mode) && (item.st_mode & 0111) != 0;
}

/// @brief Sorts folder names in descending order, for "*".
static int descending(const void *a, const void *b) {
    return strcmp(*(const char *const *)b, *(const char *const *)a);
}

/// @brief Looks for a program in a folder of find_executable's form.
/// @param folder The folder, with "~" and "*" unexpanded
/// @param name The program
/// @param out Set to its path when found
/// @return Whether it was found
static bool search_folder(const char *folder, const char *name, char *out) {
    char expanded[PATH_MAX];
    if (folder[0] == '~') {
        const char *home = getenv("HOME");
        snprintf(expanded, sizeof(expanded), "%s%s", home != NULL ? home : "", folder + 1);
    } else {
        snprintf(expanded, sizeof(expanded), "%s", folder);
    }
    char *star = strstr(expanded, "/*");
    if (star == NULL || (star[2] != '/' && star[2] != '\0')) {
        return executable_in(expanded, name, out);
    }
    // Every folder where the star is, newest version first
    *star = '\0';
    const char *rest = star + 2;
    DIR *directory = opendir(expanded);
    if (directory == NULL) {
        return false;
    }
    char *names[256];
    size_t count = 0;
    struct dirent *entry = NULL;
    while ((entry = readdir(directory)) != NULL && count < 256) {
        if (entry->d_name[0] != '.') {
            names[count++] = strdup(entry->d_name);
        }
    }
    closedir(directory);
    qsort(names, count, sizeof(char *), descending);
    bool found = false;
    for (size_t index = 0; index < count; index++) {
        char candidate[PATH_MAX];
        snprintf(candidate, sizeof(candidate), "%s/%s%s", expanded, names[index], rest);
        if (!found && search_folder(candidate, name, out)) {
            found = true;
        }
        free(names[index]);
    }
    return found;
}

static aember_status_t host_find_executable(aember_call_t *call, const char *name, const char *const *also, char **path) {
    (void)call;
    *path = NULL;
    char found[PATH_MAX];
    if (strchr(name, '/') != NULL) {
        struct stat item;
        if (stat(name, &item) == 0 && (item.st_mode & 0111) != 0) {
            *path = copy_bytes(name, strlen(name));
            return AEMBER_OK;
        }
        return AEMBER_NOT_FOUND;
    }
    const char *search = getenv("PATH");
    char *copy = strdup(search != NULL ? search : "/usr/bin:/bin");
    char *save = NULL;
    for (char *folder = strtok_r(copy, ":", &save); folder != NULL; folder = strtok_r(NULL, ":", &save)) {
        if (executable_in(folder, name, found)) {
            free(copy);
            *path = copy_bytes(found, strlen(found));
            return AEMBER_OK;
        }
    }
    free(copy);
    for (size_t index = 0; also != NULL && also[index] != NULL; index++) {
        if (search_folder(also[index], name, found)) {
            *path = copy_bytes(found, strlen(found));
            return AEMBER_OK;
        }
    }
    return AEMBER_NOT_FOUND;
}

struct aember_process {
    pid_t pid;
    int output;
    int error_output;
    int input;
    bool exited;
    int status;
    char buffer[4096];
    aember_call_t *call;
};

/// @brief Builds an environment: the host's, the launch's over it, and
/// its PATH prefix.
/// @param launch The launch
/// @return The variables, NULL-ended; each and the array the caller's
static char **launch_environment(const aember_launch_t *launch) {
    size_t count = 0;
    while (environ[count] != NULL) {
        count++;
    }
    size_t extra = 1;
    for (size_t index = 0; launch->environment != NULL && launch->environment[index] != NULL; index++) {
        extra++;
    }
    char **variables = calloc(count + extra + 1, sizeof(char *));
    size_t used = 0;
    for (size_t index = 0; index < count; index++) {
        variables[used++] = strdup(environ[index]);
    }
    for (size_t index = 0; launch->environment != NULL && launch->environment[index] != NULL; index++) {
        const char *variable = launch->environment[index];
        size_t name_length = strcspn(variable, "=");
        size_t found = used;
        for (size_t existing = 0; existing < used; existing++) {
            if (strncmp(variables[existing], variable, name_length + 1) == 0) {
                found = existing;
                break;
            }
        }
        if (found < used) {
            free(variables[found]);
        } else {
            used++;
        }
        variables[found] = strdup(variable);
    }
    if (launch->path_prefix != NULL && launch->path_prefix[0] != NULL) {
        for (size_t existing = 0; existing < used; existing++) {
            if (strncmp(variables[existing], "PATH=", 5) == 0) {
                char path[8192] = "PATH=";
                for (size_t index = 0; launch->path_prefix[index] != NULL; index++) {
                    strncat(path, launch->path_prefix[index], sizeof(path) - strlen(path) - 2);
                    strcat(path, ":");
                }
                strncat(path, variables[existing] + 5, sizeof(path) - strlen(path) - 1);
                free(variables[existing]);
                variables[existing] = strdup(path);
            }
        }
    }
    variables[used] = NULL;
    return variables;
}

static aember_status_t host_spawn(aember_call_t *call, const aember_launch_t *launch, aember_process_t **process) {
    *process = NULL;
    char *executable = NULL;
    if (host_find_executable(call, launch->executable, NULL, &executable) != AEMBER_OK) {
        return AEMBER_NOT_FOUND;
    }
    int output[2];
    int error_output[2] = {-1, -1};
    int input[2] = {-1, -1};
    if (pipe(output) != 0) {
        free(executable);
        return AEMBER_FAILED;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, output[1], 1);
    if (launch->error_output == AEMBER_ERROR_SEPARATE) {
        if (pipe(error_output) != 0) {
            free(executable);
            return AEMBER_FAILED;
        }
        posix_spawn_file_actions_adddup2(&actions, error_output[1], 2);
    } else if (launch->error_output == AEMBER_ERROR_MERGED) {
        posix_spawn_file_actions_adddup2(&actions, output[1], 2);
    } else {
        posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    }
    if (launch->input_pipe) {
        if (pipe(input) != 0) {
            free(executable);
            return AEMBER_FAILED;
        }
        posix_spawn_file_actions_adddup2(&actions, input[0], 0);
    } else {
        posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    }
    int pipes[] = {output[0], output[1], error_output[0], error_output[1], input[0], input[1]};
    for (size_t index = 0; index < 6; index++) {
        if (pipes[index] > 2) {
            posix_spawn_file_actions_addclose(&actions, pipes[index]);
        }
    }
    char directory[PATH_MAX];
    absolute(call, launch->directory != NULL ? launch->directory : ".", directory);
#if defined(__APPLE__) && defined(__MAC_26_0)
    posix_spawn_file_actions_addchdir(&actions, directory);
#else
    posix_spawn_file_actions_addchdir_np(&actions, directory);
#endif
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attributes, 0);
    size_t argument_count = 0;
    while (launch->arguments != NULL && launch->arguments[argument_count] != NULL) {
        argument_count++;
    }
    char **arguments = calloc(argument_count + 2, sizeof(char *));
    arguments[0] = (char *)launch->executable;
    for (size_t index = 0; index < argument_count; index++) {
        arguments[index + 1] = (char *)launch->arguments[index];
    }
    char **variables = launch_environment(launch);
    pid_t pid = 0;
    int result = posix_spawn(&pid, executable, &actions, &attributes, arguments, variables);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    for (size_t index = 0; variables[index] != NULL; index++) {
        free(variables[index]);
    }
    free(variables);
    free(arguments);
    free(executable);
    close(output[1]);
    if (error_output[1] >= 0) {
        close(error_output[1]);
    }
    if (input[0] >= 0) {
        close(input[0]);
    }
    if (result != 0) {
        close(output[0]);
        if (error_output[0] >= 0) {
            close(error_output[0]);
        }
        if (input[1] >= 0) {
            close(input[1]);
        }
        return AEMBER_FAILED;
    }
    aember_process_t *started = calloc(1, sizeof(aember_process_t));
    started->pid = pid;
    started->output = output[0];
    started->error_output = error_output[0];
    started->input = input[1];
    started->call = call;
    *process = started;
    return AEMBER_OK;
}

/// @brief Waits for a process's next event, or until a deadline.
/// @param process The process
/// @param event Set to the event
/// @param deadline_ms When to give up, in milliseconds of the monotonic
/// clock; 0 waits for ever
/// @return AEMBER_OK, AEMBER_TIMED_OUT, or AEMBER_CANCELED
static aember_status_t next_event(aember_process_t *process, aember_process_event_t *event, int64_t deadline_ms) {
    memset(event, 0, sizeof(*event));
    while (!process->exited) {
        if (process->call != NULL && host_canceled(process->call)) {
            return AEMBER_CANCELED;
        }
        struct pollfd descriptors[2];
        nfds_t count = 0;
        if (process->output >= 0) {
            descriptors[count++] = (struct pollfd){.fd = process->output, .events = POLLIN};
        }
        if (process->error_output >= 0) {
            descriptors[count++] = (struct pollfd){.fd = process->error_output, .events = POLLIN};
        }
        if (count == 0) {
            int status = 0;
            waitpid(process->pid, &status, 0);
            process->exited = true;
            process->status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            break;
        }
        int timeout = -1;
        if (deadline_ms > 0) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            int64_t remaining = deadline_ms - ((int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000);
            if (remaining <= 0) {
                return AEMBER_TIMED_OUT;
            }
            timeout = (int)remaining;
        }
        if (poll(descriptors, count, timeout) <= 0) {
            continue;
        }
        for (nfds_t index = 0; index < count; index++) {
            if (descriptors[index].revents == 0) {
                continue;
            }
            ssize_t length = read(descriptors[index].fd, process->buffer, sizeof(process->buffer));
            bool is_output = descriptors[index].fd == process->output;
            if (length <= 0) {
                close(descriptors[index].fd);
                if (is_output) {
                    process->output = -1;
                } else {
                    process->error_output = -1;
                }
                continue;
            }
            event->kind = is_output ? AEMBER_PROCESS_OUTPUT : AEMBER_PROCESS_ERROR_OUTPUT;
            event->data = process->buffer;
            event->length = (size_t)length;
            return AEMBER_OK;
        }
    }
    event->kind = AEMBER_PROCESS_EXITED;
    event->status = process->status;
    return AEMBER_OK;
}

static aember_status_t host_process_next(aember_process_t *process, aember_process_event_t *event) {
    return next_event(process, event, 0);
}

static void host_process_write(aember_process_t *process, const char *data, size_t length) {
    // The tests write little: a blocking write is enough here
    if (process->input < 0 || process->exited) {
        return;
    }
    size_t written = 0;
    while (written < length) {
        ssize_t count = write(process->input, data + written, length - written);
        if (count <= 0) {
            return;
        }
        written += (size_t)count;
    }
}

static void host_process_close_input(aember_process_t *process) {
    if (process->input >= 0) {
        close(process->input);
        process->input = -1;
    }
}

static void host_process_stop(aember_process_t *process, aember_stop_t how) {
    if (process->exited) {
        return;
    }
    int signals[] = {SIGTERM, SIGKILL, SIGINT};
    kill(-process->pid, signals[how]);
}

static void host_process_release(aember_process_t *process) {
    if (process == NULL) {
        return;
    }
    if (!process->exited) {
        kill(-process->pid, SIGKILL);
        waitpid(process->pid, NULL, 0);
    }
    host_process_close_input(process);
    if (process->output >= 0) {
        close(process->output);
    }
    if (process->error_output >= 0) {
        close(process->error_output);
    }
    free(process);
}

/// @brief Appends bytes to a growing buffer.
/// @param buffer The buffer
/// @param length Its length
/// @param data The bytes
/// @param count How many
static void append_bytes(char **buffer, size_t *length, const char *data, size_t count) {
    *buffer = realloc(*buffer, *length + count + 1);
    memcpy(*buffer + *length, data, count);
    *length += count;
    (*buffer)[*length] = '\0';
}

static aember_status_t host_run(aember_call_t *call, const aember_launch_t *launch, uint32_t timeout_ms, aember_run_result_t *result) {
    memset(result, 0, sizeof(*result));
    aember_launch_t without_input = *launch;
    without_input.input_pipe = false;
    aember_process_t *process = NULL;
    aember_status_t status = host_spawn(call, &without_input, &process);
    if (status != AEMBER_OK) {
        return status;
    }
    int64_t deadline = 0;
    if (timeout_ms > 0) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        deadline = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000 + timeout_ms;
    }
    result->output = calloc(1, 1);
    result->error_output = calloc(1, 1);
    aember_process_event_t event;
    while (true) {
        status = next_event(process, &event, deadline);
        if (status != AEMBER_OK) {
            break;
        }
        if (event.kind == AEMBER_PROCESS_EXITED) {
            result->status = event.status;
            break;
        }
        if (event.kind == AEMBER_PROCESS_OUTPUT) {
            append_bytes(&result->output, &result->output_length, event.data, event.length);
        } else {
            append_bytes(&result->error_output, &result->error_output_length, event.data, event.length);
        }
    }
    host_process_release(process);
    if (status == AEMBER_TIMED_OUT) {
        result->timed_out = true;
        return AEMBER_TIMED_OUT;
    }
    if (status != AEMBER_OK) {
        free(result->output);
        free(result->error_output);
        memset(result, 0, sizeof(*result));
    }
    return status;
}

// MARK: - Host: HTTP

/// @brief A canned answer
typedef struct canned {
    const char *url;
    int status;
    const char *body;
} canned_t;

static const canned_t canned_answers[] = {
    {"https://registry.test/packages/alpha", 200, "{\"compatible\":\"1.3.0\",\"latest\":\"2.0.0\",\"advisory\":\"TEST-0001\"}"},
    {"https://registry.test/packages/delta", 200, "{\"latest\":\"0.9.0\"}"},
    {"https://registry.test/search?q=alp", 200, "{\"results\":[{\"name\":\"alpha\",\"location\":\"alpha\",\"summary\":\"The first\",\"latestVersion\":\"2.0.0\"}],\"listDate\":null,\"listNotice\":null}"},
    {"https://registry.test/search?q=private", 403, ""},
    {"https://registry.test/details/alpha", 200, "{\"summary\":\"The first\",\"versions\":[\"2.0.0\",\"1.3.0\",\"1.2.0\"],\"products\":[]}"},
};

/// The last Accept header asked for
static char last_accept[128];

static aember_status_t host_http_get(aember_call_t *call, const char *url, const char *accept, aember_http_response_t *response) {
    (void)call;
    memset(response, 0, sizeof(*response));
    snprintf(last_accept, sizeof(last_accept), "%s", accept != NULL ? accept : "application/json");
    for (size_t index = 0; index < sizeof(canned_answers) / sizeof(canned_answers[0]); index++) {
        if (strcmp(canned_answers[index].url, url) == 0) {
            response->status = canned_answers[index].status;
            response->body = copy_bytes(canned_answers[index].body, strlen(canned_answers[index].body));
            response->body_length = strlen(canned_answers[index].body);
            return AEMBER_OK;
        }
    }
    // An unknown host is offline
    if (strncmp(url, "https://registry.test/", 22) != 0) {
        return AEMBER_FAILED;
    }
    response->status = 404;
    response->body = copy_bytes("", 0);
    return AEMBER_OK;
}

// MARK: - Host: Syntax Nodes

/// @brief A syntax node of a tree built by hand
typedef struct fake_node {
    const char *type;
    uint32_t start;
    uint32_t end;
    /// The field this node is in, in its parent
    const char *field;
    const struct fake_node *children;
    uint32_t child_count;
} fake_node_t;

/// @brief The fake node an aember_node_t holds.
static const fake_node_t *fake(aember_node_t node) {
    return (const fake_node_t *)(uintptr_t)node.opaque[0];
}

/// @brief An aember_node_t holding a fake node.
static aember_node_t wrap(const fake_node_t *node) {
    aember_node_t wrapped = {{(uint64_t)(uintptr_t)node, 0, 0, 0}};
    return wrapped;
}

static const char *host_node_type(aember_call_t *call, aember_node_t node) {
    (void)call;
    return fake(node)->type;
}

static void host_node_range(aember_call_t *call, aember_node_t node, uint32_t *start, uint32_t *end) {
    (void)call;
    *start = fake(node)->start;
    *end = fake(node)->end;
}

static uint32_t host_node_child_count(aember_call_t *call, aember_node_t node) {
    (void)call;
    return fake(node)->child_count;
}

static aember_node_t host_node_child(aember_call_t *call, aember_node_t node, uint32_t index) {
    (void)call;
    return wrap(&fake(node)->children[index]);
}

static const char *host_node_field_name(aember_call_t *call, aember_node_t node, uint32_t index) {
    (void)call;
    return fake(node)->children[index].field;
}

// MARK: - Fixtures

/// @brief Writes a file in the project, making its folders.
/// @param name The path, relative to the root
/// @param text Its text
static void fixture(const char *name, const char *text) {
    char full[PATH_MAX];
    snprintf(full, sizeof(full), "%s/%s", project_root, name);
    CHECK(host_write(NULL, full, text, strlen(text), AEMBER_WRITE_CREATE_FOLDERS | AEMBER_WRITE_ATOMIC) == AEMBER_OK);
}

/// @brief Whether a reply's string member is a text.
/// @param object The reply
/// @param key The member
/// @param text The text
/// @return Whether it is
static bool has_string(const aember_json_t *object, const char *key, const char *text) {
    const char *value = aember_json_get_string(object, key);
    if (value == NULL || strcmp(value, text) != 0) {
        fprintf(stderr, "  %s is %s, not %s\n", key, value != NULL ? value : "(missing)", text);
        return false;
    }
    return true;
}

// MARK: - Tests

/// @brief Checks the descriptor's data.
/// @param pack The descriptor
static void test_descriptor(const aember_pack_t *pack) {
    CHECK(aember_pack_abi_compatible(pack->abi_major, pack->abi_minor, AEMBER_PACK_ABI_MAJOR, AEMBER_PACK_ABI_MINOR));
    CHECK(strcmp(pack->id, "test") == 0);
    CHECK(strcmp(pack->name.english, "Test") == 0);
    CHECK(strcmp(pack->version, "1.2.3") == 0);
    CHECK(strcmp(pack->summary.translations[0].key, "de") == 0);
    CHECK(pack->homepage != NULL);

    const aember_language_t *language = pack->languages[0];
    CHECK(pack->languages[1] == NULL);
    CHECK(strcmp(language->id, "testlang") == 0);
    CHECK(strcmp(language->display_name.translations[1].key, "pt-BR") == 0);
    CHECK(strcmp(language->extensions[1], "tlx") == 0 && language->extensions[2] == NULL);
    CHECK(strcmp(language->file_names[0], "Testfile") == 0);
    CHECK(strcmp(language->file_name_prefixes[0], "Testfile.") == 0);
    CHECK(strcmp(language->shebang_interpreters[0], "testlang") == 0);
    CHECK(strcmp(language->lsp_language_ids_by_extension[0].value, "testlang-extended") == 0);
    CHECK(strcmp(language->block_comment_end, "]#") == 0);
    CHECK(language->grammar != NULL && *(const int *)language->grammar() == 42);
    CHECK(language->grammar_abi == 15);
    CHECK(language->queries.highlights != NULL && language->queries.injections == NULL);
    const aember_code_graph_t *graph = language->code_graph;
    CHECK(graph->symbols[1].kind == AEMBER_SYMBOL_CLASS && graph->symbols[3].node_type == NULL);
    CHECK(graph->kind_keywords[1].kind == AEMBER_SYMBOL_ENUM);
    CHECK(strcmp(graph->name_fields[0].value, "type") == 0);
    CHECK(strcmp(graph->first_declarators[1].value, "var_declaration") == 0);
    CHECK(strcmp(graph->call_node_types[0], "call") == 0);

    const aember_language_server_t *server = pack->language_servers[0];
    CHECK(strcmp(server->name, "test-ls") == 0 && server->priority == 10);
    CHECK(server->restart_triggers == (AEMBER_RESTART_COMPILATION_DATABASE | AEMBER_RESTART_BUILD_SERVER));
    aember_json_t *options = aember_json_parse(server->initialization_options, strlen(server->initialization_options));
    CHECK(aember_json_bool(aember_json_get(options, "verbose"), false));
    aember_json_free(options);
    CHECK(strcmp(server->tool, "test-ls") == 0);

    const aember_tool_t *tool = pack->tools[0];
    CHECK(pack->tools[1] == NULL);
    CHECK(strcmp(tool->id, "test-ls") == 0 && tool->kind == AEMBER_TOOL_MANAGED && tool->source == AEMBER_SOURCE_RELEASE);
    CHECK(strcmp(tool->version, "4.5.6") == 0 && strcmp(tool->path_setting, "testLsPath") == 0);
    CHECK(strcmp(tool->project_paths[0], "node_modules/.bin") == 0 && tool->project_paths[1] == NULL);
    CHECK(strcmp(tool->releases[0]->platform, "macos") == 0 && strcmp(tool->releases[0]->executable, "test-ls/bin/test-ls") == 0);
    CHECK(tool->releases[1]->executable == NULL && tool->releases[2] == NULL);
    CHECK(strcmp(tool->guidance[0]->manager, "brew") == 0 && strcmp(tool->guidance[1]->manager, "any") == 0);

    CHECK(pack->build_systems[0]->priority == 50);
    const aember_package_backend_t *backend = pack->package_backends[0];
    CHECK(strcmp(backend->package_file_names[1], "test.lock") == 0);
    CHECK(backend->bare_version_is_exact && backend->add_style == AEMBER_ADD_REQUIREMENT);
    CHECK(strcmp(pack->output_parsers[0]->id, "testout") == 0);
    CHECK(strcmp(pack->report_readers[0]->id, "testreport") == 0);
}

/// @brief Activates the pack, with settings in every scope.
/// @param pack The descriptor
static void test_activate(const aember_pack_t *pack) {
    CHECK(host_set_setting(NULL, AEMBER_SCOPE_USER, "greeting", "\"from the user\"") == AEMBER_OK);
    CHECK(host_set_setting(NULL, AEMBER_SCOPE_HOST, "greeting", "\"from the host\"") == AEMBER_OK);
    aember_json_t *reply = invoke_ok(pack->activate, "{}");
    CHECK(aember_json_is_null(reply));
    aember_json_free(reply);
    CHECK(strcmp(last_log, "greeting: from the host") == 0);
    // The narrowest scope wins
    CHECK(host_set_setting(NULL, AEMBER_SCOPE_PROJECT, "greeting", "\"from the project\"") == AEMBER_OK);
    reply = invoke_ok(pack->activate, "{}");
    aember_json_free(reply);
    CHECK(strcmp(last_log, "greeting: from the project") == 0);
    char *value = NULL;
    CHECK(host_setting(NULL, AEMBER_SCOPE_USER, "activated", &value) == AEMBER_OK && strcmp(value, "true") == 0);
    free(value);
    CHECK(host_setting(NULL, AEMBER_SCOPE_PROJECT, "activated", &value) == AEMBER_NOT_FOUND && value == NULL);
    CHECK(host_set_setting(NULL, AEMBER_SCOPE_ANY, "activated", "1") == AEMBER_DENIED);
}

/// @brief Calls the language server's hooks.
/// @param server The server
static void test_language_server(const aember_language_server_t *server) {
    aember_json_t *reply = invoke_ok(server->locate, "{}");
    const char *path = aember_json_string(reply);
    CHECK(path != NULL && strstr(path, "/sh") != NULL);
    char input[PATH_MAX + 32];
    snprintf(input, sizeof(input), "{\"path\":\"%s\"}", path != NULL ? path : "");
    aember_json_t *accepted = invoke_ok(server->accepts, input);
    CHECK(aember_json_bool(accepted, false));
    aember_json_free(accepted);
    aember_json_free(reply);
    accepted = invoke_ok(server->accepts, "{\"path\":\"build.test\"}");
    CHECK(aember_json_type(accepted) == AEMBER_JSON_BOOL && !aember_json_bool(accepted, true));
    aember_json_free(accepted);

    reply = invoke_ok(server->project_arguments, "{\"arguments\":[\"--stdio\"]}");
    CHECK(aember_json_count(reply) == 2);
    CHECK(strcmp(aember_json_string(aember_json_at(reply, 0)), "--stdio") == 0);
    CHECK(strncmp(aember_json_string(aember_json_at(reply, 1)), "--root=/", 8) == 0);
    aember_json_free(reply);

    reply = invoke_ok(server->prepare, "{}");
    CHECK(aember_json_is_null(reply));
    aember_json_free(reply);
    aember_file_info_t info;
    aember_call_t call;
    call_state_t state;
    begin_call(&call, &state, "{}");
    CHECK(host_stat(&call, ".aember/test-ls/prepared", &info) == AEMBER_OK && info.kind == AEMBER_FILE_REGULAR && info.size == 4);
}

/// @brief Detects the build system and asks for its commands and
/// compilation database.
/// @param system The build system
static void test_build_system(const aember_build_system_t *system) {
    aember_json_t *reply = invoke_ok(system->detect, "{}");
    CHECK(aember_json_is_null(reply));
    aember_json_free(reply);

    fixture("build.test", "everything\nignored\n");
    aember_json_t *detected = invoke_ok(system->detect, "{}");
    CHECK(has_string(detected, "id", "testbuild"));
    CHECK(has_string(aember_json_get(detected, "state"), "target", "everything"));
    CHECK(strcmp(aember_json_string(aember_json_at(aember_json_get(detected, "buildFiles"), 0)), "build.test") == 0);
    // Detecting twice gives the same system
    aember_json_t *again = invoke_ok(system->detect, "{}");
    CHECK(aember_json_equal(detected, again));
    aember_json_free(again);

    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "system");
    aember_json_value(&writer, detected);
    aember_json_field_string(&writer, "action", "build");
    aember_json_key(&writer, "config");
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "configuration", "release");
    aember_json_end_object(&writer);
    aember_json_key(&writer, "filter");
    aember_json_null_value(&writer);
    aember_json_field_string(&writer, "outputDirectory", "/tmp/out");
    aember_json_key(&writer, "tools");
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "make", "/opt/fake/make");
    aember_json_end_object(&writer);
    aember_json_end_object(&writer);
    reply = invoke_ok(system->command, aember_json_writer_text(&writer, NULL));
    aember_json_writer_free(&writer);
    const aember_json_t *step = aember_json_at(aember_json_get(reply, "steps"), 0);
    CHECK(has_string(step, "executable", "/opt/fake/make"));
    CHECK(strcmp(aember_json_string(aember_json_at(aember_json_get(step, "arguments"), 1)), "CONFIG=release") == 0);
    CHECK(has_string(reply, "environment", "testbuild"));
    CHECK(aember_json_type(aember_json_get(reply, "report")) == AEMBER_JSON_NULL);
    aember_json_free(reply);

    reply = invoke_ok(system->command, "{\"action\":\"test\",\"filter\":\"Suite/one\",\"outputDirectory\":\"/tmp/out\"}");
    CHECK(has_string(aember_json_get(reply, "report"), "path", "/tmp/out/report.json"));
    CHECK(has_string(aember_json_get(reply, "report"), "format", "testreport"));
    CHECK(strcmp(aember_json_string(aember_json_at(aember_json_get(aember_json_at(aember_json_get(reply, "steps"), 0), "arguments"), 1)), "Suite/one") == 0);
    aember_json_free(reply);

    aember_status_t status = AEMBER_OK;
    reply = invoke(system->command, "{\"action\":\"test\",\"filter\":\"Suite/*\"}", &status);
    CHECK(status == AEMBER_FAILED && has_string(reply, "error", "badFilter"));
    CHECK(aember_json_get_string(reply, "message") != NULL);
    aember_json_free(reply);
    reply = invoke(system->command, "{\"action\":\"deploy\"}", &status);
    CHECK(status == AEMBER_FAILED && has_string(reply, "error", "unsupported"));
    aember_json_free(reply);

    // The compilation database, and its progress lines
    aember_call_t call;
    call_state_t state;
    begin_call(&call, &state, "{\"tools\":{}}");
    CHECK(system->compilation_database(&call) == AEMBER_OK);
    CHECK(strcmp(state.output, "Listing sources\nWriting compile_commands.json\n") == 0);
    reply = aember_json_parse(state.reply, state.reply_length);
    free(state.reply);
    CHECK(has_string(reply, "kind", "generated"));
    const char *path = aember_json_get_string(reply, "path");
    char *data = NULL;
    size_t length = 0;
    CHECK(path != NULL && host_read(NULL, path, &data, &length) == AEMBER_OK);
    aember_json_t *database = aember_json_parse(data, length);
    CHECK(aember_json_count(database) == 2);
    CHECK(has_string(aember_json_at(database, 1), "file", "lib.tl"));
    CHECK(has_string(aember_json_at(database, 0), "directory", project_root));
    aember_json_free(database);
    free(data);
    aember_json_free(reply);

    // A canceled call stops before it starts anything
    begin_call(&call, &state, "{}");
    state.canceled = true;
    CHECK(system->compilation_database(&call) == AEMBER_CANCELED);
    reply = aember_json_parse(state.reply, state.reply_length);
    CHECK(has_string(reply, "error", "canceled"));
    aember_json_free(reply);
    free(state.reply);
    aember_json_free(detected);
}

/// @brief Reads the package graph, makes every change, checks and
/// searches.
/// @param backend The package manager
static void test_package_backend(const aember_package_backend_t *backend) {
    char input[PATH_MAX + 64];
    snprintf(input, sizeof(input), "{\"folder\":\"%s\"}", project_root);
    aember_json_t *reply = invoke_ok(backend->manifest, input);
    CHECK(aember_json_is_null(reply));
    aember_json_free(reply);

    fixture("test.pkg", "name root\ndep alpha ^1.0\ndev beta path:../beta\nbuild gamma\n");
    fixture("test.lock", "alpha 1.2.0 delta\ndelta 0.4.0\n");
    reply = invoke_ok(backend->manifest, input);
    char manifest[PATH_MAX];
    snprintf(manifest, sizeof(manifest), "%s", aember_json_string(reply) != NULL ? aember_json_string(reply) : "");
    CHECK(strstr(manifest, "/test.pkg") != NULL);
    aember_json_free(reply);
    char with_manifest[PATH_MAX + 64];
    snprintf(with_manifest, sizeof(with_manifest), "{\"manifest\":\"%s\"}", manifest);

    reply = invoke_ok(backend->lockfiles, with_manifest);
    CHECK(aember_json_count(reply) == 1 && strstr(aember_json_string(aember_json_at(reply, 0)), "/test.lock") != NULL);
    aember_json_free(reply);
    reply = invoke_ok(backend->find_tool, with_manifest);
    CHECK(aember_json_string(reply) != NULL);
    aember_json_free(reply);

    aember_json_t *graph = invoke_ok(backend->read_graph, with_manifest);
    CHECK(has_string(graph, "rootName", "root"));
    CHECK(aember_json_bool(aember_json_get(graph, "isResolved"), false));
    const aember_json_t *dependencies = aember_json_get(graph, "dependencies");
    CHECK(aember_json_count(dependencies) == 3);
    CHECK(has_string(aember_json_get(aember_json_at(dependencies, 0), "rule"), "value", "^1.0"));
    CHECK(has_string(aember_json_get(aember_json_at(dependencies, 1), "rule"), "type", "path"));
    CHECK(has_string(aember_json_at(dependencies, 1), "kind", "dev"));
    CHECK(aember_json_is_null(aember_json_get(aember_json_at(dependencies, 2), "rule")));
    const aember_json_t *packages = aember_json_get(graph, "packages");
    CHECK(aember_json_count(packages) == 2);
    CHECK(has_string(aember_json_at(packages, 0), "version", "1.2.0"));
    CHECK(strcmp(aember_json_string(aember_json_at(aember_json_get(aember_json_at(packages, 0), "dependencies"), 0)), "delta") == 0);

    const char *text = "name root\ndep alpha ^1.0\ndev beta path:../beta\nbuild gamma\n";
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "manifest", manifest);
    aember_json_key(&writer, "dependency");
    aember_json_value(&writer, aember_json_at(dependencies, 1));
    aember_json_field_string(&writer, "manifestText", text);
    aember_json_end_object(&writer);
    reply = invoke_ok(backend->declaration_line, aember_json_writer_text(&writer, NULL));
    aember_json_writer_free(&writer);
    CHECK(aember_json_integer(reply, 0) == 3);
    aember_json_free(reply);

    // Every change
    static const char *const changes[] = {
        "{\"type\":\"add\",\"spec\":{\"name\":\"epsilon\",\"rule\":{\"type\":\"requirement\",\"value\":\"^2\"},\"products\":[]},\"kind\":\"normal\"}",
        "{\"type\":\"remove\",\"name\":\"beta\",\"kind\":\"dev\"}",
        "{\"type\":\"update\",\"names\":[\"alpha\"]}",
        "{\"type\":\"changeRule\",\"name\":\"alpha\",\"kind\":\"normal\",\"rule\":{\"type\":\"requirement\",\"value\":\"^1.3\"}}",
        "{\"type\":\"resolve\"}",
        "{\"type\":\"add\",\"spec\":{\"name\":\"--force\"},\"kind\":\"normal\"}",
        "{\"type\":\"remove\",\"name\":\"zeta\",\"kind\":\"normal\"}",
    };
    aember_json_t *commands[7];
    aember_status_t statuses[7];
    for (size_t index = 0; index < 7; index++) {
        aember_json_writer_init(&writer);
        aember_json_begin_object(&writer);
        aember_json_field_string(&writer, "manifest", manifest);
        aember_json_key(&writer, "change");
        aember_json_t *change = aember_json_parse(changes[index], strlen(changes[index]));
        aember_json_value(&writer, change);
        aember_json_free(change);
        aember_json_key(&writer, "graph");
        aember_json_value(&writer, graph);
        aember_json_field_string(&writer, "manifestText", text);
        aember_json_key(&writer, "member");
        aember_json_null_value(&writer);
        aember_json_end_object(&writer);
        commands[index] = invoke(backend->command, aember_json_writer_text(&writer, NULL), &statuses[index]);
        aember_json_writer_free(&writer);
    }
    CHECK(statuses[0] == AEMBER_OK && aember_json_is_null(aember_json_get(commands[0], "manifestText")));
    CHECK(strcmp(aember_json_string(aember_json_at(aember_json_get(aember_json_at(aember_json_get(commands[0], "steps"), 0), "arguments"), 2)), "^2") == 0);
    CHECK(statuses[1] == AEMBER_OK && has_string(commands[1], "manifestText", "name root\ndep alpha ^1.0\nbuild gamma\n"));
    CHECK(statuses[2] == AEMBER_OK && aember_json_count(aember_json_get(aember_json_at(aember_json_get(commands[2], "steps"), 0), "arguments")) == 2);
    CHECK(statuses[3] == AEMBER_OK && has_string(commands[3], "manifestText", "name root\ndep alpha ^1.3\ndev beta path:../beta\nbuild gamma\n"));
    CHECK(statuses[4] == AEMBER_OK);
    CHECK(statuses[5] == AEMBER_FAILED && has_string(commands[5], "error", "invalidArgument"));
    CHECK(statuses[6] == AEMBER_FAILED && has_string(commands[6], "error", "notWrittenLiterally"));
    for (size_t index = 0; index < 7; index++) {
        aember_json_free(commands[index]);
    }

    // The check, with one package the registry doesn't know
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "manifest", manifest);
    aember_json_key(&writer, "graph");
    aember_json_value(&writer, graph);
    aember_json_end_object(&writer);
    reply = invoke_ok(backend->check, aember_json_writer_text(&writer, NULL));
    aember_json_writer_free(&writer);
    const aember_json_t *updates = aember_json_get(reply, "updates");
    CHECK(aember_json_count(updates) == 2);
    CHECK(has_string(aember_json_at(updates, 0), "compatible", "1.3.0") && has_string(aember_json_at(updates, 0), "latest", "2.0.0"));
    CHECK(aember_json_get(aember_json_at(updates, 1), "compatible") == NULL);
    CHECK(has_string(aember_json_at(aember_json_get(reply, "advisories"), 0), "identifier", "TEST-0001"));
    CHECK(aember_json_count(aember_json_get(reply, "problems")) == 0);
    CHECK(strcmp(last_accept, "application/json") == 0);
    aember_json_free(reply);
    aember_json_free(graph);

    reply = invoke_ok(backend->add_sources, input);
    CHECK(aember_json_count(reply) == 2 && aember_json_bool(aember_json_get(aember_json_at(reply, 0), "searchable"), false));
    aember_json_free(reply);
    reply = invoke_ok(backend->search, "{\"source\":\"search\",\"query\":\"alp\"}");
    const aember_json_t *result = aember_json_at(aember_json_get(reply, "results"), 0);
    CHECK(has_string(result, "location", "alpha"));
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "source", "search");
    aember_json_key(&writer, "result");
    aember_json_value(&writer, result);
    aember_json_end_object(&writer);
    aember_json_free(reply);
    reply = invoke_ok(backend->search_details, aember_json_writer_text(&writer, NULL));
    aember_json_writer_free(&writer);
    CHECK(aember_json_count(aember_json_get(reply, "versions")) == 3);
    aember_json_free(reply);
    aember_status_t status = AEMBER_OK;
    reply = invoke(backend->search, "{\"source\":\"search\",\"query\":\"private\"}", &status);
    CHECK(status == AEMBER_FAILED && has_string(reply, "error", "status") && aember_json_integer(aember_json_get(reply, "status"), 0) == 403);
    aember_json_free(reply);

    reply = invoke_ok(backend->identity, "{\"location\":\"https://example.com/Owner/Kit.git\"}");
    CHECK(strcmp(aember_json_string(reply), "kit") == 0);
    aember_json_free(reply);
}

/// @brief Feeds the output parser a run's lines.
/// @param parser The parser
static void test_output_parser(const aember_output_parser_t *parser) {
    aember_call_t call;
    call_state_t state;
    begin_call(&call, &state, "{}");
    void *instance = parser->create(&call);
    CHECK(instance != NULL);
    static const char *const lines[] = {
        "E src/main.tl:12: unknown name",
        "N declared here",
        "W deprecated call",
        "  at src/lib.tl:4:7",
        "TEST Suite/one passed 0.25",
        "BEGIN Suite/two",
        "expected 1",
        "END",
        "compiling...",
        "BEGIN Suite/three",
        "never ends",
    };
    static const char *const expected_ops[] = {"add", "noteToLast", "add", "placeLast", "test", "test", "appendToMessage", NULL, NULL, "test", "appendToMessage"};
    static const bool expected_taken[] = {true, true, true, true, true, true, true, true, false, true, true};
    static const bool expected_block[] = {false, false, false, false, false, true, true, false, false, true, true};
    for (size_t index = 0; index < sizeof(lines) / sizeof(lines[0]); index++) {
        begin_call(&call, &state, lines[index]);
        CHECK(parser->read(&call, instance) == AEMBER_OK);
        aember_json_t *reply = aember_json_parse(state.reply, state.reply_length);
        free(state.reply);
        CHECK(aember_json_bool(aember_json_get(reply, "taken"), !expected_taken[index]) == expected_taken[index]);
        CHECK(aember_json_bool(aember_json_get(reply, "readingBlock"), !expected_block[index]) == expected_block[index]);
        const aember_json_t *records = aember_json_get(reply, "records");
        if (expected_ops[index] == NULL) {
            CHECK(aember_json_count(records) == 0);
        } else {
            CHECK(has_string(aember_json_at(records, 0), "op", expected_ops[index]));
        }
        if (index == 0) {
            const aember_json_t *diagnostic = aember_json_get(aember_json_at(records, 0), "diagnostic");
            CHECK(has_string(diagnostic, "path", "src/main.tl") && aember_json_integer(aember_json_get(diagnostic, "line"), 0) == 12);
            CHECK(has_string(diagnostic, "message", "unknown name") && has_string(diagnostic, "severity", "error"));
        }
        if (index == 3) {
            CHECK(aember_json_integer(aember_json_get(aember_json_at(records, 0), "column"), 0) == 7);
        }
        if (index == 4) {
            const aember_json_t *test = aember_json_get(aember_json_at(records, 0), "result");
            CHECK(has_string(test, "outcome", "passed") && aember_json_number(aember_json_get(test, "duration"), 0) == 0.25);
        }
        aember_json_free(reply);
    }
    begin_call(&call, &state, "{}");
    CHECK(parser->finish(&call, instance) == AEMBER_OK);
    aember_json_t *reply = aember_json_parse(state.reply, state.reply_length);
    free(state.reply);
    const aember_json_t *test = aember_json_get(aember_json_at(aember_json_get(reply, "records"), 0), "result");
    CHECK(has_string(test, "name", "Suite/three") && has_string(test, "outcome", "failed"));
    aember_json_free(reply);
    parser->destroy(instance);
}

/// @brief Reads a report, and one that isn't there.
/// @param reader The reader
static void test_report_reader(const aember_report_reader_t *reader) {
    fixture("out/report.json", "{\"tests\":[{\"name\":\"Suite/one\",\"outcome\":\"passed\"},{\"name\":\"Suite/two\",\"outcome\":\"failed\",\"message\":\"expected 1\"}]}");
    aember_json_t *reply = invoke_ok(reader->read, "{\"path\":\"out/report.json\"}");
    CHECK(aember_json_type(aember_json_get(reply, "diagnostics")) == AEMBER_JSON_NULL && aember_json_get(reply, "diagnostics") != NULL);
    CHECK(aember_json_count(aember_json_get(reply, "tests")) == 2);
    CHECK(has_string(aember_json_at(aember_json_get(reply, "tests"), 1), "message", "expected 1"));
    aember_json_free(reply);
    reply = invoke_ok(reader->read, "{\"path\":\"out/missing.json\"}");
    CHECK(aember_json_is_null(reply));
    aember_json_free(reply);
}

/// @brief Reads calls by their labels, through hand-built nodes.
/// @param graph The language's code graph rules
static void test_call_shapes(const aember_code_graph_t *graph) {
    // file(at: url, in: folder) { inner() }
    const char *text = "file(at: url, in: folder) { inner() }";
    static const fake_node_t inner_children[] = {{"identifier", 28, 33, NULL, NULL, 0}};
    const fake_node_t children[] = {
        {"identifier", 0, 4, NULL, NULL, 0},
        {"label", 5, 7, "label", NULL, 0},
        {"expression", 9, 12, "value", NULL, 0},
        {"label", 14, 16, "label", NULL, 0},
        {"expression", 18, 24, "value", NULL, 0},
        {"call", 28, 35, NULL, inner_children, 1},
    };
    const fake_node_t call_node = {"call", 0, 37, NULL, children, 6};
    aember_call_t call;
    call_state_t state;
    begin_call(&call, &state, text);
    CHECK(graph->call_shape(&call, wrap(&call_node)) == AEMBER_OK);
    aember_json_t *reply = aember_json_parse(state.reply, state.reply_length);
    free(state.reply);
    CHECK(has_string(reply, "name", "file") && has_string(reply, "shape", "at:in:"));
    const aember_json_t *locations = aember_json_get(reply, "labelLocations");
    CHECK(aember_json_count(locations) == 3 && aember_json_integer(aember_json_at(locations, 2), 0) == 14);
    const aember_json_t *folded = aember_json_at(aember_json_get(reply, "foldedCalls"), 0);
    CHECK(aember_json_integer(aember_json_at(folded, 0), 0) == 28 && aember_json_integer(aember_json_at(folded, 1), 0) == 35);
    aember_json_free(reply);

    // Not a call to a name
    const fake_node_t subscript_children[] = {{"subscript", 0, 3, NULL, NULL, 0}};
    const fake_node_t subscript = {"call", 0, 5, NULL, subscript_children, 1};
    begin_call(&call, &state, "a[0]()");
    CHECK(graph->call_shape(&call, wrap(&subscript)) == AEMBER_OK);
    CHECK(state.reply != NULL && strcmp(state.reply, "null") == 0);
    free(state.reply);

    aember_json_t *accepted = invoke_ok(graph->accepts, "{\"shape\":\"at:in:\",\"signature\":\"(at url: URL, in folder: URL) -> Data\"}");
    CHECK(aember_json_bool(accepted, false));
    aember_json_free(accepted);
    accepted = invoke_ok(graph->accepts, "{\"shape\":\"named:\",\"signature\":\"(at url: URL)\"}");
    CHECK(!aember_json_bool(accepted, true));
    aember_json_free(accepted);
    accepted = invoke_ok(graph->accepts, "{\"shape\":\"named:\",\"signature\":\"unreadable\"}");
    CHECK(aember_json_bool(accepted, false));
    aember_json_free(accepted);
}

/// @brief Exercises the host's own services the pack didn't reach.
static void test_host_services(void) {
    aember_call_t call;
    call_state_t state;
    begin_call(&call, &state, "{}");
    char *json = NULL;
    fixture("folder/a.txt", "a");
    fixture("folder/b.txt", "bb");
    CHECK(host_list(&call, "folder", &json) == AEMBER_OK);
    aember_json_t *listing = aember_json_parse(json, strlen(json));
    CHECK(aember_json_count(listing) == 2);
    free(json);
    aember_json_free(listing);
    CHECK(host_write(&call, "folder/a.txt", "x", 1, AEMBER_WRITE_EXCLUSIVE) == AEMBER_EXISTS);
    CHECK(host_make_directory(&call, "folder/a.txt") == AEMBER_EXISTS);
    CHECK(host_real_path(&call, "folder/../folder", &json) == AEMBER_OK && strstr(json, "/folder") != NULL);
    free(json);
    CHECK(host_remove(&call, "folder") == AEMBER_OK);
    aember_file_info_t info;
    CHECK(host_stat(&call, "folder", &info) == AEMBER_NOT_FOUND);
    CHECK(host_environment(&call, &json) == AEMBER_OK);
    aember_json_t *environment = aember_json_parse(json, strlen(json));
    CHECK(aember_json_get_string(environment, "PATH") != NULL);
    aember_json_free(environment);
    free(json);

    // A run past its time limit
    static const char *const sleep_arguments[] = {"5", NULL};
    aember_launch_t sleeper = {.executable = "sleep", .arguments = sleep_arguments};
    aember_run_result_t result;
    CHECK(host_run(&call, &sleeper, 100, &result) == AEMBER_TIMED_OUT && result.timed_out);
    free(result.output);
    free(result.error_output);
    // The environment and PATH prefix a launch gives, and merged error
    static const char *const shell_arguments[] = {"-c", "printf \"$TEST_VARIABLE\"; printf ' err' >&2; case \"$PATH\" in /prefix:*) printf ' prefixed';; esac", NULL};
    static const char *const variables[] = {"TEST_VARIABLE=set", NULL};
    static const char *const prefix[] = {"/prefix", NULL};
    aember_launch_t shell = {.executable = "sh", .arguments = shell_arguments, .environment = variables, .path_prefix = prefix, .error_output = AEMBER_ERROR_MERGED};
    CHECK(host_run(&call, &shell, 10000, &result) == AEMBER_OK && result.status == 0);
    CHECK(result.output != NULL && strcmp(result.output, "set err prefixed") == 0);
    free(result.output);
    free(result.error_output);
    aember_launch_t missing = {.executable = "no-such-program-here"};
    CHECK(host_run(&call, &missing, 1000, &result) == AEMBER_NOT_FOUND);
    // Stopping a spawned process
    static const char *const long_sleep[] = {"30", NULL};
    aember_launch_t stopped = {.executable = "sleep", .arguments = long_sleep};
    aember_process_t *process = NULL;
    CHECK(host_spawn(&call, &stopped, &process) == AEMBER_OK);
    host_process_stop(process, AEMBER_STOP_TERMINATE);
    aember_process_event_t event;
    CHECK(host_process_next(process, &event) == AEMBER_OK && event.kind == AEMBER_PROCESS_EXITED && event.status == 128 + SIGTERM);
    CHECK(host_process_next(process, &event) == AEMBER_OK && event.kind == AEMBER_PROCESS_EXITED);
    host_process_release(process);
    // find_executable's "~" and "*"
    char home_bin[PATH_MAX];
    snprintf(home_bin, sizeof(home_bin), "%s/home/versions/2/bin/tool", project_root);
    fixture("home/versions/1/bin/tool", "#!/bin/sh\n");
    fixture("home/versions/2/bin/tool", "#!/bin/sh\n");
    chmod(home_bin, 0755);
    char older[PATH_MAX];
    snprintf(older, sizeof(older), "%s/home/versions/1/bin/tool", project_root);
    chmod(older, 0755);
    char pattern[PATH_MAX];
    snprintf(pattern, sizeof(pattern), "%s/home/versions/*/bin", project_root);
    const char *also[] = {pattern, NULL};
    CHECK(host_find_executable(&call, "tool", also, &json) == AEMBER_OK && strcmp(json, home_bin) == 0);
    free(json);
}

/// @brief Loads a pack's entry point.
/// @param path The library
/// @param library Set to its handle
/// @return The entry point, or NULL
static aember_pack_entry_fn load(const char *path, void **library) {
    *library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (*library == NULL) {
        fprintf(stderr, "%s\n", dlerror());
        return NULL;
    }
    void *symbol = dlsym(*library, AEMBER_PACK_ENTRY_SYMBOL);
    aember_pack_entry_fn entry = NULL;
    memcpy(&entry, &symbol, sizeof(entry));
    return entry;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: test_host <test pack> <old pack>\n");
        return 2;
    }
    host = (aember_host_t){
        .abi_major = AEMBER_PACK_ABI_MAJOR,
        .abi_minor = AEMBER_PACK_ABI_MINOR,
        .app_version = "0.0.0-test",
        .platform = "test",
        .release = host_release,
        .reply = host_reply,
        .log = host_log,
        .output = host_output,
        .canceled = host_canceled,
        .setting = host_setting,
        .set_setting = host_set_setting,
        .stat = host_stat,
        .read = host_read,
        .list = host_list,
        .write = host_write,
        .make_directory = host_make_directory,
        .remove = host_remove,
        .real_path = host_real_path,
        .environment = host_environment,
        .find_executable = host_find_executable,
        .run = host_run,
        .spawn = host_spawn,
        .process_next = host_process_next,
        .process_write = host_process_write,
        .process_close_input = host_process_close_input,
        .process_stop = host_process_stop,
        .process_release = host_process_release,
        .http_get = host_http_get,
        .node_type = host_node_type,
        .node_range = host_node_range,
        .node_child_count = host_node_child_count,
        .node_child = host_node_child,
        .node_field_name = host_node_field_name,
    };
    const char *temporary = getenv("TMPDIR");
    char template[PATH_MAX];
    snprintf(template, sizeof(template), "%s/aember-pack-test-XXXXXX", temporary != NULL ? temporary : "/tmp");
    char *made = mkdtemp(template);
    if (made == NULL || realpath(made, project_root) == NULL) {
        perror("mkdtemp");
        return 2;
    }

    void *library = NULL;
    aember_pack_entry_fn entry = load(argv[1], &library);
    if (!CHECK(entry != NULL)) {
        return 1;
    }
    const aember_pack_t *pack = entry(&host);
    test_descriptor(pack);
    test_activate(pack);
    test_language_server(pack->language_servers[0]);
    test_build_system(pack->build_systems[0]);
    test_package_backend(pack->package_backends[0]);
    test_output_parser(pack->output_parsers[0]);
    test_report_reader(pack->report_readers[0]);
    test_call_shapes(pack->languages[0]->code_graph);
    test_host_services();
    pack->deactivate();
    void *counter = dlsym(library, "test_pack_deactivations");
    int (*deactivations)(void) = NULL;
    memcpy(&deactivations, &counter, sizeof(deactivations));
    CHECK(deactivations != NULL && deactivations() == 1);
    dlclose(library);

    // A pack built for another ABI is refused before any of it runs
    void *old_library = NULL;
    aember_pack_entry_fn old_entry = load(argv[2], &old_library);
    CHECK(old_entry != NULL);
    if (old_entry != NULL) {
        const aember_pack_t *old = old_entry(&host);
        CHECK(!aember_pack_abi_compatible(old->abi_major, old->abi_minor, AEMBER_PACK_ABI_MAJOR, AEMBER_PACK_ABI_MINOR));
        dlclose(old_library);
    }
    CHECK(aember_pack_abi_compatible(1, 2, 1, 3));
    CHECK(!aember_pack_abi_compatible(1, 4, 1, 3));
    CHECK(!aember_pack_abi_compatible(0, 1, 0, 2));
    CHECK(!aember_pack_abi_compatible(2, 0, 1, 9));

    host_remove(NULL, project_root);
    printf("test_host: %d checks, %d failed\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
