/**
    @file swift_test_output.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Reads XCTest's and Swift Testing's console output.
    @details
    The port of ../Sources/SwiftTestOutputParser.swift, its regular
    expressions matched by hand:
    - Swift Testing's event lines: a symbol (an SF Symbol in a
      terminal, ✔ ✘ and the like elsewhere), then `Test name()
      passed|failed after ...`, `... skipped`, or `... recorded an
      issue at File:12:5: message` with up to four detail lines after
      it.
    - XCTest's `Test Case '-[Suite test]' passed|failed (...)` and its
      failure lines, `path:line: error: -[Suite test] : message`.
    - `swift build`'s and xcodebuild's summaries ("Fatal error: could
      not build"), which repeat the errors and are dropped.

    Test names are the ones the test command's filter takes: Swift
    Testing's function names (a display name is kept beside it) and
    XCTest's `Module.Class/method`. What a line gives is written as the
    output parser's record operations (aember_pack.h).
*/

#ifndef SWIFT_TEST_OUTPUT_H
#define SWIFT_TEST_OUTPUT_H

#include "aember_json.h"

#include <stdbool.h>
#include <stddef.h>

/// @brief One run's parser.
typedef struct swift_test_parser {
    /// The Swift Testing test whose issue's detail lines follow, or NULL
    char *issue_test;
    /// Detail lines added to the issue so far
    int issue_details;
} swift_test_parser_t;

/// @brief Starts a parser.
void swift_test_parser_init(swift_test_parser_t *parser);

/// @brief Frees what a parser holds.
void swift_test_parser_free(swift_test_parser_t *parser);

/// @brief Reads a line, if it is XCTest's or Swift Testing's.
/// @param parser The parser
/// @param line The line, without its line break
/// @param length Its length
/// @param records An open array the line's record operations are
/// written into
/// @return Whether the line was taken
bool swift_test_parser_read(swift_test_parser_t *parser, const char *line, size_t length, aember_json_writer_t *records);

/// @brief Whether the lines that follow may continue an issue's details.
bool swift_test_parser_reading_block(const swift_test_parser_t *parser);

/// @brief Ends the output.
void swift_test_parser_finish(swift_test_parser_t *parser);

#endif
