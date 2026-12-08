/**
    @file node_backends.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief The npm, pnpm and Yarn package backends' functions.
    @details
    Each backend's aember_package_backend_t functions (manifest,
    lockfiles, read_graph, declaration_line, command, check, search,
    search_details), and the graph builders and helpers behind them,
    which tests call directly. The functions are in npm_backend.c,
    pnpm_backend.c, yarn_backend.c and node_checks.c.
*/

#ifndef NODE_BACKENDS_H
#define NODE_BACKENDS_H

#include "aember_json.h"
#include "aember_util.h"
#include "node_graph.h"

// MARK: - npm

/// @brief The npm manifest in a folder: its package.json, when npm
/// manages it. Input: {"folder"}. Reply: the path, or null.
aember_status_t npm_manifest(aember_call_t *call);

/// @brief The package-lock.json beside the manifest. Input: {"manifest"}.
/// Reply: [path].
aember_status_t npm_lockfiles(aember_call_t *call);

/// @brief Reads package.json and package-lock.json, running nothing. Input:
/// {"manifest"}. Reply: graph, or unreadable.
aember_status_t npm_read_graph(aember_call_t *call);

/// @brief The npm command for a change. Input: {"manifest", "change",
/// "graph", "member"}. Reply: command, or invalidArgument or cannotMake.
aember_status_t npm_command(aember_call_t *call);

/// @brief Asks the registries for newer versions and runs npm's audit.
/// Input: {"manifest", "graph"}. Reply: {"updates", "advisories",
/// "problems"}.
aember_status_t npm_check(aember_call_t *call);

/// @brief The package a lockfile key installs: what follows its last
/// "node_modules/".
/// @param key "node_modules/a/node_modules/@scope/b"
/// @return "@scope/b", allocated
char *npm_name_of_key(const char *key);

/// @brief Where Node finds a dependency from a package: its own
/// node_modules, then each one above it, then the root's.
/// @param name The dependency's name
/// @param key The package's lockfile key ("" for the root)
/// @param packages The lockfile's packages
/// @return The dependency's key, allocated, or NULL when it isn't in the
/// lockfile
char *npm_resolve(const char *name, const char *key, const aember_json_t *packages);

/// @brief Puts package.json and package-lock.json together.
/// @param call The call, whose host stats the checkouts and reads the
/// members
/// @param manifest package.json's object
/// @param lock package-lock.json's object, or NULL without the file
/// @param folder The manifest's folder
/// @param graph Set to the graph
void npm_graph(aember_call_t *call, const aember_json_t *manifest, const aember_json_t *lock, const char *folder, node_graph_t *graph);

// MARK: - pnpm

/// @brief The pnpm manifest in a folder: its package.json, when pnpm
/// manages it. Input: {"folder"}. Reply: the path, or null.
aember_status_t pnpm_manifest(aember_call_t *call);

/// @brief The pnpm-lock.yaml beside the manifest. Input: {"manifest"}. Reply:
/// [path].
aember_status_t pnpm_lockfiles(aember_call_t *call);

/// @brief Reads package.json and pnpm-lock.yaml, running nothing. Input:
/// {"manifest"}. Reply: graph, or unreadable.
aember_status_t pnpm_read_graph(aember_call_t *call);

/// @brief The pnpm command for a change. Input: {"manifest", "change",
/// "graph", "member"}. Reply: command, or invalidArgument or cannotMake.
aember_status_t pnpm_command(aember_call_t *call);

/// @brief Asks the registries for newer versions and runs pnpm's audit.
/// Input: {"manifest", "graph"}. Reply: {"updates", "advisories",
/// "problems"}.
aember_status_t pnpm_check(aember_call_t *call);

/// @brief A package's key in the lockfile without its peers.
/// @param key "react-dom@18.3.1(react@18.3.1)", or v6's
/// "/react-dom@18.3.1(react@18.3.1)"
/// @return "react-dom@18.3.1", allocated
char *pnpm_base_path(const char *key);

/// @brief A package's name and version from its key, split at the first
/// @ that doesn't start a scope.
/// @param key "@types/node@20.19.43"
/// @param name Set to the name, allocated
/// @param version Set to the version, allocated
/// @return false when the key has no version
bool pnpm_name_and_version(const char *key, char **name, char **version);

/// @brief The folder pnpm installs a package in under node_modules/.pnpm.
/// @param key The package's key
/// @return "react-dom@18.3.1_react@18.3.1", allocated
char *pnpm_store_folder_name(const char *key);

/// @brief A link: path from an importer's folder, as relative to the
/// root.
/// @param path The path as written ("../shared")
/// @param base The importer's folder ("" for the root)
/// @return The path from the root ("packages/shared"), allocated
char *pnpm_relative_path(const char *path, const char *base);

/// @brief Puts package.json and pnpm-lock.yaml together.
/// @param call The call, whose host stats the checkouts and reads the
/// folders' package.json files and the members
/// @param manifest package.json's object
/// @param lock pnpm-lock.yaml read (lockfile_parse()), or NULL
/// @param folder The manifest's folder
/// @param workspace pnpm-workspace.yaml's member patterns, or NULL
/// @param graph Set to the graph
void pnpm_graph(aember_call_t *call, const aember_json_t *manifest, const aember_json_t *lock, const char *folder, const aember_strings_t *workspace, node_graph_t *graph);

// MARK: - Yarn

/// @brief The Yarn manifest in a folder: its package.json, when Yarn
/// manages it. Input: {"folder"}. Reply: the path, or null.
aember_status_t yarn_manifest(aember_call_t *call);

/// @brief The yarn.lock beside the manifest. Input: {"manifest"}. Reply:
/// [path].
aember_status_t yarn_lockfiles(aember_call_t *call);

/// @brief Reads package.json and yarn.lock, running nothing. Input:
/// {"manifest"}. Reply: graph, or unreadable.
aember_status_t yarn_read_graph(aember_call_t *call);

/// @brief The Yarn command for a change. Input: {"manifest", "change",
/// "graph", "member"}. Reply: command, or invalidArgument or cannotMake.
aember_status_t yarn_command(aember_call_t *call);

/// @brief Asks the registries for newer versions and runs Yarn's audit.
/// Input: {"manifest", "graph"}. Reply: {"updates", "advisories",
/// "problems"}.
aember_status_t yarn_check(aember_call_t *call);

/// @brief Whether a lockfile is Yarn 2+'s: it has a __metadata entry.
bool yarn_is_modern_lockfile(const char *text);

/// @brief Whether a folder uses Yarn 2 or later: by its lockfile; without
/// one, by package.json's packageManager field (yarn@1 is Yarn 1), else
/// by a .yarnrc.yml, which only Yarn 2+ reads.
bool yarn_is_modern(aember_call_t *call, const char *folder);

/// @brief The package a descriptor names.
/// @param descriptor "@types/node@npm:^20.0.0"
/// @return "@types/node", allocated
char *yarn_name_of_descriptor(const char *descriptor);

/// @brief Puts package.json and yarn.lock together.
/// @param call The call, whose host stats the folders, reads the
/// installed package.json files and the members
/// @param manifest package.json's object
/// @param lock_text yarn.lock's text, or NULL without the file
/// @param folder The manifest's folder
/// @param graph Set to the graph
void yarn_graph(aember_call_t *call, const aember_json_t *manifest, const char *lock_text, const char *folder, node_graph_t *graph);

/// @brief Replies the command for a change, for Yarn 1 or Yarn 2+.
/// @param call The call
/// @param change The change
/// @param graph The graph last read
/// @param member The member changed, or NULL for the root
/// @param modern Whether the project uses Yarn 2+
/// @return AEMBER_OK, or AEMBER_FAILED with invalidArgument or
/// cannotMake
aember_status_t yarn_reply_command(aember_call_t *call, const aember_json_t *change, const aember_json_t *graph, const aember_json_t *member, bool modern);

/// @brief The audit command's arguments: Yarn 1's `audit --json`, or
/// Yarn 2+'s `npm audit` over every workspace and the packages under the
/// direct ones.
const char *const *yarn_audit_arguments(bool modern);

// MARK: - Registry and Checks

/// @brief Searches the npm registry: its 25 best matches. Input: {"source",
/// "folder", "query"}. Reply: {"results", "listDate", "listNotice"}.
aember_status_t node_search(aember_call_t *call);

/// @brief A package's versions from the npm registry, the latest tag
/// first. Input: {"source", "folder", "result"}. Reply: {"summary",
/// "versions", "products"}.
aember_status_t node_search_details(aember_call_t *call);

#endif
