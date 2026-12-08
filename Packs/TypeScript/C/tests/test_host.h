/**
    @file test_host.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief A host for the TypeScript pack's tests.
    @details
    Files are this machine's, through POSIX calls, so tests write folders
    under a temporary folder and read them through the pack. Programs
    don't run: a test installs tools (found at /fake/bin/<name>) and gives
    each command line its answer. URLs answer from a table too. Replies
    are kept for the test to read.
*/

#ifndef TEST_HOST_H
#define TEST_HOST_H

#include "aember_json.h"
#include "aember_pack.h"

#include <stdbool.h>
#include <stddef.h>

/// @brief What the last run was given.
typedef struct test_launch {
    /// The executable and arguments, joined with spaces
    char *command;
    char *directory;
    /// The first folder put on the PATH, or NULL
    char *path_prefix;
    aember_error_output_t error_output;
    uint32_t timeout_ms;
} test_launch_t;

/// @brief Forgets every answer and request; HOME is /home/me.
void test_host_reset(void);

/// @brief Frees everything the host holds, at a test's end.
void test_host_free(void);

/// @brief Sets the host's environment, as JSON.
void test_host_environment(const char *json);

/// @brief Makes a tool found, at /fake/bin/<name>.
void test_host_install(const char *name);

/// @brief Answers a command line ("/fake/bin/npm audit --json").
/// @param timed_out Whether it runs past its time instead
void test_host_answer_run(const char *command, int status, const char *output, const char *error, bool timed_out);

/// @brief Answers URLs that contain a text.
/// @param result AEMBER_OK, or the status http_get returns
void test_host_answer_http(const char *contains, aember_status_t result, int status, const char *body);

/// @brief How many runs there were.
int test_host_run_count(void);

/// @brief What the last run was given.
const test_launch_t *test_host_last_launch(void);

/// @brief How many requests went to URLs containing a text.
int test_host_requests(const char *contains);

/// @brief The last URL fetched.
const char *test_host_last_url(void);

/// @brief The last fetch's Accept header, or NULL for JSON.
const char *test_host_last_accept(void);

/// @brief The folders find_executable was last given past the PATH.
const char *const *test_host_last_also(void);

/// @brief The call the tests make, its host this one.
/// @param input The input, JSON; kept until the next call
/// @return The call
aember_call_t *test_host_call(const char *input);

/// @brief Calls a function with an input.
/// @param function The function
/// @param input The input, JSON
/// @param status Set to what it returned, when not NULL
/// @return Its reply parsed, to free
aember_json_t *test_host_invoke(aember_call_fn function, const char *input, aember_status_t *status);

/// @brief The last reply's text.
const char *test_host_reply(void);

// MARK: - Folders

/// @brief Makes an empty temporary folder.
/// @return Its path, to free
char *temp_folder(void);

/// @brief Writes a file under a folder, making the folders above it.
void temp_write(const char *root, const char *path, const char *text);

/// @brief Removes a folder and what is in it, and frees its path.
void temp_remove(char *root);

#endif
