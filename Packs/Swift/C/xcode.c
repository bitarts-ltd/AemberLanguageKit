/**
    @file xcode.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Xcode projects: their bundles and schemes, and compile commands
    from xcodebuild's log.
    @details
    The port of XcodeProjectLookup's preferredBundle, preferredScheme and
    schemes(fromListJSON:), and of XcodeGenerator's build folder and log
    parsing; see xcode.h. The Swift's regular expressions are matched by
    hand, with the same leftmost-first results:
    `-working-directory\s+(\S+)`, `builtin-[A-Za-z-]+ -- `,
    `@(\S+\.SwiftFileList)` and
    `-c\s+(\S+\.(?:c|cpp|cc|cxx|m|mm))(?=\s|$)`, whitespace being ASCII's.
*/

#include "xcode.h"
#include "swift_common.h"

#include <stdlib.h>
#include <string.h>

// MARK: - Bundles and Schemes

char *xcode_preferred_bundle(const char *const *names, size_t count, const char *extension, const char *folder) {
    aember_strings_t bundles;
    aember_strings_init(&bundles);
    for (size_t index = 0; index < count; index++) {
        if (strcmp(sw_path_extension(names[index]), extension) == 0) {
            aember_strings_add(&bundles, names[index]);
        }
    }
    sw_sort(bundles.items, bundles.count, sw_compare_text, NULL);
    const char *found = NULL;
    for (size_t index = 0; index < bundles.count && found == NULL; index++) {
        char *bare = sw_delete_extension(bundles.items[index]);
        if (bare != NULL && strcmp(bare, folder) == 0) {
            found = bundles.items[index];
        }
        free(bare);
    }
    if (found == NULL && bundles.count > 0) {
        found = bundles.items[0];
    }
    char *result = found != NULL ? aember_copy(found, strlen(found)) : NULL;
    aember_strings_free(&bundles);
    return result;
}

const char *xcode_preferred_scheme(const aember_strings_t *schemes, const char *container) {
    if (container != NULL) {
        for (size_t index = 0; index < schemes->count; index++) {
            if (strcmp(schemes->items[index], container) == 0) {
                return schemes->items[index];
            }
        }
    }
    return schemes->count > 0 ? schemes->items[0] : NULL;
}

void xcode_schemes_from_list(const char *text, size_t length, aember_strings_t *schemes) {
    aember_json_t *object = aember_json_parse(text, length);
    if (aember_json_type(object) != AEMBER_JSON_OBJECT) {
        aember_json_free(object);
        return;
    }
    const aember_json_t *container = aember_json_get(object, "workspace");
    if (aember_json_type(container) != AEMBER_JSON_OBJECT) {
        container = aember_json_get(object, "project");
    }
    const aember_json_t *list = aember_json_type(container) == AEMBER_JSON_OBJECT ? aember_json_get(container, "schemes") : NULL;
    bool strings = aember_json_type(list) == AEMBER_JSON_ARRAY;
    for (size_t index = 0; strings && index < aember_json_count(list); index++) {
        strings = aember_json_type(aember_json_at(list, index)) == AEMBER_JSON_STRING;
    }
    for (size_t index = 0; strings && index < aember_json_count(list); index++) {
        aember_strings_add(schemes, aember_json_string(aember_json_at(list, index)));
    }
    aember_json_free(object);
}

// MARK: - The Build Folder

/// @brief A folder and a relative path joined, without doubled slashes.
static char *folder_join(const char *folder, const char *relative) {
    size_t length = strlen(folder);
    while (length > 1 && folder[length - 1] == '/') {
        length--;
    }
    return aember_format("%.*s/%s", (int)length, folder, relative);
}

char *xcode_default_derived_data_root(const aember_json_t *environment) {
    bool testing = aember_json_get_string(environment, "XCTestConfigurationFilePath") != NULL || aember_json_get_string(environment, "XCTestBundlePath") != NULL || aember_json_get_string(environment, "XCTestSessionIdentifier") != NULL;
    if (testing) {
        const char *temporary = aember_json_get_string(environment, "TMPDIR");
        return folder_join(temporary != NULL ? temporary : "/tmp", "AemberTests-Caches/XcodeDerivedData");
    }
    const char *home = aember_json_get_string(environment, "HOME");
    return folder_join(home != NULL ? home : "/tmp", "Library/Caches/Aember/XcodeDerivedData");
}

char *xcode_derived_data_path(const char *root, const char *project) {
    char *standardized = sw_standardize_path(project);
    char *name = sw_last_component(project);
    if (standardized == NULL || name == NULL) {
        free(standardized);
        free(name);
        return NULL;
    }
    uint8_t digest[32];
    sw_sha256(standardized, strlen(standardized), digest);
    char hex[17];
    static const char digits[] = "0123456789abcdef";
    for (size_t index = 0; index < 8; index++) {
        hex[index * 2] = digits[digest[index] >> 4];
        hex[index * 2 + 1] = digits[digest[index] & 0x0f];
    }
    hex[16] = '\0';
    char *folder = aember_format("%s-%s", name, hex);
    char *path = folder != NULL ? folder_join(root, folder) : NULL;
    free(standardized);
    free(name);
    free(folder);
    return path;
}

// MARK: - The Log

/// @brief Whether a byte is whitespace, as \s is.
static bool is_white(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

/// @brief A line's -working-directory, as the Swift reads it: the match
/// of `-working-directory\s+\S+` without "-working-directory ".
/// @return The directory, the caller's, or NULL when the line has none
static char *working_directory(const char *line, size_t length) {
    static const char flag[] = "-working-directory";
    size_t flag_length = sizeof(flag) - 1;
    for (size_t index = 0; index + flag_length <= length; index++) {
        if (strncmp(line + index, flag, flag_length) != 0) {
            continue;
        }
        size_t cursor = index + flag_length;
        size_t space = cursor;
        while (cursor < length && is_white(line[cursor])) {
            cursor++;
        }
        size_t token = cursor;
        while (cursor < length && !is_white(line[cursor])) {
            cursor++;
        }
        if (cursor == space || token == space || token == cursor) {
            continue;
        }
        size_t start = line[space] == ' ' ? space + 1 : index;
        return aember_copy(line + start, cursor - start);
    }
    return NULL;
}

/// @brief Where a compiler line's command starts: after its
/// "builtin-Name -- " prefix, if any.
static size_t command_start(const char *line, size_t length) {
    static const char prefix[] = "builtin-";
    size_t prefix_length = sizeof(prefix) - 1;
    for (size_t index = 0; index + prefix_length <= length; index++) {
        if (strncmp(line + index, prefix, prefix_length) != 0) {
            continue;
        }
        size_t cursor = index + prefix_length;
        size_t name = cursor;
        while (cursor < length && ((line[cursor] >= 'A' && line[cursor] <= 'Z') || (line[cursor] >= 'a' && line[cursor] <= 'z') || line[cursor] == '-')) {
            cursor++;
        }
        if (cursor > name && cursor + 4 <= length && strncmp(line + cursor, " -- ", 4) == 0) {
            return cursor + 4;
        }
    }
    return 0;
}

/// @brief The SwiftFileList a swiftc command line names: the first
/// `@(\S+\.SwiftFileList)`.
/// @return The path, the caller's, or NULL
static char *file_list_path(const char *line, size_t length) {
    static const char suffix[] = ".SwiftFileList";
    size_t suffix_length = sizeof(suffix) - 1;
    for (size_t index = 0; index < length; index++) {
        if (line[index] != '@') {
            continue;
        }
        size_t start = index + 1;
        size_t end = start;
        while (end < length && !is_white(line[end])) {
            end++;
        }
        // The last ".SwiftFileList" in the token with something before it
        for (size_t at = end; at >= start + 1 + suffix_length; at--) {
            if (strncmp(line + at - suffix_length, suffix, suffix_length) == 0) {
                return aember_copy(line + start, at - start);
            }
        }
    }
    return NULL;
}

/// @brief The source a clang line compiles: the first -c followed by
/// whitespace and a token ending in a C, C++ or Objective-C extension.
/// @return The source, the caller's, or NULL
static char *clang_source(const char *line, size_t length) {
    static const char *const extensions[] = {".c", ".cpp", ".cc", ".cxx", ".m", ".mm", NULL};
    for (size_t index = 0; index + 2 <= length; index++) {
        if (line[index] != '-' || line[index + 1] != 'c') {
            continue;
        }
        size_t cursor = index + 2;
        size_t space = cursor;
        while (cursor < length && is_white(line[cursor])) {
            cursor++;
        }
        if (cursor == space) {
            continue;
        }
        size_t start = cursor;
        while (cursor < length && !is_white(line[cursor])) {
            cursor++;
        }
        size_t token_length = cursor - start;
        for (size_t kind = 0; extensions[kind] != NULL; kind++) {
            size_t extension_length = strlen(extensions[kind]);
            if (token_length > extension_length && strncmp(line + cursor - extension_length, extensions[kind], extension_length) == 0) {
                return aember_copy(line + start, token_length);
            }
        }
    }
    return NULL;
}

/// @brief Whether a line holds a text.
static bool line_contains(const char *line, size_t length, const char *part) {
    size_t part_length = strlen(part);
    for (size_t index = 0; index + part_length <= length; index++) {
        if (strncmp(line + index, part, part_length) == 0) {
            return true;
        }
    }
    return false;
}

/// @brief Whether a line is a swiftc invocation that compiles.
static bool is_swift_line(const char *line, size_t length) {
    return line_contains(line, length, "swiftc") && line_contains(line, length, " -c ");
}

void xcode_file_list_paths(const char *log, aember_strings_t *paths) {
    const char *line = log;
    for (;;) {
        size_t length = strcspn(line, "\r\n");
        if (is_swift_line(line, length)) {
            size_t start = command_start(line, length);
            char *path = file_list_path(line + start, length - start);
            if (path != NULL && !aember_strings_contains(paths, path)) {
                aember_strings_add(paths, path);
            }
            free(path);
        }
        if (line[length] == '\0') {
            break;
        }
        line += length + 1;
    }
}

/// @brief Writes one compile command.
static void write_command(aember_json_writer_t *writer, const char *directory, const char *command, size_t command_length, const char *file, size_t file_length) {
    char *trimmed = sw_trim(command, command_length, false);
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "directory", directory);
    aember_json_key(writer, "command");
    aember_json_string_value(writer, trimmed != NULL ? trimmed : "");
    aember_json_key(writer, "file");
    aember_json_string_bytes(writer, file, file_length);
    aember_json_end_object(writer);
    free(trimmed);
}

/// @brief Writes a swiftc line's commands, one per file of its list.
static size_t write_swift_commands(const char *line, size_t length, const char *directory, const aember_strings_t *list_paths, const aember_strings_t *list_texts, aember_json_writer_t *writer) {
    size_t start = command_start(line, length);
    const char *command = line + start;
    size_t command_length = length - start;
    char *path = file_list_path(command, command_length);
    const char *text = NULL;
    for (size_t index = 0; path != NULL && index < list_paths->count; index++) {
        if (strcmp(list_paths->items[index], path) == 0) {
            text = list_texts->items[index];
            break;
        }
    }
    free(path);
    size_t written = 0;
    const char *entry = text;
    while (entry != NULL) {
        size_t entry_length = strcspn(entry, "\r\n");
        size_t first = 0;
        while (first < entry_length && (entry[first] == ' ' || entry[first] == '\t')) {
            first++;
        }
        size_t last = entry_length;
        while (last > first && (entry[last - 1] == ' ' || entry[last - 1] == '\t')) {
            last--;
        }
        if (last > first) {
            write_command(writer, directory, command, command_length, entry + first, last - first);
            written++;
        }
        if (entry[entry_length] == '\0') {
            break;
        }
        entry += entry_length + 1;
    }
    return written;
}

size_t xcode_write_compile_commands(const char *log, const char *project, const aember_strings_t *list_paths, const aember_strings_t *list_texts, aember_json_writer_t *writer) {
    char *directory = aember_copy(project, strlen(project));
    size_t written = 0;
    aember_json_begin_array(writer);
    const char *line = log;
    for (;;) {
        size_t length = strcspn(line, "\r\n");
        char *found = working_directory(line, length);
        if (found != NULL) {
            free(directory);
            directory = found;
        }
        const char *current = directory != NULL ? directory : "";
        if (is_swift_line(line, length)) {
            written += write_swift_commands(line, length, current, list_paths, list_texts, writer);
        }
        if ((line_contains(line, length, "/clang ") || line_contains(line, length, "/clang++ ")) && line_contains(line, length, " -c ")) {
            char *source = clang_source(line, length);
            if (source != NULL) {
                write_command(writer, current, line, length, source, strlen(source));
                written++;
            }
            free(source);
        }
        if (line[length] == '\0') {
            break;
        }
        line += length + 1;
    }
    aember_json_end_array(writer);
    free(directory);
    return written;
}
