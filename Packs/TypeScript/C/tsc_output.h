/**
    @file tsc_output.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Reads tsc's diagnostics and `tsc --version`.
    @details
    tsc prints a diagnostic a line: `path(line,column): error TS1234:
    message`. Its version is `Version 7.0.2`.
*/

#ifndef TSC_OUTPUT_H
#define TSC_OUTPUT_H

#include "aember_json.h"

#include <stdbool.h>
#include <stddef.h>

/// @brief One diagnostic line, pointing into the line read.
typedef struct tsc_diagnostic {
    const char *path;
    size_t path_length;
    /// The line and column, -1 when they don't fit a long
    long line;
    long column;
    /// Whether it is a warning rather than an error
    bool warning;
    /// "TS1234: message"
    const char *message;
    size_t message_length;
} tsc_diagnostic_t;

/// @brief Reads a line as a tsc diagnostic: the pattern
/// `^(\S[^(]*)\((\d+),(\d+)\): (error|warning) (TS\d+: .*)$`.
/// @param line The line, without its newline
/// @param length Its length
/// @param diagnostic Set to what it says when it is one
/// @return true when the line is a diagnostic
bool tsc_read_line(const char *line, size_t length, tsc_diagnostic_t *diagnostic);

/// @brief Writes the "add" operation for a diagnostic.
/// @param writer Gets the operation, in an array already begun
/// @param diagnostic The diagnostic
void tsc_write_record(aember_json_writer_t *writer, const tsc_diagnostic_t *diagnostic);

/// @brief The major version `tsc --version` printed.
/// @param output The output ("Version 7.0.2")
/// @return The major version, or -1 when the output has none
long typescript_major_version(const char *output);

#endif
