/**
    @file lockfile_text.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Reading pnpm's and Yarn's lockfiles.
    @details
    The port of the Swift pack's LockfileText. pnpm-lock.yaml and Yarn
    2+'s yarn.lock are YAML, and Yarn 1's yarn.lock is a format of its own
    with the same shape: keys nested by indentation. They are read into
    JSON values, without a YAML library: block mappings and "- "
    sequences by indentation, plain, single and double quoted scalars,
    and flow mappings and sequences ({integrity: ...}, [x64]); in Yarn
    1's style a key and its value are separated by a space (version
    "1.2.3") rather than ": ". Every scalar stays a string ("true", "8");
    a key with nothing under it is an empty string. Anchors, tags,
    multi-line scalars and documents aren't read, as lockfiles don't use
    them. A key written twice keeps its last value, as aember_json_get()
    reads it.
*/

#ifndef LOCKFILE_TEXT_H
#define LOCKFILE_TEXT_H

#include "aember_json.h"
#include "aember_util.h"

/// @brief How a file separates keys from values.
typedef enum lockfile_style {
    /// YAML: "key: value" (pnpm-lock.yaml, Yarn 2+'s yarn.lock)
    LOCKFILE_YAML = 0,
    /// Yarn 1's yarn.lock: "key value", and "key:" before a block
    LOCKFILE_YARN_CLASSIC = 1
} lockfile_style_t;

/// @brief Reads a lockfile.
/// @param text The file's text
/// @param style How it separates keys from values
/// @return The top-level mapping, an empty object when there is none,
/// which aember_json_free() frees; NULL out of memory
aember_json_t *lockfile_parse(const char *text, lockfile_style_t style);

/// @brief A YAML value on one line: a quoted or plain scalar, or a flow
/// mapping or sequence.
/// @param text The value, trimmed
/// @return A string, object or array, which aember_json_free() frees;
/// NULL out of memory
aember_json_t *lockfile_scalar(const char *text);

/// @brief A scalar without its quotes: '' in single quotes is one ', and
/// \" and \\ in double quotes are " and \.
/// @param text The scalar
/// @return The text, as is when not quoted, which the caller frees; NULL
/// out of memory
char *lockfile_unquoted(const char *text);

/// @brief The descriptors a lockfile key lists, unquoted.
/// @param key "a@^1, a@^2" or `"a@^1", a@^2`
/// @param descriptors Gets ["a@^1", "a@^2"], after what it holds
/// @return false out of memory
bool lockfile_descriptors(const char *key, aember_strings_t *descriptors);

#endif
