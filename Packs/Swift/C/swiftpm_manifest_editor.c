/**
    @file swiftpm_manifest_editor.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Takes a dependency out of a Package.swift's text.
    @details
    The port of ../Sources/SwiftPMManifestEditor.swift and the part of
    ../Sources/SyntaxTree.swift it uses; see swiftpm_manifest_editor.h.
    The manifest is parsed as UTF-8 with the grammar and runtime
    compiled into the pack. Paths are compared standardized; the Swift
    resolved symbolic links too, which needs the files.
*/

#include "swiftpm_manifest_editor.h"
#include "swift_common.h"
#include "swift_syntax.h"

#include <stdlib.h>
#include <string.h>

// MARK: - Ranges

void swiftpm_ranges_add(swiftpm_ranges_t *ranges, size_t start, size_t end) {
    if (ranges->failed) {
        return;
    }
    if (ranges->count == ranges->capacity) {
        size_t capacity = ranges->capacity == 0 ? 8 : ranges->capacity * 2;
        swiftpm_range_t *items = realloc(ranges->items, capacity * sizeof(swiftpm_range_t));
        if (items == NULL) {
            ranges->failed = true;
            return;
        }
        ranges->items = items;
        ranges->capacity = capacity;
    }
    ranges->items[ranges->count].start = start;
    ranges->items[ranges->count].end = end;
    ranges->count++;
}

void swiftpm_ranges_free(swiftpm_ranges_t *ranges) {
    free(ranges->items);
    memset(ranges, 0, sizeof(*ranges));
}

/// @brief Orders ranges by start, for qsort.
static int compare_ranges(const void *a, const void *b) {
    const swiftpm_range_t *left = a;
    const swiftpm_range_t *right = b;
    if (left->start != right->start) {
        return left->start < right->start ? -1 : 1;
    }
    return 0;
}

void swiftpm_ranges_merge(swiftpm_ranges_t *ranges) {
    if (ranges->count < 2) {
        return;
    }
    qsort(ranges->items, ranges->count, sizeof(swiftpm_range_t), compare_ranges);
    size_t kept = 0;
    for (size_t index = 1; index < ranges->count; index++) {
        swiftpm_range_t *last = &ranges->items[kept];
        swiftpm_range_t range = ranges->items[index];
        if (range.start <= last->end) {
            if (range.end > last->end) {
                last->end = range.end;
            }
        } else {
            ranges->items[++kept] = range;
        }
    }
    ranges->count = kept + 1;
}

char *swiftpm_ranges_apply(const swiftpm_ranges_t *ranges, const char *text, size_t length) {
    aember_buffer_t result;
    aember_buffer_init(&result);
    size_t at = 0;
    for (size_t index = 0; index < ranges->count; index++) {
        swiftpm_range_t range = ranges->items[index];
        if (range.start > at) {
            aember_buffer_append(&result, text + at, range.start - at);
        }
        if (range.end > at) {
            at = range.end;
        }
    }
    if (at < length) {
        aember_buffer_append(&result, text + at, length - at);
    }
    if (result.data == NULL && !result.failed) {
        return aember_copy("", 0);
    }
    return aember_buffer_take(&result);
}

// MARK: - The Syntax Tree

/// @brief Nodes, growing.
typedef struct nodes {
    TSNode *items;
    size_t count;
    size_t capacity;
    bool failed;
} nodes_t;

/// @brief Adds a node.
static void nodes_add(nodes_t *nodes, TSNode node) {
    if (nodes->failed) {
        return;
    }
    if (nodes->count == nodes->capacity) {
        size_t capacity = nodes->capacity == 0 ? 16 : nodes->capacity * 2;
        TSNode *items = realloc(nodes->items, capacity * sizeof(TSNode));
        if (items == NULL) {
            nodes->failed = true;
            return;
        }
        nodes->items = items;
        nodes->capacity = capacity;
    }
    nodes->items[nodes->count++] = node;
}

/// @brief A parsed Package.swift and what the editor asks of it.
typedef struct tree {
    const char *text;
    size_t length;
    TSParser *parser;
    TSTree *tree;
    TSNode root;
    /// Every call in the manifest, in order
    nodes_t calls;
    /// Whether tree-sitter found a syntax error
    bool has_error;
} tree_t;

/// @brief One argument of a call: its label, if any, and its value.
typedef struct argument {
    bool has_label;
    TSNode label;
    TSNode value;
} argument_t;

/// @brief A call's arguments.
typedef struct arguments {
    argument_t *items;
    size_t count;
} arguments_t;

/// @brief A node's type, "" for none.
static const char *type_of(TSNode node) {
    const char *type = ts_node_type(node);
    return type != NULL ? type : "";
}

/// @brief Whether a node is of a type.
static bool is_type(TSNode node, const char *type) {
    return strcmp(type_of(node), type) == 0;
}

/// @brief Whether a node is a comment.
static bool is_comment(TSNode node) {
    return is_type(node, "comment") || is_type(node, "multiline_comment");
}

/// @brief Collects the calls, and whether the tree has an error.
static void walk(tree_t *tree, TSNode node) {
    if (is_type(node, "ERROR") || ts_node_is_missing(node)) {
        tree->has_error = true;
    }
    if (is_type(node, "call_expression")) {
        nodes_add(&tree->calls, node);
    }
    uint32_t count = ts_node_child_count(node);
    for (uint32_t index = 0; index < count; index++) {
        walk(tree, ts_node_child(node, index));
    }
}

/// @brief Parses a manifest.
/// @return false when it can't be parsed
static bool tree_parse(tree_t *tree, const char *text, size_t length) {
    memset(tree, 0, sizeof(*tree));
    tree->text = text;
    tree->length = length;
    if (length > UINT32_MAX) {
        return false;
    }
    tree->parser = ts_parser_new();
    if (tree->parser == NULL || !ts_parser_set_language(tree->parser, tree_sitter_swift())) {
        return false;
    }
    tree->tree = ts_parser_parse_string(tree->parser, NULL, text, (uint32_t)length);
    if (tree->tree == NULL) {
        return false;
    }
    tree->root = ts_tree_root_node(tree->tree);
    if (ts_node_is_null(tree->root)) {
        return false;
    }
    walk(tree, tree->root);
    return !tree->calls.failed;
}

/// @brief Frees a parsed manifest.
static void tree_free(tree_t *tree) {
    free(tree->calls.items);
    if (tree->tree != NULL) {
        ts_tree_delete(tree->tree);
    }
    if (tree->parser != NULL) {
        ts_parser_delete(tree->parser);
    }
}

/// @brief Whether a node's text is a string.
static bool text_is(const tree_t *tree, TSNode node, const char *wanted) {
    uint32_t start = ts_node_start_byte(node);
    uint32_t end = ts_node_end_byte(node);
    size_t length = strlen(wanted);
    return end >= start && end - start == length && end <= tree->length && strncmp(tree->text + start, wanted, length) == 0;
}

/// @brief Whether two nodes cover the same text.
static bool same_range(TSNode a, TSNode b) {
    return ts_node_start_byte(a) == ts_node_start_byte(b) && ts_node_end_byte(a) == ts_node_end_byte(b);
}

/// @brief The name a call calls: "Package" for Package(...), ".package"
/// for .package(...) and Package.Dependency.package(...).
/// @param name Set to the name's node
/// @param dotted Set to whether the name takes a leading "."
/// @return false when the node isn't a call, or calls no name
static bool callee(TSNode node, TSNode *name, bool *dotted) {
    if (!is_type(node, "call_expression") || ts_node_child_count(node) == 0) {
        return false;
    }
    TSNode called = ts_node_child(node, 0);
    if (is_type(called, "simple_identifier")) {
        *name = called;
        *dotted = false;
        return true;
    }
    bool prefix = is_type(called, "prefix_expression");
    if (!prefix && !is_type(called, "navigation_expression")) {
        return false;
    }
    // The last simple_identifier (a prefix) or navigation_suffix child
    TSNode found = {{0}, NULL, NULL};
    bool has = false;
    uint32_t count = ts_node_child_count(called);
    for (uint32_t index = count; index > 0; index--) {
        TSNode child = ts_node_child(called, index - 1);
        if (is_type(child, prefix ? "simple_identifier" : "navigation_suffix")) {
            found = child;
            has = true;
            break;
        }
    }
    if (!has) {
        return false;
    }
    if (!prefix) {
        has = false;
        uint32_t suffix_count = ts_node_child_count(found);
        for (uint32_t index = suffix_count; index > 0; index--) {
            TSNode child = ts_node_child(found, index - 1);
            if (is_type(child, "simple_identifier")) {
                found = child;
                has = true;
                break;
            }
        }
        if (!has) {
            return false;
        }
    }
    *name = found;
    *dotted = true;
    return true;
}

/// @brief Whether a node is a call of a name.
/// @param tree The manifest
/// @param node The node
/// @param wanted The name, with a leading "." for .name(...)
static bool callee_is(const tree_t *tree, TSNode node, const char *wanted) {
    TSNode name;
    bool dotted = false;
    if (!callee(node, &name, &dotted)) {
        return false;
    }
    if (dotted) {
        return wanted[0] == '.' && text_is(tree, name, wanted + 1);
    }
    return text_is(tree, name, wanted);
}

/// @brief A call's arguments in parentheses, in order; none for other
/// nodes.
static bool arguments_of(TSNode call, arguments_t *arguments) {
    arguments->items = NULL;
    arguments->count = 0;
    if (!is_type(call, "call_expression")) {
        return true;
    }
    TSNode suffix = {{0}, NULL, NULL};
    bool has_suffix = false;
    uint32_t count = ts_node_child_count(call);
    for (uint32_t index = 0; index < count && !has_suffix; index++) {
        TSNode child = ts_node_child(call, index);
        if (is_type(child, "call_suffix")) {
            suffix = child;
            has_suffix = true;
        }
    }
    if (!has_suffix) {
        return true;
    }
    TSNode list = {{0}, NULL, NULL};
    bool has_list = false;
    count = ts_node_child_count(suffix);
    for (uint32_t index = 0; index < count && !has_list; index++) {
        TSNode child = ts_node_child(suffix, index);
        if (is_type(child, "value_arguments")) {
            list = child;
            has_list = true;
        }
    }
    if (!has_list) {
        return true;
    }
    count = ts_node_child_count(list);
    if (count == 0) {
        return true;
    }
    arguments->items = calloc(count, sizeof(argument_t));
    if (arguments->items == NULL) {
        return false;
    }
    for (uint32_t index = 0; index < count; index++) {
        TSNode argument = ts_node_child(list, index);
        if (!is_type(argument, "value_argument")) {
            continue;
        }
        argument_t found;
        memset(&found, 0, sizeof(found));
        bool has_value = false;
        uint32_t parts = ts_node_child_count(argument);
        for (uint32_t part = 0; part < parts; part++) {
            TSNode child = ts_node_child(argument, part);
            if (!ts_node_is_named(child)) {
                continue;
            }
            if (is_type(child, "value_argument_label")) {
                if (!found.has_label) {
                    found.label = child;
                    found.has_label = true;
                }
            } else {
                found.value = child;
                has_value = true;
            }
        }
        if (has_value) {
            arguments->items[arguments->count++] = found;
        }
    }
    return true;
}

/// @brief The first argument with a label.
static const argument_t *argument_labeled(const tree_t *tree, const arguments_t *arguments, const char *label) {
    for (size_t index = 0; index < arguments->count; index++) {
        if (arguments->items[index].has_label && text_is(tree, arguments->items[index].label, label)) {
            return &arguments->items[index];
        }
    }
    return NULL;
}

/// @brief An array literal's elements, comments left out.
static void elements_of(TSNode array, nodes_t *elements) {
    uint32_t count = ts_node_child_count(array);
    for (uint32_t index = 0; index < count; index++) {
        TSNode child = ts_node_child(array, index);
        if (ts_node_is_named(child) && !is_comment(child)) {
            nodes_add(elements, child);
        }
    }
}

/// @brief A string literal's text, when it is one plain string.
/// @return The text, or NULL for anything else, an interpolated or
/// escaped string included, or out of memory
static char *string_value(const tree_t *tree, TSNode node) {
    if (!is_type(node, "line_string_literal")) {
        return NULL;
    }
    aember_buffer_t value;
    aember_buffer_init(&value);
    uint32_t count = ts_node_child_count(node);
    for (uint32_t index = 0; index < count; index++) {
        TSNode part = ts_node_child(node, index);
        if (!ts_node_is_named(part)) {
            continue;
        }
        if (!is_type(part, "line_str_text")) {
            aember_buffer_free(&value);
            return NULL;
        }
        uint32_t start = ts_node_start_byte(part);
        uint32_t end = ts_node_end_byte(part);
        if (end > tree->length || end < start) {
            aember_buffer_free(&value);
            return NULL;
        }
        aember_buffer_append(&value, tree->text + start, end - start);
    }
    if (value.failed) {
        aember_buffer_free(&value);
        return NULL;
    }
    if (value.data == NULL) {
        return aember_copy("", 0);
    }
    return aember_buffer_take(&value);
}

/// @brief An argument's string value, lowercased.
static char *lowered_value(const tree_t *tree, const argument_t *argument) {
    if (argument == NULL) {
        return NULL;
    }
    char *value = string_value(tree, argument->value);
    if (value == NULL) {
        return NULL;
    }
    char *lowered = sw_lowercase(value);
    free(value);
    return lowered;
}

/// @brief Where the line holding a position starts.
static size_t line_start(const tree_t *tree, size_t position) {
    while (position > 0 && tree->text[position - 1] != '\n') {
        position--;
    }
    return position;
}

/// @brief Where the line holding a position ends, before its line break.
static size_t line_end(const tree_t *tree, size_t position) {
    while (position < tree->length && tree->text[position] != '\n') {
        position++;
    }
    return position;
}

/// @brief Whether a range holds only spaces and tabs.
static bool is_blank(const tree_t *tree, size_t start, size_t end) {
    for (size_t index = start; index < end; index++) {
        if (tree->text[index] != ' ' && tree->text[index] != '\t') {
            return false;
        }
    }
    return true;
}

/// @brief The range that removes an element from an array.
/// @details
/// The element with the comma after it, else (the last element, written
/// without a trailing comma) the comma before it. When the element
/// starts its line, a // comment after it on its last line goes too, and
/// when nothing else is left on its lines, the lines go.
static void removal_range(const tree_t *tree, TSNode element, TSNode array, swiftpm_ranges_t *ranges) {
    size_t start = ts_node_start_byte(element);
    size_t end = ts_node_end_byte(element);
    bool took_comma = false;
    nodes_t all = {0};
    uint32_t count = ts_node_child_count(array);
    for (uint32_t index = 0; index < count; index++) {
        TSNode child = ts_node_child(array, index);
        if (!is_comment(child)) {
            nodes_add(&all, child);
        }
    }
    for (size_t index = 0; index < all.count; index++) {
        if (!same_range(all.items[index], element)) {
            continue;
        }
        if (index + 1 < all.count && is_type(all.items[index + 1], ",")) {
            end = ts_node_end_byte(all.items[index + 1]);
            took_comma = true;
        } else if (index > 0 && is_type(all.items[index - 1], ",")) {
            start = ts_node_start_byte(all.items[index - 1]);
        }
        break;
    }
    free(all.items);
    size_t element_start = ts_node_start_byte(element);
    size_t element_line = line_start(tree, element_start);
    bool starts_line = is_blank(tree, element_line, element_start);
    size_t end_of_line = line_end(tree, end);
    // What follows on the line, trimmed
    size_t rest = end;
    while (rest < end_of_line && sw_is_space((unsigned char)tree->text[rest])) {
        rest++;
    }
    size_t rest_end = end_of_line;
    while (rest_end > rest && sw_is_space((unsigned char)tree->text[rest_end - 1])) {
        rest_end--;
    }
    bool rest_empty = rest == rest_end;
    bool rest_comment = rest_end - rest >= 2 && tree->text[rest] == '/' && tree->text[rest + 1] == '/';
    if (starts_line && (rest_empty || rest_comment)) {
        end = end_of_line;
        size_t start_line = line_start(tree, start);
        if (is_blank(tree, start_line, start)) {
            start = start_line;
            if (end < tree->length) {
                end++;
            }
        }
    } else if (took_comma) {
        // The space after the comma, before the next element
        while (end < end_of_line && (tree->text[end] == ' ' || tree->text[end] == '\t')) {
            end++;
        }
    }
    swiftpm_ranges_add(ranges, start, end);
}

// MARK: - Removing

/// @brief The calls that declare a target, whose dependencies may name a
/// package's product by a bare string.
static const char *const target_callees[] = {".target", ".executableTarget", ".testTarget", ".plugin", ".macro", ".systemLibrary", ".binaryTarget", NULL};

/// @brief A path standardized, a relative one taken from a folder.
static char *standardized(const char *path, const char *folder) {
    if (path[0] == '/') {
        return sw_standardize_path(path);
    }
    char *joined = aember_format("%s/%s", folder, path);
    if (joined == NULL) {
        return NULL;
    }
    char *result = sw_standardize_path(joined);
    free(joined);
    return result;
}

/// @brief Whether text, lowercased, is the identity.
static bool identity_is(const char *value, const char *identity) {
    char *found = sw_package_identity(value);
    bool same = found != NULL && strcmp(found, identity) == 0;
    free(found);
    return same;
}

/// @brief Whether a .package(...) call declares a dependency: its url:,
/// path: or id: is the dependency's.
static bool declares(const swiftpm_removal_t *dependency, const char *identity, const arguments_t *arguments, const tree_t *tree, const char *folder) {
    for (size_t index = 0; index < arguments->count; index++) {
        const argument_t *argument = &arguments->items[index];
        if (!argument->has_label) {
            continue;
        }
        char *value = string_value(tree, argument->value);
        if (value == NULL) {
            continue;
        }
        bool found = false;
        if (text_is(tree, argument->label, "url")) {
            found = (dependency->location != NULL && strcmp(value, dependency->location) == 0) || identity_is(value, identity);
        } else if (text_is(tree, argument->label, "path")) {
            char *path = standardized(value, folder);
            char *target = dependency->location != NULL ? sw_standardize_path(dependency->location) : NULL;
            found = (path != NULL && target != NULL && strcmp(path, target) == 0) || identity_is(value, identity);
            free(path);
            free(target);
        } else if (text_is(tree, argument->label, "id")) {
            char *lowered = sw_lowercase(value);
            found = lowered != NULL && strcmp(lowered, identity) == 0;
            free(lowered);
        }
        free(value);
        if (found) {
            return true;
        }
    }
    return false;
}

/// @brief Whether a .product(...) call names one of the package's names
/// in its package: argument.
static bool product_names(const tree_t *tree, TSNode call, const aember_strings_t *names) {
    if (!callee_is(tree, call, ".product")) {
        return false;
    }
    arguments_t arguments;
    if (!arguments_of(call, &arguments)) {
        return false;
    }
    char *named = lowered_value(tree, argument_labeled(tree, &arguments, "package"));
    bool found = named != NULL && aember_strings_contains(names, named);
    free(named);
    free(arguments.items);
    return found;
}

/// @brief Every node of a type, in order.
static void nodes_of_type(TSNode node, const char *wanted, nodes_t *found) {
    if (is_type(node, wanted)) {
        nodes_add(found, node);
    }
    uint32_t count = ts_node_child_count(node);
    for (uint32_t index = 0; index < count; index++) {
        nodes_of_type(ts_node_child(node, index), wanted, found);
    }
}

/// @brief The array literal of a call's argument with a label.
static bool array_argument(const tree_t *tree, TSNode call, const char *label, TSNode *array) {
    arguments_t arguments;
    if (!arguments_of(call, &arguments)) {
        return false;
    }
    const argument_t *argument = argument_labeled(tree, &arguments, label);
    bool found = argument != NULL && is_type(argument->value, "array_literal");
    if (found) {
        *array = argument->value;
    }
    free(arguments.items);
    return found;
}

/// @brief The uses of a package's products to remove: .product calls
/// naming it in arrays, and bare names in targets' dependencies.
/// @return false when a .product naming it isn't an array's element
static bool product_ranges(const tree_t *tree, const aember_strings_t *names, TSNode package, swiftpm_ranges_t *ranges) {
    // Targets of the manifest, whose names a bare string may mean
    aember_strings_t target_names;
    aember_strings_init(&target_names);
    TSNode targets;
    if (array_argument(tree, package, "targets", &targets)) {
        nodes_t elements = {0};
        elements_of(targets, &elements);
        for (size_t index = 0; index < elements.count; index++) {
            arguments_t arguments;
            if (!arguments_of(elements.items[index], &arguments)) {
                continue;
            }
            char *name = lowered_value(tree, argument_labeled(tree, &arguments, "name"));
            if (name != NULL) {
                aember_strings_add_owned(&target_names, name);
            }
            free(arguments.items);
        }
        free(elements.items);
    }
    size_t removed = 0;
    nodes_t arrays = {0};
    nodes_of_type(tree->root, "array_literal", &arrays);
    for (size_t index = 0; index < arrays.count; index++) {
        nodes_t elements = {0};
        elements_of(arrays.items[index], &elements);
        for (size_t element = 0; element < elements.count; element++) {
            if (product_names(tree, elements.items[element], names)) {
                removal_range(tree, elements.items[element], arrays.items[index], ranges);
                removed++;
            }
        }
        free(elements.items);
    }
    free(arrays.items);
    size_t all = 0;
    for (size_t index = 0; index < tree->calls.count; index++) {
        if (product_names(tree, tree->calls.items[index], names)) {
            all++;
        }
    }
    if (all != removed) {
        aember_strings_free(&target_names);
        return false;
    }
    // Bare names in targets' dependencies
    for (size_t index = 0; index < tree->calls.count; index++) {
        TSNode call = tree->calls.items[index];
        bool is_target = false;
        for (size_t kind = 0; target_callees[kind] != NULL && !is_target; kind++) {
            is_target = callee_is(tree, call, target_callees[kind]);
        }
        TSNode list;
        if (!is_target || !array_argument(tree, call, "dependencies", &list)) {
            continue;
        }
        nodes_t elements = {0};
        elements_of(list, &elements);
        for (size_t element = 0; element < elements.count; element++) {
            TSNode item = elements.items[element];
            char *name = NULL;
            if (is_type(item, "line_string_literal")) {
                char *value = string_value(tree, item);
                name = value != NULL ? sw_lowercase(value) : NULL;
                free(value);
            } else if (callee_is(tree, item, ".byName")) {
                arguments_t arguments;
                if (arguments_of(item, &arguments)) {
                    name = lowered_value(tree, argument_labeled(tree, &arguments, "name"));
                    free(arguments.items);
                }
            }
            if (name != NULL && aember_strings_contains(names, name) && !aember_strings_contains(&target_names, name)) {
                removal_range(tree, item, list, ranges);
            }
            free(name);
        }
        free(elements.items);
    }
    aember_strings_free(&target_names);
    return true;
}

bool swiftpm_removal_ranges(const swiftpm_removal_t *dependency, const char *manifest, size_t length, const char *folder, bool products, swiftpm_ranges_t *ranges) {
    memset(ranges, 0, sizeof(*ranges));
    tree_t tree;
    if (!tree_parse(&tree, manifest, length) || tree.has_error) {
        tree_free(&tree);
        return false;
    }
    bool has_package = false;
    TSNode package = {{0}, NULL, NULL};
    for (size_t index = 0; index < tree.calls.count && !has_package; index++) {
        if (callee_is(&tree, tree.calls.items[index], "Package")) {
            package = tree.calls.items[index];
            has_package = true;
        }
    }
    TSNode list;
    if (!has_package || !array_argument(&tree, package, "dependencies", &list)) {
        tree_free(&tree);
        return false;
    }
    char *identity = sw_lowercase(dependency->name);
    aember_strings_t names;
    aember_strings_init(&names);
    aember_strings_add(&names, identity != NULL ? identity : "");
    nodes_t elements = {0};
    elements_of(list, &elements);
    for (size_t index = 0; index < elements.count && identity != NULL; index++) {
        TSNode element = elements.items[index];
        if (!callee_is(&tree, element, ".package")) {
            continue;
        }
        arguments_t arguments;
        if (!arguments_of(element, &arguments)) {
            continue;
        }
        if (declares(dependency, identity, &arguments, &tree, folder)) {
            char *name = lowered_value(&tree, argument_labeled(&tree, &arguments, "name"));
            if (name != NULL && !aember_strings_contains(&names, name)) {
                aember_strings_add(&names, name);
            }
            free(name);
            removal_range(&tree, element, list, ranges);
        }
        free(arguments.items);
    }
    free(elements.items);
    bool found = identity != NULL && ranges->count > 0;
    if (found && products) {
        found = product_ranges(&tree, &names, package, ranges);
    }
    free(identity);
    aember_strings_free(&names);
    tree_free(&tree);
    if (!found || ranges->failed) {
        swiftpm_ranges_free(ranges);
        return false;
    }
    swiftpm_ranges_merge(ranges);
    return true;
}

char *swiftpm_manifest_removing(const swiftpm_removal_t *dependency, const char *manifest, size_t length, const char *folder, bool products) {
    swiftpm_ranges_t ranges;
    if (!swiftpm_removal_ranges(dependency, manifest, length, folder, products, &ranges)) {
        return NULL;
    }
    char *text = swiftpm_ranges_apply(&ranges, manifest, length);
    swiftpm_ranges_free(&ranges);
    return text;
}
