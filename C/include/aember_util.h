/**
    @file aember_util.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief What packs' build systems and package managers share: growing
    text and lists, paths, the project's build environment, tools and
    streamed processes.
    @details
    Optional, like aember_json.h: a pack compiles aember_util.c with its
    own sources (the included packs' pack.mk does). Everything here goes
    through the host given with each call, so it works wherever the
    project is.

    Memory: what returns a pointer returns the caller's allocation, freed
    with free(); NULL means out of memory, or, where a function says so,
    that the thing isn't there.
*/

#ifndef AEMBER_UTIL_H
#define AEMBER_UTIL_H

#include "aember_json.h"
#include "aember_pack.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__GNUC__) || defined(__clang__)
#define AEMBER_PRINTF(string_index, first_index) __attribute__((format(printf, string_index, first_index)))
#else
#define AEMBER_PRINTF(string_index, first_index)
#endif

// MARK: - Text

/// @brief Text that grows; NUL-terminated whenever it has data.
typedef struct aember_buffer {
    char *data;
    size_t length;
    size_t capacity;
    /// Set when an allocation failed; appends then do nothing
    bool failed;
} aember_buffer_t;

/// @brief Starts an empty buffer.
void aember_buffer_init(aember_buffer_t *buffer);

/// @brief Appends bytes.
/// @return false once an allocation failed
bool aember_buffer_append(aember_buffer_t *buffer, const char *bytes, size_t length);

/// @brief Appends a C string.
/// @return false once an allocation failed
bool aember_buffer_append_string(aember_buffer_t *buffer, const char *text);

/// @brief Appends printf's formatting.
/// @return false once an allocation failed
bool aember_buffer_appendf(aember_buffer_t *buffer, const char *format, ...) AEMBER_PRINTF(2, 3);

/// @brief Hands the text over, leaving the buffer empty.
/// @return The text ("" when nothing was appended), or NULL when an
/// allocation failed
char *aember_buffer_take(aember_buffer_t *buffer);

/// @brief Frees the buffer's text.
void aember_buffer_free(aember_buffer_t *buffer);

/// @brief printf's formatting, allocated.
/// @return The text, or NULL out of memory
char *aember_format(const char *format, ...) AEMBER_PRINTF(1, 2);

/// @brief A copy of a string, or of its first length bytes.
/// @return The copy, or NULL out of memory
char *aember_copy(const char *text, size_t length);

/// @brief Whether text starts with a prefix.
bool aember_has_prefix(const char *text, const char *prefix);

/// @brief Whether text ends with a suffix.
bool aember_has_suffix(const char *text, const char *suffix);

// MARK: - Lists

/// @brief A list of strings it owns, kept NULL-ended for the ABI's
/// NULL-ended lists.
typedef struct aember_strings {
    char **items;
    size_t count;
    size_t capacity;
    /// Set when an allocation failed; adds then do nothing
    bool failed;
} aember_strings_t;

/// @brief Starts an empty list.
void aember_strings_init(aember_strings_t *list);

/// @brief Adds a copy of a string.
/// @return false once an allocation failed
bool aember_strings_add(aember_strings_t *list, const char *text);

/// @brief Adds a string the list takes over; NULL marks the list failed.
/// @return false once an allocation failed
bool aember_strings_add_owned(aember_strings_t *list, char *text);

/// @brief Whether the list holds a string.
bool aember_strings_contains(const aember_strings_t *list, const char *text);

/// @brief The list, NULL-ended; valid until it changes.
const char *const *aember_strings_list(const aember_strings_t *list);

/// @brief Frees the list and its strings.
void aember_strings_free(aember_strings_t *list);

/// @brief Splits text at runs of spaces and tabs.
/// @param text The text
/// @param list Gets the words, after what it holds
/// @return false out of memory
bool aember_split_words(const char *text, aember_strings_t *list);

// MARK: - Paths

/// @brief A folder and a name in it, joined with one slash; a name that
/// is an absolute path is returned as it is.
/// @return The path, or NULL out of memory
char *aember_path_join(const char *folder, const char *name);

/// @brief A path in the call's project: its root and a relative path.
/// @return The path, or NULL out of memory
char *aember_project_path(const aember_call_t *call, const char *relative);

/// @brief Whether something is at a path.
bool aember_exists(aember_call_t *call, const char *path);

/// @brief Whether a folder is at a path.
bool aember_is_directory(aember_call_t *call, const char *path);

/// @brief Reads a file into the caller's allocation.
/// @param call The call
/// @param path The file
/// @param length Set to its length, when not NULL
/// @return Its bytes, NUL-terminated; NULL when it is missing or can't
/// be read
char *aember_read_file(aember_call_t *call, const char *path, size_t *length);

// MARK: - Build Environment

/// @brief The variables a build system's processes get from the
/// project's .aember folder.
/// @details
/// Its shared variables, .aember/IDENTIFIER-env, then those of its
/// active named environment, .aember/IDENTIFIER-env.NAME, where NAME is
/// in .aember/active-env: KEY=VALUE lines, with # comments and quoted
/// values. A later variable replaces an earlier of the same name. The
/// host's own environment is beneath them when a process starts.
/// @param call The call
/// @param identifier The build system's id ("make")
/// @param environment Gets "KEY=value" strings, after what it holds
/// @return false out of memory
bool aember_build_environment(aember_call_t *call, const char *identifier, aember_strings_t *environment);

/// @brief Sets a variable in a list of "KEY=value" strings, replacing
/// one of the same name.
/// @return false out of memory
bool aember_environment_set(aember_strings_t *environment, const char *name, const char *value);

/// @brief Reads KEY=VALUE lines into a list of "KEY=value" strings, each
/// replacing one of the same name.
/// @return false out of memory
bool aember_parse_environment(const char *text, aember_strings_t *environment);

/// @brief Whether a name can be a named environment's: letters, digits,
/// "-", "_" and ".", not starting with ".".
bool aember_is_environment_name(const char *name);

// MARK: - Tools and Processes

/// @brief Where a build tool is: the input's "tools" entry for it, as
/// tests give them, else the host's PATH.
/// @param call The call
/// @param input The call's input, or NULL
/// @param name The tool ("cmake")
/// @return Its path, or NULL when it isn't found
char *aember_find_tool(aember_call_t *call, const aember_json_t *input, const char *name);

/// @brief Runs a process to its end, each line of its output, merged
/// with its errors, sent to the host's output() as it comes.
/// @param call The call; canceling it stops the process
/// @param launch What to start; its error output is merged
/// @param output Gets the lines, each ended by a newline, when not NULL
/// @param status Set to its exit status
/// @return AEMBER_OK (whatever its status), or the host's status when it
/// couldn't be started (AEMBER_NOT_FOUND) or the call was canceled
aember_status_t aember_stream(aember_call_t *call, const aember_launch_t *launch, aember_buffer_t *output, int *status);

// MARK: - Compilation Databases

/// @brief Writes the project's .aember/compile_commands.json, making the
/// folder when missing, and replies {"kind": "generated", "path"} as a
/// build system's compilation_database does.
/// @param call The call
/// @param json The database
/// @param length Its length
/// @return AEMBER_OK, or AEMBER_FAILED with "failed" replied
aember_status_t aember_reply_compilation_database(aember_call_t *call, const char *json, size_t length);

#ifdef __cplusplus
}
#endif

#endif
