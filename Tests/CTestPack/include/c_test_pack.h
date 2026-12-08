/**
    @file c_test_pack.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    Packs written in C, linked into the tests: their entry points'
    addresses, as dlsym would give them.
*/

#ifndef C_TEST_PACK_H
#define C_TEST_PACK_H

/// @brief A pack with a language, its code graph and a grammar.
const void *c_test_pack_entry(void);

/// @brief A pack built for another ABI.
const void *c_test_old_pack_entry(void);

/// @brief A pack whose entry point returns NULL.
const void *c_test_empty_pack_entry(void);

/// @brief What the test pack's grammar returns.
const void *c_test_pack_grammar_value(void);

#endif
