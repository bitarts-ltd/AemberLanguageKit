/**
    @file swift_call_shape_reader_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for swift_call_shape.c's reader of calls in a syntax tree.
    @details
    The cases of the Swift pack's SwiftCallShapeReaderTests: text is parsed
    with the pack's grammar and tree-sitter runtime, and every
    call_expression is read in document order through a host whose node
    functions wrap tree-sitter's nodes, skipping those folded into an outer
    call, as the code graph's walk does. Calls by labels and trailing
    closures, compound-name references and subscripts, label locations,
    and accepts with its input as JSON.
*/

#define _POSIX_C_SOURCE 200809L

#include "swift_call_shape.h"
#include "swift_syntax.h"
#include "test_support.h"

// MARK: - The Host

/// The last reply
static char *reply_text = NULL;

/// @brief Keeps a call's reply.
static void host_reply(aember_call_t *call, const char *json, size_t length) {
    (void)call;
    free(reply_text);
    reply_text = malloc(length + 1);
    memcpy(reply_text, json, length);
    reply_text[length] = '\0';
}

/// @brief A tree-sitter node as the host's opaque node.
static aember_node_t wrap(TSNode node) {
    aember_node_t wrapped;
    memset(&wrapped, 0, sizeof(wrapped));
    memcpy(&wrapped, &node, sizeof(node));
    return wrapped;
}

/// @brief The tree-sitter node in a host's node.
static TSNode unwrap(aember_node_t node) {
    TSNode unwrapped;
    memcpy(&unwrapped, &node, sizeof(unwrapped));
    return unwrapped;
}

/// @brief A node's type.
static const char *host_node_type(aember_call_t *call, aember_node_t node) {
    (void)call;
    return ts_node_type(unwrap(node));
}

/// @brief A node's byte range.
static void host_node_range(aember_call_t *call, aember_node_t node, uint32_t *start, uint32_t *end) {
    (void)call;
    *start = ts_node_start_byte(unwrap(node));
    *end = ts_node_end_byte(unwrap(node));
}

/// @brief How many children a node has.
static uint32_t host_node_child_count(aember_call_t *call, aember_node_t node) {
    (void)call;
    return ts_node_child_count(unwrap(node));
}

/// @brief A node's child.
static aember_node_t host_node_child(aember_call_t *call, aember_node_t node, uint32_t index) {
    (void)call;
    return wrap(ts_node_child(unwrap(node), index));
}

/// @brief A child's field.
static const char *host_node_field_name(aember_call_t *call, aember_node_t node, uint32_t index) {
    (void)call;
    return ts_node_field_name_for_child(unwrap(node), index);
}

/// @brief The host: replies and syntax nodes only.
static aember_host_t host;

/// @brief Fills in the host.
static void host_init(void) {
    memset(&host, 0, sizeof(host));
    host.reply = host_reply;
    host.node_type = host_node_type;
    host.node_range = host_node_range;
    host.node_child_count = host_node_child_count;
    host.node_child = host_node_child;
    host.node_field_name = host_node_field_name;
}

// MARK: - Reading Calls

#define MAX_SHAPES 16

/// @brief The calls read in a text: each reply, and the folded ranges.
typedef struct shapes {
    aember_json_t *items[MAX_SHAPES];
    size_t count;
    uint32_t folded[MAX_SHAPES][2];
    size_t folded_count;
} shapes_t;

/// @brief Whether a node's range was folded into an earlier call.
static bool is_folded(const shapes_t *shapes, TSNode node) {
    for (size_t i = 0; i < shapes->folded_count; i++) {
        if (shapes->folded[i][0] == ts_node_start_byte(node) && shapes->folded[i][1] == ts_node_end_byte(node)) {
            return true;
        }
    }
    return false;
}

/// @brief Reads the calls under a node in document order.
static void walk(aember_call_t *call, TSNode node, shapes_t *shapes) {
    if (strcmp(ts_node_type(node), "call_expression") == 0 && !is_folded(shapes, node)) {
        CHECK(swift_call_shape(call, wrap(node)) == AEMBER_OK);
        aember_json_t *shape = json(reply_text);
        if (aember_json_type(shape) == AEMBER_JSON_OBJECT && shapes->count < MAX_SHAPES) {
            const aember_json_t *folded = aember_json_get(shape, "foldedCalls");
            for (size_t i = 0; i < aember_json_count(folded) && shapes->folded_count < MAX_SHAPES; i++) {
                const aember_json_t *range = aember_json_at(folded, i);
                shapes->folded[shapes->folded_count][0] = (uint32_t)aember_json_integer(aember_json_at(range, 0), 0);
                shapes->folded[shapes->folded_count][1] = (uint32_t)aember_json_integer(aember_json_at(range, 1), 0);
                shapes->folded_count++;
            }
            shapes->items[shapes->count++] = shape;
        } else {
            aember_json_free(shape);
        }
    }
    for (uint32_t i = 0; i < ts_node_child_count(node); i++) {
        walk(call, ts_node_child(node, i), shapes);
    }
}

/// @brief The calls in a text.
static void calls_in(const char *source, shapes_t *shapes) {
    memset(shapes, 0, sizeof(*shapes));
    TSParser *parser = ts_parser_new();
    CHECK(ts_parser_set_language(parser, tree_sitter_swift()));
    TSTree *tree = ts_parser_parse_string(parser, NULL, source, (uint32_t)strlen(source));
    CHECK(tree != NULL);
    aember_call_t call = {&host, source, strlen(source), NULL, NULL};
    walk(&call, ts_tree_root_node(tree), shapes);
    ts_tree_delete(tree);
    ts_parser_delete(parser);
}

/// @brief Frees the calls read.
static void shapes_free(shapes_t *shapes) {
    for (size_t i = 0; i < shapes->count; i++) {
        aember_json_free(shapes->items[i]);
    }
}

// MARK: - Tests

/// @brief Calls by their labels and trailing closures.
static void test_calls_by_labels_and_trailing_closures(void) {
    shapes_t shapes;
    calls_in("f(x, at: y) { }\na.b.bar(named: 1)\n", &shapes);
    CHECK(shapes.count == 2);
    if (shapes.count == 2) {
        CHECK(same(aember_json_get_string(shapes.items[0], "name"), "f"));
        CHECK(same(aember_json_get_string(shapes.items[1], "name"), "bar"));
        CHECK(same(aember_json_get_string(shapes.items[0], "shape"), "_,at,{}"));
        CHECK(same(aember_json_get_string(shapes.items[1], "shape"), "named"));
    }
    shapes_free(&shapes);
    // No arguments is ""
    calls_in("f()\n", &shapes);
    CHECK(shapes.count == 1 && same(aember_json_get_string(shapes.items[0], "shape"), ""));
    shapes_free(&shapes);
}

/// @brief Compound-name references and subscripts aren't calls.
static void test_references_and_subscripts_are_not_counted(void) {
    shapes_t shapes;
    calls_in("let g = foo(_:in:)\nlet v = list[0]\n", &shapes);
    for (size_t i = 0; i < shapes.count; i++) {
        CHECK(aember_json_is_null(aember_json_get(shapes.items[i], "name")));
    }
    shapes_free(&shapes);
}

/// @brief Labels are located, so they aren't counted as uses.
static void test_labels_are_not_uses(void) {
    const char *source = "load(at: path)\n";
    shapes_t shapes;
    calls_in(source, &shapes);
    CHECK(shapes.count >= 1);
    if (shapes.count >= 1) {
        const aember_json_t *locations = aember_json_get(shapes.items[0], "labelLocations");
        bool load = false;
        bool at = false;
        size_t others = 0;
        for (size_t i = 0; i < aember_json_count(locations); i++) {
            int64_t location = aember_json_integer(aember_json_at(locations, i), -1);
            if (location == 0) {
                load = true;
            } else if (location == 5) {
                at = true;
            } else {
                others++;
            }
        }
        CHECK(load && at && others == 0);
    }
    shapes_free(&shapes);
}

/// @brief Whether accepts answers true for input.
static bool accepted(const char *input) {
    aember_call_t call = {&host, input, strlen(input), NULL, NULL};
    CHECK(swift_call_accepts(&call) == AEMBER_OK);
    return same(reply_text, "true");
}

/// @brief Calls are accepted by their labels.
static void test_accepts_by_labels(void) {
    CHECK(accepted("{\"shape\": \"at\", \"signature\": \"(at url: URL) -> Data\"}"));
    CHECK(!accepted("{\"shape\": \"named\", \"signature\": \"(at url: URL) -> Data\"}"));
    CHECK(accepted("{\"shape\": \"anything\", \"signature\": \"not a signature\"}"));
    const char *missing = "{}";
    aember_call_t call = {&host, missing, strlen(missing), NULL, NULL};
    CHECK(swift_call_accepts(&call) == AEMBER_FAILED);
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    host_init();
    test_calls_by_labels_and_trailing_closures();
    test_references_and_subscripts_are_not_counted();
    test_labels_are_not_uses();
    test_accepts_by_labels();
    free(reply_text);
    return finish("swift_call_shape_reader_test");
}
