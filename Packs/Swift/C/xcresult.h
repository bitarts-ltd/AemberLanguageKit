/**
    @file xcresult.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Reads the JSON xcresulttool gives of the result bundles
    xcodebuild writes.
    @details
    The port of the reading half of ../Sources/XcodeResultBundleReader.swift:
    `xcresulttool get build-results` gives the errors and warnings, each
    place a file URL whose fragment holds 0-based StartingLineNumber and
    StartingColumnNumber; `get test-results tests` gives the tree of
    test plans, bundles, suites and test cases, each case with its
    result, duration and failure messages with their (1-based) places.
    Tests are named Target/identifier, as `-only-testing:` takes them.
    Running xcresulttool is swift_pack.c's, through the host.
*/

#ifndef XCRESULT_H
#define XCRESULT_H

#include "aember_json.h"

#include <stdbool.h>

/// @brief A file and 1-based line and column from an issue's source URL.
typedef struct xcresult_place {
    /// The file's path, percent-escapes decoded
    char *path;
    /// The line and column, when the URL gives them
    long long line;
    long long column;
    bool has_line;
    bool has_column;
} xcresult_place_t;

/// @brief Reads a place from a source URL.
/// @param url file:///path#...StartingLineNumber=N... (0-based)
/// @param place Set to the place, which xcresult_place_free() frees
/// @return false for a URL that isn't a file's
bool xcresult_place(const char *url, xcresult_place_t *place);

/// @brief Frees a place.
void xcresult_place_free(xcresult_place_t *place);

/// @brief Writes the diagnostics in `get build-results` JSON: errors,
/// then warnings.
/// @param results The parsed JSON
/// @param writer Gets an array of diagnostics
/// @return false, writing nothing, when it isn't build results
bool xcresult_write_diagnostics(const aember_json_t *results, aember_json_writer_t *writer);

/// @brief Writes the test cases in `get test-results tests` JSON.
/// @param results The parsed JSON
/// @param writer Gets an array of tests
/// @return false, writing nothing, when it isn't test results
bool xcresult_write_tests(const aember_json_t *results, aember_json_writer_t *writer);

#endif
