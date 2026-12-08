/**
    @file node_graph.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief What npm, pnpm and Yarn share: the dependency graph they build,
    package.json's sections, which tool a package.json belongs to, a
    workspace's members, and the commands and errors of a change.
    @details
    The port of the Swift pack's PackageWorkspaces.swift, NPMBackend's
    package.json reading, NodePackageManager and NodePackageCommands
    (PNPMBackend.swift), and of the SDK's PackageGraph as the JSON graph
    aember_pack.h describes. Files are read through the host given with
    each call.
*/

#ifndef NODE_GRAPH_H
#define NODE_GRAPH_H

#include "aember_json.h"
#include "aember_util.h"

#include <stdbool.h>
#include <stddef.h>

// MARK: - The Graph

/// @brief One direct dependency.
typedef struct node_dependency {
    char *name;
    /// "path" or "requirement", or NULL for no rule
    const char *rule_type;
    char *rule_value;
    /// "normal", "dev" or "optional"
    const char *kind;
    /// The resolved package's id; NULL when not resolved
    char *resolved_id;
} node_dependency_t;

/// @brief Direct dependencies, in manifest order.
typedef struct node_dependencies {
    node_dependency_t *items;
    size_t count;
    bool failed;
} node_dependencies_t;

/// @brief One resolved package.
typedef struct node_package {
    char *id;
    char *name;
    char *version;
    char *revision;
    /// "registry", "git", "path" or "unknown"
    const char *source_type;
    char *source_value;
    /// Its files on disk, when there
    char *checkout;
    /// The ids it depends on
    aember_strings_t dependencies;
} node_package_t;

/// @brief Resolved packages.
typedef struct node_packages {
    node_package_t *items;
    size_t count;
    bool failed;
} node_packages_t;

/// @brief One workspace member.
typedef struct node_member {
    char *name;
    /// Its folder, relative to the root
    char *path;
    /// Its package.json
    char *manifest;
    node_dependencies_t dependencies;
    /// Its own id among the graph's packages, or NULL
    char *package_id;
    bool has_name;
} node_member_t;

/// @brief One package.json's dependencies and their resolved packages.
typedef struct node_graph {
    char *root_name;
    node_dependencies_t dependencies;
    node_packages_t packages;
    bool is_resolved;
    bool has_edges;
    node_member_t *members;
    size_t member_count;
    /// Set out of memory
    bool failed;
} node_graph_t;

/// @brief Starts an empty graph.
void node_graph_init(node_graph_t *graph);

/// @brief Frees a graph.
void node_graph_free(node_graph_t *graph);

/// @brief Writes a graph as aember_pack.h's graph JSON.
void node_graph_write(aember_json_writer_t *writer, const node_graph_t *graph);

/// @brief Replies a graph, or "failed" when building it ran out of
/// memory.
/// @return AEMBER_OK, or AEMBER_FAILED
aember_status_t node_graph_reply(aember_call_t *call, const node_graph_t *graph);

/// @brief Adds a copy of a dependency.
/// @return The copy, or NULL out of memory
node_dependency_t *node_dependencies_add(node_dependencies_t *list, const char *name, const char *rule_type, const char *rule_value, const char *kind, const char *resolved_id);

/// @brief Frees a list of dependencies.
void node_dependencies_free(node_dependencies_t *list);

/// @brief Adds a package with its id and name; the rest is set after.
/// @return The package, or NULL out of memory
node_package_t *node_packages_add(node_packages_t *list, const char *id, const char *name);

/// @brief The first package with an id.
/// @return Its index, or -1
long node_packages_find(const node_packages_t *list, const char *id);

/// @brief Replaces a string a structure owns with a copy of another.
/// @param field The field
/// @param value The value, or NULL to clear it
/// @return false out of memory
bool node_set(char **field, const char *value);

/// @brief Adds a member, taking its strings and dependencies.
/// @return false out of memory
bool node_graph_add_member(node_graph_t *graph, node_member_t *member);

// MARK: - package.json

/// @brief The keys of an object, sorted, each once.
/// @param object The object
/// @param keys Gets the keys, after what it holds
/// @return false out of memory
bool node_sorted_keys(const aember_json_t *object, aember_strings_t *keys);

/// @brief The folder a requirement names, if it names one.
/// @param requirement "file:../kit", "link:kit", "portal:kit", "./kit",
/// "../kit" or "/kit"
/// @return The path, within requirement, or NULL for a version
/// requirement
const char *node_path_of_requirement(const char *requirement);

/// @brief The direct dependencies package.json declares.
/// @details
/// By section (dependencies, devDependencies, optionalDependencies),
/// then by name; a name is taken from its first section only. A file:,
/// link: or portal: requirement, or a relative path, is a path.
/// @param manifest package.json's object
/// @param list Gets the dependencies, not yet resolved
/// @return false out of memory
bool node_dependencies_of(const aember_json_t *manifest, node_dependencies_t *list);

/// @brief The requirement each direct dependency has, by name: the first
/// section's, "*" when it isn't a string.
/// @param manifest package.json's object
/// @param names Gets the names
/// @param requirements Gets each name's requirement, in step
/// @return false out of memory
bool node_requirements(const aember_json_t *manifest, aember_strings_t *names, aember_strings_t *requirements);

/// @brief The last component of a path, without trailing slashes.
/// @return It, allocated; NULL out of memory
char *node_last_component(const char *path);

/// @brief The folder a file is in.
/// @return It, allocated; NULL out of memory
char *node_folder_of(const char *path);

/// @brief A path with "." and ".." components resolved, as a standardized
/// file URL's.
/// @return It, allocated; NULL out of memory
char *node_standardized(const char *path);

/// @brief Reads a file holding a JSON object.
/// @param call The call
/// @param path The file
/// @param unreadable Set when the file is there but isn't an object;
/// may be NULL
/// @return The object, or NULL when it is missing or unreadable
aember_json_t *node_read_object(aember_call_t *call, const char *path, bool *unreadable);

/// @brief Replies "unreadable" for a file, as PackageError.unreadable.
/// @param call The call
/// @param name The file's name ("package.json")
/// @return AEMBER_FAILED
aember_status_t node_reply_unreadable(aember_call_t *call, const char *name);

// MARK: - Which Tool

/// @brief The package managers that read a package.json.
typedef enum node_manager {
    NODE_MANAGER_NONE = 0,
    NODE_MANAGER_NPM,
    NODE_MANAGER_PNPM,
    NODE_MANAGER_YARN
} node_manager_t;

/// @brief The tool a packageManager field names.
/// @param field "pnpm@9.15.0+sha512.…"
/// @return The tool, or NODE_MANAGER_NONE for one not known (bun)
node_manager_t node_manager_from_field(const char *field);

/// @brief Which tool manages the package.json in a folder.
/// @details
/// package.json's packageManager field wins; else pnpm-lock.yaml means
/// pnpm, yarn.lock Yarn, and anything else npm.
/// @param call The call
/// @param folder The folder
/// @return The tool, or NODE_MANAGER_NONE without a package.json
node_manager_t node_manager_detect(aember_call_t *call, const char *folder);

/// @brief Replies a folder's package.json when a tool manages it, else
/// null: a backend's manifest().
/// @param call {"folder"}
/// @param manager The backend's tool
/// @return AEMBER_OK
aember_status_t node_reply_manifest(aember_call_t *call, node_manager_t manager);

/// @brief Replies [folder/name] for the manifest's folder: a backend's
/// lockfiles().
/// @param call {"manifest"}
/// @param name The lockfile's name
/// @return AEMBER_OK
aember_status_t node_reply_lockfiles(aember_call_t *call, const char *name);

/// @brief The line declaring a dependency in package.json: the first
/// line with its name as a key after the line opening its kind's
/// section; a backend's declaration_line().
/// @param call {"manifest", "dependency", "manifestText"}
/// @return AEMBER_OK
aember_status_t node_reply_declaration_line(aember_call_t *call);

/// @brief The line declaring a dependency in package.json.
/// @param text package.json's text
/// @param name The dependency's name
/// @param kind Its kind ("normal", "dev", "optional")
/// @return The 1-based line, or 0 when it isn't there
long node_declaration_line(const char *text, const char *name, const char *kind);

// MARK: - Workspaces

/// @brief The member patterns package.json lists in "workspaces" (an
/// array, or Yarn's {"packages": [...]}).
/// @return false out of memory
bool node_workspace_patterns(const aember_json_t *manifest, aember_strings_t *patterns);

/// @brief The member patterns pnpm-workspace.yaml lists in "packages".
/// @return false out of memory
bool node_pnpm_patterns(const char *text, aember_strings_t *patterns);

/// @brief The member folders patterns match.
/// @details
/// Folders are matched by path component: "*" and other wildcards
/// within one name (fnmatch), "**" any number of folders, "!" patterns
/// exclude. node_modules, hidden folders and the root itself are never
/// members, and a member holds a package.json.
/// @param call The call
/// @param patterns The patterns
/// @param root The workspace root
/// @param folders Gets the members' paths relative to root, sorted
/// @return false out of memory
bool node_workspace_folders(aember_call_t *call, const aember_strings_t *patterns, const char *root, aember_strings_t *folders);

/// @brief A member found, its package.json read.
typedef struct node_member_read {
    char *path;
    /// package.json's name, or the folder's when it names none
    char *name;
    bool has_name;
    aember_json_t *manifest;
    char *manifest_path;
} node_member_read_t;

/// @brief The members found.
typedef struct node_member_reads {
    node_member_read_t *items;
    size_t count;
    bool failed;
} node_member_reads_t;

/// @brief The members patterns match, their package.json files read;
/// those that don't read are left out.
/// @return false out of memory
bool node_workspace_members(aember_call_t *call, const aember_strings_t *patterns, const char *root, node_member_reads_t *members);

/// @brief Frees members read.
void node_member_reads_free(node_member_reads_t *members);

// MARK: - Commands

/// @brief A tool's flags for the section and an exact version.
typedef struct node_flags {
    const char *dev;
    const char *optional;
    const char *exact;
} node_flags_t;

/// @brief npm's and pnpm's flags
extern const node_flags_t node_save_flags;

/// @brief Yarn's flags
extern const node_flags_t node_yarn_flags;

/// @brief Whether a value would read as an option: empty, starting with
/// "-", or spanning lines.
bool node_is_invalid_argument(const char *value);

/// @brief A rule as an npm requirement string: a requirement as written,
/// up to the next major as ^, up to the next minor as ~, exact as the
/// version; NULL for ranges, branches, revisions and paths.
/// @param rule {"type", "value"}
/// @return The requirement, allocated, or NULL
char *node_requirement_string(const aember_json_t *rule);

/// @brief A command's arguments, or the error making them.
typedef struct node_arguments {
    aember_strings_t list;
    /// The error's code ("invalidArgument", "cannotMake"), or NULL
    const char *error;
    /// The value refused, for invalidArgument
    char *value;
} node_arguments_t;

/// @brief Starts an empty list.
void node_arguments_init(node_arguments_t *arguments);

/// @brief Frees a list.
void node_arguments_free(node_arguments_t *arguments);

/// @brief Adds a value after checking it would not read as an option.
/// @return false when it would, the error set
bool node_arguments_add_checked(node_arguments_t *arguments, const char *value);

/// @brief Adds name@value after checking both.
/// @return false when either would read as an option, the error set
bool node_arguments_add_versioned(node_arguments_t *arguments, const char *name, const char *value);

/// @brief Sets the error for a change the tool can't make.
/// @return false
bool node_arguments_cannot_make(node_arguments_t *arguments);

/// @brief Adds the arguments after the verb for adding a package, or
/// installing it again with another rule, as NodePackageCommands.
/// @param arguments The list
/// @param name The package's name
/// @param rule Its rule, or NULL for the newest
/// @param kind The section it goes in
/// @param flags The tool's flags
/// @param path_prefix What goes before a folder's path ("file:" for Yarn
/// 1, "" otherwise)
/// @return false with the error set for a build dependency, a rule that
/// isn't a requirement, or a value that would read as an option
bool node_add_arguments(node_arguments_t *arguments, const char *name, const aember_json_t *rule, const char *kind, const node_flags_t *flags, const char *path_prefix);

/// @brief A direct dependency of a member, or of the graph's root.
/// @param graph The graph
/// @param member The member, or NULL for the root
/// @param name Its name
/// @param kind Its kind, or NULL for any
/// @return The dependency, or NULL
const aember_json_t *node_find_dependency(const aember_json_t *graph, const aember_json_t *member, const char *name, const char *kind);

/// @brief Replies a command of one step, or the arguments' error.
/// @param call The call
/// @param change The change, for cannotMake
/// @param tool The tool, its executable
/// @param display_name Its name, for cannotMake
/// @param prefix Arguments before the step's own (Yarn's workspace,
/// pnpm's filter); may be NULL
/// @param arguments The step's arguments
/// @param suffix Arguments after them (npm's workspace); may be NULL
/// @return AEMBER_OK, or AEMBER_FAILED with the error
aember_status_t node_reply_command(aember_call_t *call, const aember_json_t *change, const char *tool, const char *display_name, const aember_strings_t *prefix, const node_arguments_t *arguments, const aember_strings_t *suffix);

/// @brief Replies an error for a value that would read as an option.
/// @return AEMBER_FAILED
aember_status_t node_reply_invalid_argument(aember_call_t *call, const char *value);

/// @brief Replies an error for a change a tool can't make.
/// @return AEMBER_FAILED
aember_status_t node_reply_cannot_make(aember_call_t *call, const aember_json_t *change, const char *display_name);

#endif
