/**
    @file cargo_output.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Reads rustc's and Cargo's console output.
    @details
    The port of ../Sources/CargoOutputParser.swift: the parser behind the
    pack's "cargo" output parser, apart from the host so tests can feed it
    lines. It writes what it finds as the output parser operations of
    aember_pack.h.
*/

#ifndef CARGO_OUTPUT_H
#define CARGO_OUTPUT_H

#include "aember_json.h"

#include <stdbool.h>
#include <stddef.h>

/// @brief One run's parser.
typedef struct cargo_output_parser {
    /// The test whose panic message is on the next line, or NULL
    char *panicked_test;
} cargo_output_parser_t;

/// @brief Makes a parser for one run.
/// @return The parser, or NULL out of memory
cargo_output_parser_t *cargo_output_create(void);

/// @brief Frees a parser.
/// @param parser The parser; NULL does nothing
void cargo_output_destroy(cargo_output_parser_t *parser);

/// @brief Reads a line, if it is rustc's or Cargo's.
/// @param parser The parser
/// @param line The line, without its newline
/// @param length Its length in bytes
/// @param records An open array the line's operations are written into
/// @return Whether the line was taken
bool cargo_output_read(cargo_output_parser_t *parser, const char *line, size_t length, aember_json_writer_t *records);

/// @brief Whether the next line continues a block: a panic's message.
/// @param parser The parser
/// @return true while a panic's message is awaited
bool cargo_output_reading_block(const cargo_output_parser_t *parser);

/// @brief Whether a message only sums up others ("could not compile",
/// "aborting due to").
/// @param message The message
/// @return true for rustc's and Cargo's summaries
bool cargo_output_is_summary(const char *message);

#endif
