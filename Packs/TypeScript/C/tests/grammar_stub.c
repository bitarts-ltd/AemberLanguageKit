/**
    @file grammar_stub.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Stand-ins for the three grammars in the tests.
    @details
    The tests link typescript_pack.c, whose languages point to
    tree_sitter_javascript(), tree_sitter_typescript() and
    tree_sitter_tsx(), without compiling the grammars: they check only
    that the descriptors have the functions, and parse nothing with them.
*/

const void *tree_sitter_javascript(void);
const void *tree_sitter_typescript(void);
const void *tree_sitter_tsx(void);

/// The grammars' stand-in languages
static const int grammars[3] = {0, 0, 0};

/// @brief Stands in for tree-sitter-javascript's function.
/// @return A pointer that isn't NULL
const void *tree_sitter_javascript(void) {
    return &grammars[0];
}

/// @brief Stands in for tree-sitter-typescript's function.
/// @return A pointer that isn't NULL
const void *tree_sitter_typescript(void) {
    return &grammars[1];
}

/// @brief Stands in for tree-sitter-typescript's tsx function.
/// @return A pointer that isn't NULL
const void *tree_sitter_tsx(void) {
    return &grammars[2];
}
