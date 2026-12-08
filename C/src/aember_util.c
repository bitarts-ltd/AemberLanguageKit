/**
    @file aember_util.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief What packs' build systems and package managers share; see
    aember_util.h.
*/

#include "aember_util.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// MARK: - Text

void aember_buffer_init(aember_buffer_t *buffer) {
    buffer->data = NULL;
    buffer->length = 0;
    buffer->capacity = 0;
    buffer->failed = false;
}

/// @brief Makes room for more bytes and the terminating NUL.
/// @return false out of memory
static bool buffer_reserve(aember_buffer_t *buffer, size_t more) {
    if (buffer->failed) {
        return false;
    }
    if (buffer->length + more + 1 <= buffer->capacity) {
        return true;
    }
    size_t capacity = buffer->capacity < 64 ? 64 : buffer->capacity;
    while (capacity < buffer->length + more + 1) {
        capacity *= 2;
    }
    char *data = realloc(buffer->data, capacity);
    if (data == NULL) {
        buffer->failed = true;
        return false;
    }
    buffer->data = data;
    buffer->capacity = capacity;
    return true;
}

bool aember_buffer_append(aember_buffer_t *buffer, const char *bytes, size_t length) {
    if (!buffer_reserve(buffer, length)) {
        return false;
    }
    if (length > 0) {
        memcpy(buffer->data + buffer->length, bytes, length);
    }
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
    return true;
}

bool aember_buffer_append_string(aember_buffer_t *buffer, const char *text) {
    return aember_buffer_append(buffer, text, strlen(text));
}

bool aember_buffer_appendf(aember_buffer_t *buffer, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int needed = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    if (needed < 0) {
        buffer->failed = true;
        return false;
    }
    if (!buffer_reserve(buffer, (size_t)needed)) {
        return false;
    }
    va_start(arguments, format);
    vsnprintf(buffer->data + buffer->length, (size_t)needed + 1, format, arguments);
    va_end(arguments);
    buffer->length += (size_t)needed;
    return true;
}

char *aember_buffer_take(aember_buffer_t *buffer) {
    if (buffer->failed) {
        aember_buffer_free(buffer);
        return NULL;
    }
    char *text = buffer->data;
    if (text == NULL) {
        text = calloc(1, 1);
    }
    aember_buffer_init(buffer);
    return text;
}

void aember_buffer_free(aember_buffer_t *buffer) {
    free(buffer->data);
    aember_buffer_init(buffer);
}

char *aember_format(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int needed = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    if (needed < 0) {
        return NULL;
    }
    char *text = malloc((size_t)needed + 1);
    if (text == NULL) {
        return NULL;
    }
    va_start(arguments, format);
    vsnprintf(text, (size_t)needed + 1, format, arguments);
    va_end(arguments);
    return text;
}

char *aember_copy(const char *text, size_t length) {
    char *copy = malloc(length + 1);
    if (copy != NULL) {
        memcpy(copy, text, length);
        copy[length] = '\0';
    }
    return copy;
}

bool aember_has_prefix(const char *text, const char *prefix) {
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

bool aember_has_suffix(const char *text, const char *suffix) {
    size_t length = strlen(text);
    size_t suffix_length = strlen(suffix);
    return length >= suffix_length && memcmp(text + length - suffix_length, suffix, suffix_length) == 0;
}

// MARK: - Lists

void aember_strings_init(aember_strings_t *list) {
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
    list->failed = false;
}

bool aember_strings_add_owned(aember_strings_t *list, char *text) {
    if (list->failed || text == NULL) {
        free(text);
        list->failed = true;
        return false;
    }
    if (list->count + 2 > list->capacity) {
        size_t capacity = list->capacity < 8 ? 8 : list->capacity * 2;
        char **items = realloc(list->items, capacity * sizeof(char *));
        if (items == NULL) {
            free(text);
            list->failed = true;
            return false;
        }
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count++] = text;
    list->items[list->count] = NULL;
    return true;
}

bool aember_strings_add(aember_strings_t *list, const char *text) {
    return aember_strings_add_owned(list, aember_copy(text, strlen(text)));
}

bool aember_strings_contains(const aember_strings_t *list, const char *text) {
    for (size_t i = 0; i < list->count; i++) {
        if (strcmp(list->items[i], text) == 0) {
            return true;
        }
    }
    return false;
}

const char *const *aember_strings_list(const aember_strings_t *list) {
    static const char *const empty[] = {NULL};
    return list->items != NULL ? (const char *const *)list->items : empty;
}

void aember_strings_free(aember_strings_t *list) {
    for (size_t i = 0; i < list->count; i++) {
        free(list->items[i]);
    }
    free(list->items);
    aember_strings_init(list);
}

bool aember_split_words(const char *text, aember_strings_t *list) {
    const char *cursor = text;
    while (*cursor != '\0') {
        while (*cursor == ' ' || *cursor == '\t') {
            cursor++;
        }
        const char *start = cursor;
        while (*cursor != '\0' && *cursor != ' ' && *cursor != '\t') {
            cursor++;
        }
        if (cursor > start && !aember_strings_add_owned(list, aember_copy(start, (size_t)(cursor - start)))) {
            return false;
        }
    }
    return !list->failed;
}

// MARK: - Paths

char *aember_path_join(const char *folder, const char *name) {
    if (name[0] == '/' || folder == NULL || folder[0] == '\0') {
        return aember_copy(name, strlen(name));
    }
    size_t length = strlen(folder);
    while (length > 0 && folder[length - 1] == '/') {
        length--;
    }
    return aember_format("%.*s/%s", (int)length, folder, name);
}

char *aember_project_path(const aember_call_t *call, const char *relative) {
    return aember_path_join(call->project_root, relative);
}

bool aember_exists(aember_call_t *call, const char *path) {
    aember_file_info_t info;
    return call->host->stat(call, path, &info) == AEMBER_OK;
}

bool aember_is_directory(aember_call_t *call, const char *path) {
    aember_file_info_t info;
    return call->host->stat(call, path, &info) == AEMBER_OK && info.resolved_kind == AEMBER_FILE_DIRECTORY;
}

char *aember_read_file(aember_call_t *call, const char *path, size_t *length) {
    char *data = NULL;
    size_t size = 0;
    if (call->host->read(call, path, &data, &size) != AEMBER_OK) {
        return NULL;
    }
    char *copy = aember_copy(data, size);
    call->host->release(data);
    if (copy != NULL && length != NULL) {
        *length = size;
    }
    return copy;
}

// MARK: - Build Environment

bool aember_environment_set(aember_strings_t *environment, const char *name, const char *value) {
    char *entry = aember_format("%s=%s", name, value);
    if (entry == NULL) {
        environment->failed = true;
        return false;
    }
    size_t name_length = strlen(name);
    for (size_t i = 0; i < environment->count; i++) {
        if (strncmp(environment->items[i], name, name_length) == 0 && environment->items[i][name_length] == '=') {
            free(environment->items[i]);
            environment->items[i] = entry;
            return true;
        }
    }
    return aember_strings_add_owned(environment, entry);
}

/// @brief Trims spaces and tabs from both ends of a span.
static void trim(const char **start, const char **end) {
    while (*start < *end && (**start == ' ' || **start == '\t')) {
        (*start)++;
    }
    while (*end > *start && ((*end)[-1] == ' ' || (*end)[-1] == '\t')) {
        (*end)--;
    }
}

bool aember_parse_environment(const char *text, aember_strings_t *environment) {
    const char *line = text;
    while (*line != '\0') {
        const char *end = line;
        while (*end != '\0' && *end != '\n' && *end != '\r') {
            end++;
        }
        const char *next = *end != '\0' ? end + 1 : end;
        const char *start = line;
        trim(&start, &end);
        const char *equals = memchr(start, '=', (size_t)(end - start));
        if (start < end && *start != '#' && equals != NULL) {
            const char *value = equals + 1;
            const char *value_end = end;
            if (value_end - value >= 2 && ((*value == '"' && value_end[-1] == '"') || (*value == '\'' && value_end[-1] == '\''))) {
                value++;
                value_end--;
            }
            char *name = aember_copy(start, (size_t)(equals - start));
            char *copy = aember_copy(value, (size_t)(value_end - value));
            bool added = name != NULL && copy != NULL && aember_environment_set(environment, name, copy);
            free(name);
            free(copy);
            if (!added) {
                environment->failed = true;
                return false;
            }
        }
        line = next;
    }
    return !environment->failed;
}

bool aember_is_environment_name(const char *name) {
    if (name[0] == '\0' || name[0] == '.') {
        return false;
    }
    for (const char *c = name; *c != '\0'; c++) {
        bool allowed = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '_' || *c == '.';
        if (!allowed) {
            return false;
        }
    }
    return true;
}

/// @brief Reads one of the project's .aember files into the environment.
/// @return false out of memory
static bool add_environment_file(aember_call_t *call, const char *name, aember_strings_t *environment) {
    char *relative = aember_format(".aember/%s", name);
    char *path = relative != NULL ? aember_project_path(call, relative) : NULL;
    free(relative);
    if (path == NULL) {
        environment->failed = true;
        return false;
    }
    char *text = aember_read_file(call, path, NULL);
    free(path);
    if (text == NULL) {
        return true;
    }
    bool parsed = aember_parse_environment(text, environment);
    free(text);
    return parsed;
}

bool aember_build_environment(aember_call_t *call, const char *identifier, aember_strings_t *environment) {
    char *shared = aember_format("%s-env", identifier);
    if (shared == NULL || !add_environment_file(call, shared, environment)) {
        free(shared);
        environment->failed = true;
        return false;
    }
    free(shared);
    char *active_path = aember_project_path(call, ".aember/active-env");
    if (active_path == NULL) {
        environment->failed = true;
        return false;
    }
    char *active = aember_read_file(call, active_path, NULL);
    free(active_path);
    if (active == NULL) {
        return true;
    }
    const char *start = active;
    const char *end = active + strlen(active);
    while (start < end && (*start == ' ' || *start == '\t' || *start == '\n' || *start == '\r')) {
        start++;
    }
    while (end > start && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\n' || end[-1] == '\r')) {
        end--;
    }
    char *name = aember_copy(start, (size_t)(end - start));
    free(active);
    if (name == NULL) {
        environment->failed = true;
        return false;
    }
    bool added = true;
    if (aember_is_environment_name(name)) {
        char *file = aember_format("%s-env.%s", identifier, name);
        added = file != NULL && add_environment_file(call, file, environment);
        free(file);
    }
    free(name);
    if (!added) {
        environment->failed = true;
    }
    return added;
}

// MARK: - Tools and Processes

char *aember_find_tool(aember_call_t *call, const aember_json_t *input, const char *name) {
    const char *given = aember_json_get_string(aember_json_get(input, "tools"), name);
    if (given != NULL) {
        return aember_copy(given, strlen(given));
    }
    char *found = NULL;
    if (call->host->find_executable(call, name, NULL, &found) != AEMBER_OK || found == NULL) {
        return NULL;
    }
    char *copy = aember_copy(found, strlen(found));
    call->host->release(found);
    return copy;
}

/// @brief Sends the whole lines in pending to output() and the buffer,
/// keeping a partial last line.
static void flush_lines(aember_call_t *call, aember_buffer_t *pending, aember_buffer_t *output, bool final) {
    size_t start = 0;
    for (size_t i = 0; i <= pending->length; i++) {
        bool at_end = i == pending->length;
        if (at_end && !final) {
            break;
        }
        if (at_end || pending->data[i] == '\n' || pending->data[i] == '\r') {
            if (i > start) {
                pending->data[i] = '\0';
                call->host->output(call, pending->data + start);
                if (output != NULL) {
                    aember_buffer_append(output, pending->data + start, i - start);
                    aember_buffer_append(output, "\n", 1);
                }
            }
            start = i + 1;
        }
    }
    if (start >= pending->length) {
        pending->length = 0;
    } else {
        memmove(pending->data, pending->data + start, pending->length - start);
        pending->length -= start;
    }
    if (pending->data != NULL) {
        pending->data[pending->length] = '\0';
    }
}

aember_status_t aember_stream(aember_call_t *call, const aember_launch_t *launch, aember_buffer_t *output, int *status) {
    aember_launch_t merged = *launch;
    merged.error_output = AEMBER_ERROR_MERGED;
    aember_process_t *process = NULL;
    aember_status_t started = call->host->spawn(call, &merged, &process);
    if (started != AEMBER_OK) {
        return started;
    }
    aember_buffer_t pending;
    aember_buffer_init(&pending);
    aember_status_t result = AEMBER_OK;
    for (;;) {
        aember_process_event_t event;
        aember_status_t next = call->host->process_next(process, &event);
        if (next != AEMBER_OK) {
            result = next;
            break;
        }
        if (event.kind == AEMBER_PROCESS_EXITED) {
            *status = event.status;
            break;
        }
        aember_buffer_append(&pending, event.data, event.length);
        flush_lines(call, &pending, output, false);
    }
    flush_lines(call, &pending, output, true);
    aember_buffer_free(&pending);
    call->host->process_release(process);
    return result;
}

// MARK: - Compilation Databases

aember_status_t aember_reply_compilation_database(aember_call_t *call, const char *json, size_t length) {
    char *path = aember_project_path(call, ".aember/compile_commands.json");
    if (path == NULL) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    if (call->host->write(call, path, json, length, AEMBER_WRITE_ATOMIC | AEMBER_WRITE_CREATE_FOLDERS) != AEMBER_OK) {
        free(path);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "The compilation database couldn't be written.");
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
