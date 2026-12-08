/**
    @file swift_call_shape.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Matches Swift call sites to function signatures by labels.
    @details
    The port of ../Sources/SwiftCallShape.swift: SwiftCallShape's
    signature reading and matching, and SwiftCallShapeReader's reading
    of a call_expression, through the host's node functions in place of
    Aember's SyntaxNode. See swift_call_shape.h. Signatures are read a
    byte at a time where the Swift read Characters; every character the
    reading looks for is ASCII, so the results are the same.
*/

#include "swift_call_shape.h"
#include "aember_json.h"
#include "swift_common.h"

#include <stdlib.h>
#include <string.h>

// MARK: - Signatures

/// @brief A piece of text: [start, end) of a buffer.
typedef struct piece {
    size_t start;
    size_t end;
} piece_t;

/// @brief Pieces of text, growing.
typedef struct pieces {
    piece_t *items;
    size_t count;
    size_t capacity;
    bool failed;
} pieces_t;

/// @brief Adds a piece.
static void pieces_add(pieces_t *pieces, size_t start, size_t end) {
    if (pieces->failed) {
        return;
    }
    if (pieces->count == pieces->capacity) {
        size_t capacity = pieces->capacity == 0 ? 8 : pieces->capacity * 2;
        piece_t *items = realloc(pieces->items, capacity * sizeof(piece_t));
        if (items == NULL) {
            pieces->failed = true;
            return;
        }
        pieces->items = items;
        pieces->capacity = capacity;
    }
    pieces->items[pieces->count].start = start;
    pieces->items[pieces->count].end = end;
    pieces->count++;
}

/// @brief Finds the bracket closing the one at an index, outside string
/// literals.
/// @param text The text
/// @param length Its length
/// @param open The index of an opening bracket
/// @param close Set to the closing bracket's index
/// @return false when it isn't closed
static bool matching_close(const char *text, size_t length, size_t open, size_t *close) {
    int depth = 0;
    bool in_string = false;
    for (size_t index = open; index < length; index++) {
        char c = text[index];
        if (in_string) {
            if (c == '\\') {
                index++;
            } else if (c == '"') {
                in_string = false;
            }
        } else if (c == '"') {
            in_string = true;
        } else if (c == '(' || c == '[' || c == '{') {
            depth++;
        } else if (c == ')' || c == ']' || c == '}') {
            depth--;
            if (depth == 0) {
                *close = index;
                return true;
            }
        }
    }
    return false;
}

/// @brief Splits text on a separator outside brackets and string
/// literals; angle brackets nest too, except in "->".
/// @param text The text
/// @param start Where the part to split starts
/// @param end Where it ends
/// @param separator The separator
/// @param parts Gets the parts, without the separators
static void split(const char *text, size_t start, size_t end, char separator, pieces_t *parts) {
    int depth = 0;
    bool in_string = false;
    size_t part = start;
    size_t index = start;
    while (index < end) {
        char c = text[index];
        if (in_string) {
            if (c == '\\') {
                index++;
            } else if (c == '"') {
                in_string = false;
            }
        } else if (c == '"') {
            in_string = true;
        } else if (c == '(' || c == '[' || c == '{' || c == '<') {
            depth++;
        } else if (c == ')' || c == ']' || c == '}') {
            depth--;
        } else if (c == '>' && (index == start || text[index - 1] != '-')) {
            depth--;
        } else if (c == separator && depth == 0) {
            pieces_add(parts, part, index);
            part = index + 1;
        }
        index++;
    }
    pieces_add(parts, part, index < end ? index : end);
}

/// @brief A name with Swift's escaping backticks trimmed from its ends.
static char *without_backticks(const char *text, size_t length) {
    size_t start = 0;
    while (start < length && text[start] == '`') {
        start++;
    }
    while (length > start && text[length - 1] == '`') {
        length--;
    }
    return aember_copy(text + start, length - start);
}

/// @brief Reads one parameter from its text ("_ a: Int = 0").
/// @param text The text, trimmed
/// @param parameter Set to the parameter
/// @return false when it has no ":" or no name
static bool read_parameter(const char *text, swift_parameter_t *parameter) {
    size_t length = strlen(text);
    pieces_t parts = {0};
    split(text, 0, length, ':', &parts);
    if (parts.failed || parts.count == 0 || parts.items[0].end >= length) {
        free(parts.items);
        return false;
    }
    size_t colon = parts.items[0].end;
    free(parts.items);
    // The first name before the colon is the label
    char *label = NULL;
    size_t index = 0;
    while (index < colon && label == NULL) {
        size_t space = sw_whitespace_length(text + index, colon - index);
        if (space > 0) {
            index += space;
            continue;
        }
        size_t start = index;
        while (index < colon && sw_whitespace_length(text + index, colon - index) == 0) {
            index++;
        }
        label = without_backticks(text + start, index - start);
    }
    if (label == NULL) {
        return false;
    }
    pieces_t type_and_default = {0};
    split(text, colon + 1, length, '=', &type_and_default);
    if (type_and_default.failed || type_and_default.count == 0) {
        free(type_and_default.items);
        free(label);
        return false;
    }
    char *type = sw_trim(text + type_and_default.items[0].start, type_and_default.items[0].end - type_and_default.items[0].start, false);
    if (type == NULL) {
        free(type_and_default.items);
        free(label);
        return false;
    }
    parameter->label = label;
    parameter->has_default = type_and_default.count > 1;
    parameter->is_variadic = aember_has_suffix(type, "...");
    parameter->is_closure = strstr(type, "->") != NULL;
    free(type);
    free(type_and_default.items);
    return true;
}

bool swift_parameters(const char *signature, swift_parameters_t *parameters) {
    parameters->items = NULL;
    parameters->count = 0;
    size_t length = strlen(signature);
    const char *open = strchr(signature, '(');
    size_t close = 0;
    if (open == NULL || !matching_close(signature, length, (size_t)(open - signature), &close)) {
        return false;
    }
    size_t start = (size_t)(open - signature) + 1;
    char *list = sw_trim(signature + start, close - start, false);
    if (list == NULL) {
        return false;
    }
    bool empty = list[0] == '\0';
    free(list);
    if (empty) {
        return true;
    }
    pieces_t parts = {0};
    split(signature, start, close, ',', &parts);
    if (parts.failed) {
        free(parts.items);
        return false;
    }
    parameters->items = calloc(parts.count, sizeof(swift_parameter_t));
    if (parameters->items == NULL) {
        free(parts.items);
        return false;
    }
    for (size_t index = 0; index < parts.count; index++) {
        char *text = sw_trim(signature + parts.items[index].start, parts.items[index].end - parts.items[index].start, false);
        bool read = text != NULL && read_parameter(text, &parameters->items[parameters->count]);
        free(text);
        if (!read) {
            free(parts.items);
            swift_parameters_free(parameters);
            return false;
        }
        parameters->count++;
    }
    free(parts.items);
    return true;
}

void swift_parameters_free(swift_parameters_t *parameters) {
    for (size_t index = 0; index < parameters->count; index++) {
        free(parameters->items[index].label);
    }
    free(parameters->items);
    parameters->items = NULL;
    parameters->count = 0;
}

// MARK: - Matching

/// @brief Where binding a call's entries to parameters is.
typedef struct binding {
    const swift_parameters_t *parameters;
    /// The next parameter to bind
    size_t next;
    /// The variadic parameter the last argument bound to, or -1
    long variadic;
} binding_t;

/// @brief Binds a label to the next parameter that takes it, skipping
/// parameters that may be left out.
static bool bind(binding_t *binding, const char *label, size_t length) {
    if (length == 1 && label[0] == '_' && binding->variadic >= 0 && (size_t)binding->variadic + 1 == binding->next) {
        return true;
    }
    while (binding->next < binding->parameters->count) {
        const swift_parameter_t *parameter = &binding->parameters->items[binding->next];
        binding->next++;
        if (strlen(parameter->label) == length && strncmp(parameter->label, label, length) == 0) {
            binding->variadic = parameter->is_variadic ? (long)binding->next - 1 : -1;
            return true;
        }
        if (!parameter->has_default && !parameter->is_variadic) {
            return false;
        }
    }
    return false;
}

bool swift_shape_accepts(const char *key, const swift_parameters_t *parameters) {
    binding_t binding = {parameters, 0, -1};
    bool saw_trailing = false;
    size_t count = parameters->count;
    const char *entry = key;
    while (key[0] != '\0') {
        size_t length = strcspn(entry, ",");
        bool closure = length >= 2 && entry[length - 2] == '{' && entry[length - 1] == '}';
        if (!closure) {
            if (!bind(&binding, entry, length)) {
                return false;
            }
        } else if (length > 2 && saw_trailing) {
            if (!bind(&binding, entry, length - 2)) {
                return false;
            }
        } else {
            saw_trailing = true;
            binding.variadic = -1;
            size_t reachable = binding.next;
            long target = -1;
            while (reachable < count) {
                const swift_parameter_t *parameter = &parameters->items[reachable];
                if (parameter->is_closure) {
                    target = (long)reachable;
                    break;
                }
                if (!parameter->has_default && !parameter->is_variadic) {
                    break;
                }
                reachable++;
            }
            if (target < 0) {
                if (binding.next >= count) {
                    return false;
                }
                target = (long)binding.next;
            }
            binding.next = (size_t)target + 1;
        }
        if (entry[length] == '\0') {
            break;
        }
        entry += length + 1;
    }
    for (size_t index = binding.next < count ? binding.next : count; index < count; index++) {
        if (!parameters->items[index].has_default && !parameters->items[index].is_variadic) {
            return false;
        }
    }
    return true;
}

bool swift_signature_accepts(const char *shape, const char *signature) {
    swift_parameters_t parameters;
    if (!swift_parameters(signature, &parameters)) {
        return true;
    }
    bool accepted = swift_shape_accepts(shape, &parameters);
    swift_parameters_free(&parameters);
    return accepted;
}

aember_status_t swift_call_accepts(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *shape = aember_json_get_string(input, "shape");
    const char *signature = aember_json_get_string(input, "signature");
    if (shape == NULL || signature == NULL) {
        aember_json_free(input);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "accepts needs a shape and a signature.");
    }
    bool accepted = swift_signature_accepts(shape, signature);
    aember_json_free(input);
    call->host->reply(call, accepted ? "true" : "false", accepted ? 4 : 5);
    return AEMBER_OK;
}

// MARK: - Reading Calls

/// @brief What a call's reading found.
typedef struct shape {
    aember_buffer_t labels;
    size_t label_count;
    uint32_t *locations;
    size_t location_count;
    size_t location_capacity;
    uint32_t (*folded)[2];
    size_t folded_count;
    size_t folded_capacity;
    bool failed;
} shape_t;

/// @brief Adds a label's location, which isn't a use.
static void add_location(shape_t *shape, uint32_t location) {
    if (shape->location_count == shape->location_capacity) {
        size_t capacity = shape->location_capacity == 0 ? 8 : shape->location_capacity * 2;
        uint32_t *items = realloc(shape->locations, capacity * sizeof(uint32_t));
        if (items == NULL) {
            shape->failed = true;
            return;
        }
        shape->locations = items;
        shape->location_capacity = capacity;
    }
    shape->locations[shape->location_count++] = location;
}

/// @brief Adds a call folded into the one read.
static void add_folded(shape_t *shape, uint32_t start, uint32_t end) {
    if (shape->folded_count == shape->folded_capacity) {
        size_t capacity = shape->folded_capacity == 0 ? 4 : shape->folded_capacity * 2;
        uint32_t (*items)[2] = realloc(shape->folded, capacity * sizeof(*items));
        if (items == NULL) {
            shape->failed = true;
            return;
        }
        shape->folded = items;
        shape->folded_capacity = capacity;
    }
    shape->folded[shape->folded_count][0] = start;
    shape->folded[shape->folded_count][1] = end;
    shape->folded_count++;
}

/// @brief Adds an entry to the shape's key.
static void add_label(shape_t *shape, const char *label, size_t length, bool closure) {
    if (shape->label_count > 0) {
        aember_buffer_append_string(&shape->labels, ",");
    }
    aember_buffer_append(&shape->labels, label, length);
    if (closure) {
        aember_buffer_append_string(&shape->labels, "{}");
    }
    shape->label_count++;
}

/// @brief A node's type, "" for none.
static const char *type_of(aember_call_t *call, aember_node_t node) {
    const char *type = call->host->node_type(call, node);
    return type != NULL ? type : "";
}

/// @brief Whether a node is of a type.
static bool is_type(aember_call_t *call, aember_node_t node, const char *type) {
    return strcmp(type_of(call, node), type) == 0;
}

/// @brief A node's start.
static uint32_t start_of(aember_call_t *call, aember_node_t node) {
    uint32_t start = 0;
    uint32_t end = 0;
    call->host->node_range(call, node, &start, &end);
    return start;
}

/// @brief An identifier's text, without Swift's escaping backticks.
/// @param call The call; its input is the file's text
/// @param node The identifier
/// @param length Set to the text's length
/// @return The text, in the input, or NULL when its range is outside it
static const char *identifier_text(aember_call_t *call, aember_node_t node, size_t *length) {
    uint32_t start = 0;
    uint32_t end = 0;
    call->host->node_range(call, node, &start, &end);
    if (end < start || end > call->input_length) {
        return NULL;
    }
    const char *text = call->input + start;
    size_t size = end - start;
    while (size > 0 && text[0] == '`') {
        text++;
        size--;
    }
    while (size > 0 && text[size - 1] == '`') {
        size--;
    }
    *length = size;
    return text;
}

/// @brief Gets one argument's label, keeping it out of the uses.
static void argument_label(aember_call_t *call, aember_node_t argument, shape_t *shape) {
    const aember_host_t *host = call->host;
    const char *label = NULL;
    size_t label_length = 0;
    uint32_t count = host->node_child_count(call, argument);
    for (uint32_t index = 0; index < count; index++) {
        const char *field = host->node_field_name(call, argument, index);
        if (field == NULL || (strcmp(field, "name") != 0 && strcmp(field, "reference_specifier") != 0)) {
            continue;
        }
        aember_node_t child = host->node_child(call, argument, index);
        add_location(shape, start_of(call, child));
        if (label == NULL) {
            label = identifier_text(call, child, &label_length);
        }
    }
    if (label == NULL) {
        add_label(shape, "_", 1, false);
    } else {
        add_label(shape, label, label_length, false);
    }
}

/// @brief Gets the shape entries of one call suffix, keeping its labels
/// out of the uses.
/// @return false for a subscript
static bool suffix_labels(aember_call_t *call, aember_node_t suffix, shape_t *shape, bool *is_reference) {
    const aember_host_t *host = call->host;
    uint32_t count = host->node_child_count(call, suffix);
    for (uint32_t index = 0; index < count; index++) {
        aember_node_t child = host->node_child(call, suffix, index);
        const char *type = type_of(call, child);
        if (strcmp(type, "value_arguments") == 0) {
            uint32_t arguments = host->node_child_count(call, child);
            if (arguments > 0 && is_type(call, host->node_child(call, child, 0), "[")) {
                return false;
            }
            for (uint32_t j = 0; j < arguments; j++) {
                aember_node_t argument = host->node_child(call, child, j);
                if (!is_type(call, argument, "value_argument")) {
                    continue;
                }
                uint32_t parts = host->node_child_count(call, argument);
                if (parts > 0 && is_type(call, host->node_child(call, argument, parts - 1), ":")) {
                    *is_reference = true;
                }
                argument_label(call, argument, shape);
            }
        } else if (strcmp(type, "lambda_literal") == 0) {
            // A labeled trailing closure follows "label :"
            const char *label = NULL;
            size_t length = 0;
            if (index >= 2) {
                const char *field = host->node_field_name(call, suffix, index - 2);
                if (field != NULL && strcmp(field, "name") == 0) {
                    label = identifier_text(call, host->node_child(call, suffix, index - 2), &length);
                }
            }
            add_label(shape, label != NULL ? label : "", label != NULL ? length : 0, true);
        } else {
            const char *field = host->node_field_name(call, suffix, index);
            if (field != NULL && strcmp(field, "name") == 0) {
                add_location(shape, start_of(call, child));
            }
        }
    }
    return true;
}

/// @brief Finds the identifier a call calls: foo(...) calls foo;
/// a.b.foo(...) and .foo(...) call the last navigation suffix.
/// @return false when the callee isn't a name
static bool callee_name(aember_call_t *call, aember_node_t callee, aember_node_t *name) {
    const aember_host_t *host = call->host;
    const char *type = type_of(call, callee);
    if (strcmp(type, "simple_identifier") == 0) {
        *name = callee;
        return true;
    }
    if (strcmp(type, "navigation_expression") != 0 && strcmp(type, "prefix_expression") != 0) {
        return false;
    }
    uint32_t count = host->node_child_count(call, callee);
    if (count == 0) {
        return false;
    }
    aember_node_t last = host->node_child(call, callee, count - 1);
    if (is_type(call, last, "simple_identifier")) {
        *name = last;
        return true;
    }
    if (!is_type(call, last, "navigation_suffix")) {
        return false;
    }
    uint32_t suffix_count = host->node_child_count(call, last);
    if (suffix_count == 0) {
        return false;
    }
    aember_node_t inner = host->node_child(call, last, suffix_count - 1);
    if (!is_type(call, inner, "simple_identifier")) {
        return false;
    }
    *name = inner;
    return true;
}

/// @brief Replies with what was read of a call.
static aember_status_t reply_shape(aember_call_t *call, shape_t *shape, const char *name, size_t name_length) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "name");
    if (name != NULL) {
        aember_json_string_bytes(&writer, name, name_length);
    } else {
        aember_json_null_value(&writer);
    }
    aember_json_key(&writer, "shape");
    if (name != NULL && shape->labels.data != NULL) {
        aember_json_string_bytes(&writer, shape->labels.data, shape->labels.length);
    } else {
        aember_json_string_value(&writer, "");
    }
    aember_json_key(&writer, "labelLocations");
    aember_json_begin_array(&writer);
    for (size_t index = 0; index < shape->location_count; index++) {
        aember_json_integer_value(&writer, shape->locations[index]);
    }
    aember_json_end_array(&writer);
    aember_json_key(&writer, "foldedCalls");
    aember_json_begin_array(&writer);
    for (size_t index = 0; index < shape->folded_count; index++) {
        aember_json_begin_array(&writer);
        aember_json_integer_value(&writer, shape->folded[index][0]);
        aember_json_integer_value(&writer, shape->folded[index][1]);
        aember_json_end_array(&writer);
    }
    aember_json_end_array(&writer);
    aember_json_end_object(&writer);
    bool failed = shape->failed || shape->labels.failed;
    aember_buffer_free(&shape->labels);
    free(shape->locations);
    free(shape->folded);
    if (failed) {
        aember_json_writer_free(&writer);
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    return aember_json_reply(call, &writer, AEMBER_OK);
}

aember_status_t swift_call_shape(aember_call_t *call, aember_node_t node) {
    const aember_host_t *host = call->host;
    uint32_t count = host->node_child_count(call, node);
    if (count < 2) {
        return aember_reply_null(call);
    }
    aember_node_t callee = host->node_child(call, node, 0);
    aember_node_t suffix = host->node_child(call, node, count - 1);
    if (!is_type(call, suffix, "call_suffix")) {
        return aember_reply_null(call);
    }
    shape_t shape;
    memset(&shape, 0, sizeof(shape));
    aember_buffer_init(&shape.labels);
    // Fold trailing-closure-only suffixes into the call they follow; the
    // suffixes are kept outermost last
    size_t suffix_capacity = 4;
    size_t suffix_count = 1;
    aember_node_t *suffixes = malloc(suffix_capacity * sizeof(aember_node_t));
    if (suffixes == NULL) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    suffixes[0] = suffix;
    for (;;) {
        if (!is_type(call, callee, "call_expression")) {
            break;
        }
        uint32_t first_count = host->node_child_count(call, suffixes[0]);
        if (first_count > 0 && is_type(call, host->node_child(call, suffixes[0], 0), "value_arguments")) {
            break;
        }
        uint32_t callee_count = host->node_child_count(call, callee);
        if (callee_count < 2) {
            break;
        }
        aember_node_t inner = host->node_child(call, callee, callee_count - 1);
        if (!is_type(call, inner, "call_suffix")) {
            break;
        }
        uint32_t start = 0;
        uint32_t end = 0;
        host->node_range(call, callee, &start, &end);
        add_folded(&shape, start, end);
        if (suffix_count == suffix_capacity) {
            suffix_capacity *= 2;
            aember_node_t *grown = realloc(suffixes, suffix_capacity * sizeof(aember_node_t));
            if (grown == NULL) {
                free(suffixes);
                shape.failed = true;
                return reply_shape(call, &shape, NULL, 0);
            }
            suffixes = grown;
        }
        memmove(suffixes + 1, suffixes, suffix_count * sizeof(aember_node_t));
        suffixes[0] = inner;
        suffix_count++;
        callee = host->node_child(call, callee, 0);
    }
    bool is_reference = false;
    for (size_t index = 0; index < suffix_count; index++) {
        if (!suffix_labels(call, suffixes[index], &shape, &is_reference)) {
            free(suffixes);
            return reply_shape(call, &shape, NULL, 0);
        }
    }
    free(suffixes);
    aember_node_t name_node;
    if (is_reference || !callee_name(call, callee, &name_node)) {
        return reply_shape(call, &shape, NULL, 0);
    }
    size_t name_length = 0;
    const char *name = identifier_text(call, name_node, &name_length);
    if (name == NULL || name_length == 0) {
        return reply_shape(call, &shape, NULL, 0);
    }
    add_location(&shape, start_of(call, name_node));
    return reply_shape(call, &shape, name, name_length);
}
