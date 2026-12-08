/**
    @file grammar_stub.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief A stand-in for the tree-sitter-rust grammar in the tests.
    @details
    The tests link rust_pack.c, whose language points to
    tree_sitter_rust(), without compiling the grammar: they check only
    that the descriptor has the function, and parse nothing with it.
*/

/// @brief Stands in for the grammar's tree_sitter_rust().
/// @return A pointer that isn't NULL
const void *tree_sitter_rust(void);

const void *tree_sitter_rust(void) {
    static const int grammar = 0;
    return &grammar;
}
