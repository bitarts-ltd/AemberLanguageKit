/**
    @file node_test_support.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief What the package backends' tests share.
    @details
    Graphs as their JSON, commands asked of a backend's command function,
    and a step's executable and arguments compared with a list.
*/

#ifndef NODE_TEST_SUPPORT_H
#define NODE_TEST_SUPPORT_H

#include "lockfile_text.h"
#include "node_backends.h"
#include "node_graph.h"
#include "test_host.h"
#include "test_support.h"

/// @brief A graph as the JSON a backend replies, and frees the graph.
/// @return The JSON, to free
static inline aember_json_t *graph_json(node_graph_t *graph) {
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    node_graph_write(&writer, graph);
    node_graph_free(graph);
    return written(&writer);
}

/// @brief Whether a command has one step, its executable and arguments
/// the NULL-ended strings.
static inline bool command_is(const aember_json_t *command, const char *const *expected) {
    const aember_json_t *steps = aember_json_get(command, "steps");
    if (aember_json_count(steps) != 1) {
        return false;
    }
    const aember_json_t *step = aember_json_at(steps, 0);
    return same(aember_json_get_string(step, "executable"), expected[0]) && strings_are(aember_json_get(step, "arguments"), expected + 1);
}

/// @brief Asks a backend's command function for a change's command.
/// @param function The function
/// @param manifest The manifest's path
/// @param change The change, JSON
/// @param graph The graph, JSON
/// @param member The member, JSON, or NULL for the root
/// @param status Set to what the function returned
/// @return The reply, to free
static inline aember_json_t *command_for(aember_call_fn function, const char *manifest, const char *change, const char *graph, const char *member, aember_status_t *status) {
    char *input = aember_format("{\"manifest\": \"%s\", \"change\": %s, \"graph\": %s, \"manifestText\": \"{}\", \"member\": %s}", manifest, change, graph != NULL ? graph : "null", member != NULL ? member : "null");
    aember_json_t *reply = test_host_invoke(function, input, status);
    free(input);
    return reply;
}

/// @brief Whether a reply is an error with a code.
static inline bool error_is(const aember_json_t *reply, const char *code) {
    return same(aember_json_get_string(reply, "error"), code) && aember_json_get_string(reply, "message") != NULL;
}

#endif
