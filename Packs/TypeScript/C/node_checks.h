/**
    @file node_checks.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Check for Updates and registry search for npm, pnpm and Yarn.
    @details
    The registries a project uses (.npmrc), the registry's search and
    abbreviated metadata, the update check against them, and the audit
    reports npm, pnpm and Yarn print. The parsers take JSON already read,
    for tests with saved output; the check and search functions go
    through the host's http_get and run.
*/

#ifndef NODE_CHECKS_H
#define NODE_CHECKS_H

#include "aember_json.h"
#include "aember_util.h"

/// The registry a project uses when .npmrc names none
#define NODE_DEFAULT_REGISTRY "https://registry.npmjs.org"

// MARK: - Registries

/// @brief The npm registries a project uses, from .npmrc.
typedef struct node_registries {
    /// The default registry, without a trailing slash
    char *registry;
    /// Scopes (@scope), lowercased, and their registries, in step
    aember_strings_t scopes;
    aember_strings_t urls;
    bool failed;
} node_registries_t;

/// @brief Sets the configuration to registry.npmjs.org alone.
void node_registries_init(node_registries_t *registries);

/// @brief Frees a configuration.
void node_registries_free(node_registries_t *registries);

/// @brief Takes an .npmrc's registry lines over what is set:
/// "registry=URL" sets the default, "@scope:registry=URL" a scope's;
/// other lines and comments are ignored.
/// @param registries The configuration
/// @param text The file
void node_registries_read(node_registries_t *registries, const char *text);

/// @brief The registry serving a package: its scope's, else the default.
/// @param registries The configuration
/// @param name "@scope/name" or "name"
/// @return The registry's URL, valid while the configuration is
const char *node_registries_for(const node_registries_t *registries, const char *name);

/// @brief The configuration for a project: the user's ~/.npmrc, then the
/// project's, read through the host.
/// @param call The call
/// @param folder The project's folder
/// @param registries Set to the configuration
void node_registries_load(aember_call_t *call, const char *folder, node_registries_t *registries);

// MARK: - Registry Answers

/// @brief A string as one URL query value or path segment: everything but
/// letters, digits and -._~ percent-encoded.
/// @return It, allocated
char *node_url_component(const char *text);

/// @brief The address of a package's abbreviated metadata; a scoped name
/// keeps its @ and has its / encoded.
/// @param registry The registry
/// @param name The package
/// @return It, allocated
char *node_details_url(const char *registry, const char *name);

/// @brief The host of a URL, for errors.
/// @return It, allocated
char *node_url_host(const char *url);

/// @brief Writes the search reply's results from the registry's answer, in
/// its order.
/// @param writer Gets the results array
/// @param answer The answer
/// @return false without an objects list (nothing written)
bool node_write_search(aember_json_writer_t *writer, const aember_json_t *answer);

/// @brief A package's versions from its abbreviated metadata: the latest
/// dist-tag first, then the rest newest first.
/// @param object The document
/// @param versions Gets the versions
/// @return false without a versions object
bool node_parse_versions(const aember_json_t *object, aember_strings_t *versions);

// MARK: - Checks

/// @brief The ids of the packages whose versions are asked for: the
/// direct dependencies from the registry, with a requirement that reads
/// as a range.
/// @param graph The graph's JSON
/// @param ids Gets the ids, in the dependencies' order
void node_checked_packages(const aember_json_t *graph, aember_strings_t *ids);

/// @brief The problem line for a tool that failed: the first line it
/// printed that isn't blank, else "<command> failed".
/// @return It, allocated
char *node_tool_problem(const char *command, const char *message);

/// @brief Names joined as an English list: "a", "a and b", "a, b, and c".
/// @return It, allocated
char *node_english_list(const aember_strings_t *names);

/// @brief Writes the advisories of `npm audit --json`'s report (version
/// 2): each vulnerable package's own advisories in "via", on the packages
/// its "nodes" name.
/// @param writer Gets advisory objects, in an array already begun
/// @param report The report
/// @param graph The graph's JSON
void node_write_npm_audit(aember_json_writer_t *writer, const aember_json_t *report, const aember_json_t *graph);

/// @brief Writes advisories in npm's older format (pnpm audit, Yarn 1):
/// each on every package with its module's name and one of the versions
/// its findings list.
/// @param writer Gets advisory objects, in an array already begun
/// @param advisories The advisory objects
/// @param count How many
/// @param graph The graph's JSON
void node_write_legacy_advisories(aember_json_writer_t *writer, const aember_json_t *const *advisories, size_t count, const aember_json_t *graph);

/// @brief Writes `pnpm audit --json`'s advisories.
/// @param writer Gets advisory objects, in an array already begun
/// @param report The report
/// @param graph The graph's JSON
/// @return false when it isn't a report (no advisories object)
bool node_write_pnpm_audit(aember_json_writer_t *writer, const aember_json_t *report, const aember_json_t *graph);

/// @brief Writes Yarn's audit advisories, from its JSON lines.
/// @details
/// Yarn 1's auditAdvisory lines hold advisories in npm's older format;
/// Yarn 2+'s lines are one advisory each. Output without JSON lines is
/// no advisories when Yarn exited without an error.
/// @param writer Gets advisory objects, in an array already begun
/// @param output What the audit printed
/// @param length Its length
/// @param status How it exited
/// @param modern Whether it was Yarn 2+'s
/// @param graph The graph's JSON
/// @return false when the output isn't a report
bool node_write_yarn_audit(aember_json_writer_t *writer, const char *output, size_t length, int status, bool modern, const aember_json_t *graph);

/// @brief Which tool's audit a check runs.
typedef enum node_audit {
    NODE_AUDIT_NPM,
    NODE_AUDIT_PNPM,
    NODE_AUDIT_YARN_CLASSIC,
    NODE_AUDIT_YARN_MODERN
} node_audit_t;

/// @brief Checks a graph: asks the registries for the direct
/// dependencies' versions, then runs the audit, and replies {"updates",
/// "advisories", "problems"}.
/// @param call {"manifest", "graph"}
/// @param audit The audit to run
/// @return AEMBER_OK, or AEMBER_CANCELED
aember_status_t node_check(aember_call_t *call, node_audit_t audit);

#endif
