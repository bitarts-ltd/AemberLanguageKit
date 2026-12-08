/**
    @file swift_syntax.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief The little of tree-sitter's runtime the pack calls itself.
    @details
    The port of ../Sources/SyntaxTree.swift's declarations. The pack
    compiles tree-sitter's runtime in (../Grammar/runtime, version
    0.25.10) beside its grammar, to parse Package.swift in the manifest
    editor: the ABI's host parses only the files it reads itself. These
    are the runtime's own declarations from its tree_sitter/api.h, for
    the functions the pack uses, so the pack's files build without the
    runtime's include folder; they must match the runtime compiled in.
*/

#ifndef SWIFT_SYNTAX_H
#define SWIFT_SYNTAX_H

#include <stdbool.h>
#include <stdint.h>

typedef struct TSLanguage TSLanguage;
typedef struct TSParser TSParser;
typedef struct TSTree TSTree;

/// @brief A node of a tree, as tree-sitter's api.h declares it.
typedef struct TSNode {
    uint32_t context[4];
    const void *id;
    const TSTree *tree;
} TSNode;

/// @brief The Swift grammar compiled into the pack.
const TSLanguage *tree_sitter_swift(void);

TSParser *ts_parser_new(void);
void ts_parser_delete(TSParser *self);
bool ts_parser_set_language(TSParser *self, const TSLanguage *language);
TSTree *ts_parser_parse_string(TSParser *self, const TSTree *old_tree, const char *string, uint32_t length);
void ts_tree_delete(TSTree *self);
TSNode ts_tree_root_node(const TSTree *self);
const char *ts_node_type(TSNode self);
uint32_t ts_node_start_byte(TSNode self);
uint32_t ts_node_end_byte(TSNode self);
bool ts_node_is_null(TSNode self);
bool ts_node_is_named(TSNode self);
bool ts_node_is_missing(TSNode self);
TSNode ts_node_child(TSNode self, uint32_t child_index);
const char *ts_node_field_name_for_child(TSNode self, uint32_t child_index);
uint32_t ts_node_child_count(TSNode self);

#endif
