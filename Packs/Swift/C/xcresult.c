/**
    @file xcresult.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Reads the JSON xcresulttool gives of the result bundles
    xcodebuild writes.
    @details
    The port of ../Sources/XcodeResultBundleReader.swift's parsing; see
    xcresult.h. JSONSerialization's casts become type checks: an array
    whose items aren't all objects reads as none, as `as? [[String:
    Any]]` does.
*/

#include "xcresult.h"
#include "swift_common.h"

#include <stdlib.h>
#include <string.h>

// MARK: - Places

bool xcresult_place(const char *url, xcresult_place_t *place) {
    memset(place, 0, sizeof(*place));
    if (!((url[0] == 'f' || url[0] == 'F') && (url[1] == 'i' || url[1] == 'I') && (url[2] == 'l' || url[2] == 'L') && (url[3] == 'e' || url[3] == 'E') && url[4] == ':')) {
        return false;
    }
    const char *cursor = url + 5;
    if (strncmp(cursor, "//", 2) == 0) {
        cursor += 2;
        while (*cursor != '\0' && *cursor != '/' && *cursor != '?' && *cursor != '#') {
            cursor++;
        }
    }
    size_t path_length = strcspn(cursor, "?#");
    while (path_length > 1 && cursor[path_length - 1] == '/') {
        path_length--;
    }
    place->path = sw_percent_decode(cursor, path_length);
    if (place->path == NULL) {
        return false;
    }
    const char *fragment = strchr(cursor, '#');
    if (fragment == NULL) {
        return true;
    }
    fragment++;
    // Pairs split at "&", each at its first "=", empty pieces left out
    while (*fragment != '\0') {
        size_t pair_length = strcspn(fragment, "&");
        const char *equals = memchr(fragment, '=', pair_length);
        if (equals != NULL && equals > fragment && equals + 1 < fragment + pair_length) {
            const char *value = equals + 1;
            size_t value_length = (size_t)(fragment + pair_length - value);
            size_t key_length = (size_t)(equals - fragment);
            long long number = 0;
            if (sw_parse_int(value, value_length, &number)) {
                if (key_length == strlen("StartingLineNumber") && strncmp(fragment, "StartingLineNumber", key_length) == 0) {
                    place->line = number + 1;
                    place->has_line = true;
                } else if (key_length == strlen("StartingColumnNumber") && strncmp(fragment, "StartingColumnNumber", key_length) == 0) {
                    place->column = number + 1;
                    place->has_column = true;
                }
            }
        }
        fragment += pair_length;
        if (*fragment == '&') {
            fragment++;
        }
    }
    return true;
}

void xcresult_place_free(xcresult_place_t *place) {
    free(place->path);
    place->path = NULL;
}

// MARK: - Build Results

/// @brief Whether a value is an array of objects, as `as? [[String:
/// Any]]` takes one.
static bool is_object_array(const aember_json_t *value) {
    if (aember_json_type(value) != AEMBER_JSON_ARRAY) {
        return false;
    }
    for (size_t index = 0; index < aember_json_count(value); index++) {
        if (aember_json_type(aember_json_at(value, index)) != AEMBER_JSON_OBJECT) {
            return false;
        }
    }
    return true;
}

/// @brief Writes one kind of issue as diagnostics.
static void write_issues(const aember_json_t *issues, const char *severity, aember_json_writer_t *writer) {
    if (!is_object_array(issues)) {
        return;
    }
    for (size_t index = 0; index < aember_json_count(issues); index++) {
        const aember_json_t *issue = aember_json_at(issues, index);
        const char *message = aember_json_get_string(issue, "message");
        if (message == NULL) {
            continue;
        }
        const char *url = aember_json_get_string(issue, "sourceURL");
        xcresult_place_t place;
        bool placed = url != NULL && xcresult_place(url, &place);
        aember_json_begin_object(writer);
        if (placed) {
            aember_json_field_string(writer, "path", place.path);
            if (place.has_line) {
                aember_json_field_integer(writer, "line", place.line);
            }
            if (place.has_column) {
                aember_json_field_integer(writer, "column", place.column);
            }
            xcresult_place_free(&place);
        }
        aember_json_field_string(writer, "severity", severity);
        aember_json_field_string(writer, "message", message);
        aember_json_end_object(writer);
    }
}

bool xcresult_write_diagnostics(const aember_json_t *results, aember_json_writer_t *writer) {
    if (aember_json_type(results) != AEMBER_JSON_OBJECT || (aember_json_get(results, "errors") == NULL && aember_json_get(results, "warnings") == NULL)) {
        return false;
    }
    aember_json_begin_array(writer);
    write_issues(aember_json_get(results, "errors"), "error", writer);
    write_issues(aember_json_get(results, "warnings"), "warning", writer);
    aember_json_end_array(writer);
    return true;
}

// MARK: - Test Results

/// @brief A node's children, when they are all objects.
static const aember_json_t *children_of(const aember_json_t *node) {
    const aember_json_t *children = aember_json_get(node, "children");
    return is_object_array(children) ? children : NULL;
}

/// @brief What a test case's failure messages found.
typedef struct failures {
    aember_buffer_t messages;
    size_t count;
    /// The first place's path and line, once one was taken
    const char *path;
    const aember_json_t *line;
    bool placed;
} failures_t;

/// @brief Collects the failure and skip messages under nodes, depth first.
static void collect_failures(const aember_json_t *nodes, failures_t *found) {
    for (size_t index = 0; index < aember_json_count(nodes); index++) {
        const aember_json_t *node = aember_json_at(nodes, index);
        const char *type = aember_json_get_string(node, "nodeType");
        const char *message = aember_json_get_string(node, "name");
        if (type != NULL && message != NULL && (strcmp(type, "Failure Message") == 0 || strcmp(type, "Skip Message") == 0)) {
            if (found->count > 0) {
                aember_buffer_append_string(&found->messages, "\n");
            }
            aember_buffer_append_string(&found->messages, message);
            found->count++;
            const aember_json_t *location = aember_json_get(node, "sourceLocation");
            // A place is taken while none has a path, as the Swift does
            if (found->path == NULL && aember_json_type(location) == AEMBER_JSON_OBJECT) {
                found->path = aember_json_get_string(location, "filePath");
                found->line = aember_json_get(location, "lineNumber");
                found->placed = true;
            }
        }
        collect_failures(children_of(node), found);
    }
}

/// @brief Writes a test case.
static void write_case(const aember_json_t *node, const char *target, aember_json_writer_t *writer) {
    const char *name = aember_json_get_string(node, "name");
    if (name == NULL) {
        name = "";
    }
    const char *identifier = aember_json_get_string(node, "nodeIdentifier");
    if (identifier == NULL) {
        identifier = name;
    }
    const char *result = aember_json_get_string(node, "result");
    const char *outcome = "passed";
    if (result != NULL && strcmp(result, "Failed") == 0) {
        outcome = "failed";
    } else if (result != NULL && strcmp(result, "Skipped") == 0) {
        outcome = "skipped";
    }
    aember_json_begin_object(writer);
    if (target != NULL) {
        char *full = aember_format("%s/%s", target, identifier);
        aember_json_field_string(writer, "name", full != NULL ? full : identifier);
        free(full);
    } else {
        aember_json_field_string(writer, "name", identifier);
    }
    char *suffix = aember_format("/%s", name);
    bool plain = aember_has_prefix(identifier, name) || (suffix != NULL && aember_has_suffix(identifier, suffix));
    free(suffix);
    if (!plain) {
        aember_json_field_string(writer, "displayName", name);
    }
    aember_json_field_string(writer, "outcome", outcome);
    const aember_json_t *duration = aember_json_get(node, "durationInSeconds");
    if (aember_json_type(duration) == AEMBER_JSON_NUMBER) {
        aember_json_key(writer, "duration");
        aember_json_number_value(writer, aember_json_number(duration, 0));
    }
    failures_t found;
    memset(&found, 0, sizeof(found));
    aember_buffer_init(&found.messages);
    collect_failures(children_of(node), &found);
    if (found.path != NULL) {
        aember_json_field_string(writer, "path", found.path);
    }
    int64_t line = aember_json_integer(found.line, INT64_MIN);
    if (found.placed && line != INT64_MIN) {
        aember_json_field_integer(writer, "line", line);
    }
    if (found.count > 0) {
        aember_json_key(writer, "message");
        aember_json_string_bytes(writer, found.messages.data != NULL ? found.messages.data : "", found.messages.length);
    }
    aember_buffer_free(&found.messages);
    aember_json_end_object(writer);
}

/// @brief Writes a node's test cases, depth first.
static void collect(const aember_json_t *node, const char *target, aember_json_writer_t *writer) {
    const char *type = aember_json_get_string(node, "nodeType");
    const char *name = aember_json_get_string(node, "name");
    if (type == NULL) {
        type = "";
    }
    if (aember_has_suffix(type, "test bundle")) {
        target = name != NULL ? name : "";
    }
    if (strcmp(type, "Test Case") == 0) {
        write_case(node, target, writer);
        return;
    }
    const aember_json_t *children = children_of(node);
    for (size_t index = 0; index < aember_json_count(children); index++) {
        collect(aember_json_at(children, index), target, writer);
    }
}

bool xcresult_write_tests(const aember_json_t *results, aember_json_writer_t *writer) {
    const aember_json_t *nodes = aember_json_get(results, "testNodes");
    if (aember_json_type(results) != AEMBER_JSON_OBJECT || !is_object_array(nodes)) {
        return false;
    }
    aember_json_begin_array(writer);
    for (size_t index = 0; index < aember_json_count(nodes); index++) {
        collect(aember_json_at(nodes, index), NULL, writer);
    }
    aember_json_end_array(writer);
    return true;
}
