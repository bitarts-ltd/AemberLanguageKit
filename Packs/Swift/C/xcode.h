/**
    @file xcode.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Xcode projects: their bundles and schemes, and compile commands
    from xcodebuild's log.
    @details
    The port of what ../Sources/XcodeProjectLookup.swift and
    ../Sources/XcodeGenerator.swift do without running anything: the
    bundle a folder's workspaces or projects give (the one named like the
    folder, else the first by name), the schemes `xcodebuild -list -json`
    lists and the one to use (named like the workspace or project, else
    the first), where the generator builds (a folder per project under
    the Caches of the user the host runs as), and the compile commands in
    a build's log: one per file of each swiftc line's SwiftFileList, and
    one per clang line's -c source. Running xcodebuild and
    xcode-build-server is swift_pack.c's, through the host.
*/

#ifndef XCODE_H
#define XCODE_H

#include "aember_json.h"
#include "aember_util.h"

#include <stdbool.h>
#include <stddef.h>

/// @brief The bundle of an extension to use among a folder's items: the
/// one named like the folder, else the first by name.
/// @param names The folder's item names
/// @param count How many
/// @param extension "xcworkspace" or "xcodeproj"
/// @param folder The folder's name
/// @return The bundle's name, the caller's, or NULL for none
char *xcode_preferred_bundle(const char *const *names, size_t count, const char *extension, const char *folder);

/// @brief The scheme to use: the one named like the container, else the
/// first.
/// @param schemes The schemes
/// @param container The workspace's or project's name without its
/// extension, or NULL
/// @return The scheme, one of schemes, or NULL for none
const char *xcode_preferred_scheme(const aember_strings_t *schemes, const char *container);

/// @brief Reads `xcodebuild -list -json`'s schemes: the workspace's, else
/// the project's.
/// @param text The JSON
/// @param length Its length
/// @param schemes Gets them; none when it doesn't read
void xcode_schemes_from_list(const char *text, size_t length, aember_strings_t *schemes);

/// @brief Where projects' build folders go by default on a host.
/// @param environment The host's environment, {name: value}
/// @return HOME/Library/Caches/Aember/XcodeDerivedData, or
/// TMPDIR/AemberTests-Caches/XcodeDerivedData while XCTest runs; the
/// caller's
char *xcode_default_derived_data_root(const aember_json_t *environment);

/// @brief The folder a project's compile-command builds go in, named for
/// the project and a hash of its path.
/// @param root The folder that holds projects' build folders
/// @param project The project's root
/// @return root/<name>-<16 hex digits>, the caller's
char *xcode_derived_data_path(const char *root, const char *project);

/// @brief The SwiftFileLists a build log's swiftc lines name.
/// @param log The log
/// @param paths Gets each list's path once
void xcode_file_list_paths(const char *log, aember_strings_t *paths);

/// @brief Writes the compile commands in a build log.
/// @details
/// A -working-directory sets the directory of the commands from its line
/// on (the project's root until one is seen). A swiftc line with " -c "
/// gives a command per file of its SwiftFileList, its builtin- prefix
/// left out; a clang or clang++ line with " -c " a command for the
/// source after -c (.c, .cpp, .cc, .cxx, .m or .mm).
/// @param log The log
/// @param project The project's root
/// @param list_paths The file lists read, by path
/// @param list_texts Their texts, at the same indexes
/// @param writer Gets an array of {"directory", "command", "file"}
/// @return How many commands it wrote
size_t xcode_write_compile_commands(const char *log, const char *project, const aember_strings_t *list_paths, const aember_strings_t *list_texts, aember_json_writer_t *writer);

#endif
