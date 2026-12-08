/**
    @file workspace_members_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for workspaces: finding members, each tool's graph of
    them, and the commands for a member's changes.
    @details
    The cases of the Swift pack's WorkspaceMembersTests: patterns matched
    against folders, members read, npm's, pnpm's and Yarn's graphs of a
    workspace (a sibling dependency resolved to the member's package,
    members and their dependencies left out of the indirect packages,
    required by the members), and the commands for a member's changes,
    with Yarn's need of a member's name.
*/

#include "node_test_support.h"

/// The workspace's root, app and lib package.json files
static const char *const root_manifest = "{\"name\": \"mono\", \"version\": \"1.0.0\", \"private\": true, \"workspaces\": [\"packages/*\"], \"devDependencies\": {\"is-number\": \"^7.0.0\"}}";
static const char *const lib_manifest = "{\"name\": \"@mono/lib\", \"version\": \"1.0.0\", \"dependencies\": {\"has-flag\": \"^4.0.0\"}}";

/// @brief A workspace's folders, with a lockfile.
/// @param sibling How the app requires lib ("*", "workspace:*")
/// @param files Paths and texts, NULL-ended pairs
/// @return The workspace's folder
static char *workspace(const char *sibling, const char *const *files) {
    char *root = temp_folder();
    temp_write(root, "package.json", root_manifest);
    char *app = aember_format("{\"name\": \"@mono/app\", \"version\": \"1.0.0\", \"dependencies\": {\"@mono/lib\": \"%s\", \"chalk\": \"^4.1.0\"}}", sibling);
    temp_write(root, "packages/app/package.json", app);
    free(app);
    temp_write(root, "packages/lib/package.json", lib_manifest);
    for (size_t i = 0; files != NULL && files[i] != NULL; i += 2) {
        temp_write(root, files[i], files[i + 1]);
    }
    return root;
}

/// @brief Reads a workspace's graph with a backend.
static aember_json_t *read_graph(aember_call_fn function, const char *root) {
    char *input = aember_format("{\"manifest\": \"%s/package.json\"}", root);
    aember_status_t status;
    aember_json_t *graph = test_host_invoke(function, input, &status);
    CHECK(status == AEMBER_OK);
    free(input);
    return graph;
}

/// @brief What every backend's graph of the workspace shows.
static void expect_workspace(const aember_json_t *graph, const char *lib_id, const char *chalk_id) {
    CHECK(fields_are(aember_json_get(graph, "dependencies"), "name", (const char *const[]){"is-number", NULL}));
    CHECK(aember_json_get_string(aember_json_at(aember_json_get(graph, "dependencies"), 0), "resolvedID") != NULL);
    CHECK(fields_are(aember_json_get(graph, "members"), "path", (const char *const[]){"packages/app", "packages/lib", NULL}));
    CHECK(fields_are(aember_json_get(graph, "members"), "name", (const char *const[]){"@mono/app", "@mono/lib", NULL}));
    const aember_json_t *app = graph_member(graph, "packages/app");
    CHECK(app != NULL);
    CHECK(fields_are(aember_json_get(app, "dependencies"), "name", (const char *const[]){"@mono/lib", "chalk", NULL}));
    CHECK(same(aember_json_get_string(dependency_named(app, "@mono/lib"), "resolvedID"), lib_id));
    CHECK(same(aember_json_get_string(dependency_named(app, "chalk"), "resolvedID"), chalk_id));
    const aember_json_t *lib = graph_member(graph, "packages/lib");
    CHECK(lib != NULL);
    CHECK(same(aember_json_get_string(lib, "packageID"), lib_id));
    const char *has_flag = aember_json_get_string(dependency_named(lib, "has-flag"), "resolvedID");
    CHECK(has_flag != NULL);
    const char *manifest = aember_json_get_string(lib, "manifest");
    CHECK(manifest != NULL && aember_has_suffix(manifest, "/package.json"));
    CHECK(source_is(graph_package(graph, lib_id), "path", "packages/lib"));
    // Members and the members' own dependencies aren't indirect
    CHECK(indirect_are(graph, "name", (const char *const[]){"ansi-styles", "color-convert", "color-name", "supports-color", NULL}));
    aember_strings_t names;
    aember_strings_init(&names);
    required_by(graph, chalk_id, &names);
    CHECK(list_is(&names, (const char *const[]){"@mono/app", NULL}));
    aember_strings_free(&names);
    aember_strings_init(&names);
    if (has_flag != NULL) {
        required_by(graph, has_flag, &names);
    }
    CHECK(aember_strings_contains(&names, "@mono/lib"));
    CHECK(aember_strings_contains(&names, "supports-color"));
    aember_strings_free(&names);
}

/// @brief The member folders patterns match.
static bool folders_are(const char *root, const char *const *patterns, const char *const *expected) {
    aember_strings_t list;
    aember_strings_init(&list);
    for (size_t i = 0; patterns[i] != NULL; i++) {
        aember_strings_add(&list, patterns[i]);
    }
    aember_strings_t folders;
    aember_strings_init(&folders);
    bool read = node_workspace_folders(test_host_call("{}"), &list, root, &folders);
    bool equal = read && list_is(&folders, expected);
    aember_strings_free(&folders);
    aember_strings_free(&list);
    return equal;
}

/// @brief Patterns find member folders.
static void test_patterns_find_member_folders(void) {
    test_host_reset();
    char *root = temp_folder();
    temp_write(root, "packages/a/package.json", "{}");
    temp_write(root, "packages/b/package.json", "{}");
    temp_write(root, "packages/notes/README.md", "");
    temp_write(root, "packages/a/node_modules/x/package.json", "{}");
    temp_write(root, "apps/web/site/package.json", "{}");
    temp_write(root, "tools/cli/package.json", "{}");
    temp_write(root, ".hidden/package.json", "{}");
    CHECK(folders_are(root, (const char *const[]){"packages/*", NULL}, (const char *const[]){"packages/a", "packages/b", NULL}));
    CHECK(folders_are(root, (const char *const[]){"packages/*", "!packages/b", NULL}, (const char *const[]){"packages/a", NULL}));
    CHECK(folders_are(root, (const char *const[]){"apps/**", NULL}, (const char *const[]){"apps/web/site", NULL}));
    CHECK(folders_are(root, (const char *const[]){"./tools/cli/", "packages/a", NULL}, (const char *const[]){"packages/a", "tools/cli", NULL}));
    CHECK(folders_are(root, (const char *const[]){"pack*/[ab]", NULL}, (const char *const[]){"packages/a", "packages/b", NULL}));
    // The root, node_modules, hidden folders and escapes aren't members
    CHECK(folders_are(root, (const char *const[]){"**", NULL}, (const char *const[]){"apps/web/site", "packages/a", "packages/b", "tools/cli", NULL}));
    CHECK(folders_are(root, (const char *const[]){"../x", ".", NULL}, (const char *const[]){NULL}));
    aember_strings_t patterns;
    aember_json_t *manifest = json("{\"workspaces\": [\"a/*\"]}");
    aember_strings_init(&patterns);
    CHECK(node_workspace_patterns(manifest, &patterns));
    CHECK(list_is(&patterns, (const char *const[]){"a/*", NULL}));
    aember_strings_free(&patterns);
    aember_json_free(manifest);
    manifest = json("{\"workspaces\": {\"packages\": [\"b/*\"], \"nohoist\": [\"x\"]}}");
    aember_strings_init(&patterns);
    CHECK(node_workspace_patterns(manifest, &patterns));
    CHECK(list_is(&patterns, (const char *const[]){"b/*", NULL}));
    aember_strings_free(&patterns);
    aember_json_free(manifest);
    manifest = json("{}");
    aember_strings_init(&patterns);
    CHECK(node_workspace_patterns(manifest, &patterns));
    CHECK(patterns.count == 0);
    aember_strings_free(&patterns);
    aember_json_free(manifest);
    aember_strings_init(&patterns);
    CHECK(node_pnpm_patterns("packages:\n  - 'packages/*'\n  - \"!**/test/**\"\n", &patterns));
    CHECK(list_is(&patterns, (const char *const[]){"packages/*", "!**/test/**", NULL}));
    aember_strings_free(&patterns);
    // A member without a name takes its folder's
    aember_strings_init(&patterns);
    aember_strings_add(&patterns, "packages/*");
    node_member_reads_t members = {0};
    CHECK(node_workspace_members(test_host_call("{}"), &patterns, root, &members));
    const node_member_read_t *unnamed = NULL;
    for (size_t i = 0; i < members.count; i++) {
        if (same(members.items[i].path, "packages/a")) {
            unnamed = &members.items[i];
        }
    }
    CHECK(unnamed != NULL && same(unnamed->name, "a") && !unnamed->has_name);
    node_member_reads_free(&members);
    aember_strings_free(&patterns);
    temp_remove(root);
}

/// @brief Members found a folder level at a time.
static void test_members_are_found_a_folder_level_at_a_time(void) {
    test_host_reset();
    char *root = temp_folder();
    const char *const names[] = {"a", "b", "c", "d"};
    for (size_t i = 0; i < 4; i++) {
        char *path = aember_format("packages/%s/package.json", names[i]);
        char *text = aember_format("{\"name\": \"@mono/%s\"}", names[i]);
        temp_write(root, path, text);
        free(text);
        free(path);
        path = aember_format("apps/%s/site/package.json", names[i]);
        temp_write(root, path, "{}");
        free(path);
    }
    aember_strings_t patterns;
    aember_strings_init(&patterns);
    aember_strings_add(&patterns, "packages/*");
    aember_strings_add(&patterns, "apps/*/site");
    node_member_reads_t members = {0};
    CHECK(node_workspace_members(test_host_call("{}"), &patterns, root, &members));
    CHECK(members.count == 8);
    bool named = false;
    for (size_t i = 0; i < members.count; i++) {
        if (same(members.items[i].path, "packages/a")) {
            named = same(members.items[i].name, "@mono/a") && members.items[i].has_name;
        }
    }
    CHECK(named);
    node_member_reads_free(&members);
    aember_strings_free(&patterns);
    temp_remove(root);
}

/// @brief npm's workspace.
static void test_npm_workspace(void) {
    test_host_reset();
    char *lock = read_fixture("workspace-npm-lock.json", NULL);
    char *root = workspace("*", (const char *const[]){"package-lock.json", lock, NULL});
    aember_json_t *graph = read_graph(npm_read_graph, root);
    expect_workspace(graph, "node_modules/@mono/lib", "node_modules/chalk");
    CHECK(same(aember_json_get_string(graph_member(graph, "packages/app"), "packageID"), "node_modules/@mono/app"));
    aember_json_free(graph);
    free(lock);
    temp_remove(root);
}

/// @brief pnpm's workspace.
static void test_pnpm_workspace(void) {
    test_host_reset();
    char *lock = read_fixture("workspace-pnpm-lock.yaml", NULL);
    char *root = workspace("workspace:*", (const char *const[]){"pnpm-lock.yaml", lock, "pnpm-workspace.yaml", "packages:\n  - \"packages/*\"\n", NULL});
    aember_json_t *graph = read_graph(pnpm_read_graph, root);
    expect_workspace(graph, "@mono/lib@link:packages/lib", "chalk@4.1.2");
    char *path = pnpm_relative_path("../lib", "packages/app");
    CHECK(same(path, "packages/lib"));
    free(path);
    path = pnpm_relative_path("./x/../y", "a");
    CHECK(same(path, "a/y"));
    free(path);
    aember_json_free(graph);
    free(lock);
    temp_remove(root);
}

/// @brief Yarn 1's workspace.
static void test_yarn_classic_workspace(void) {
    test_host_reset();
    char *lock = read_fixture("workspace-yarn-v1.lock", NULL);
    char *root = workspace("*", (const char *const[]){"yarn.lock", lock, NULL});
    aember_json_t *graph = read_graph(yarn_read_graph, root);
    expect_workspace(graph, "@mono/lib@workspace:packages/lib", "chalk@4.1.2");
    CHECK(same(aember_json_get_string(graph_package(graph, "@mono/lib@workspace:packages/lib"), "version"), "1.0.0"));
    aember_json_free(graph);
    free(lock);
    temp_remove(root);
}

/// @brief Yarn 2+'s workspace.
static void test_yarn_modern_workspace(void) {
    test_host_reset();
    char *lock = read_fixture("workspace-yarn-berry.lock", NULL);
    char *root = workspace("workspace:*", (const char *const[]){"yarn.lock", lock, NULL});
    aember_json_t *graph = read_graph(yarn_read_graph, root);
    expect_workspace(graph, "@mono/lib@workspace:packages/lib", "chalk@npm:4.1.2");
    CHECK(same(aember_json_get_string(graph_member(graph, "packages/app"), "packageID"), "@mono/app@workspace:packages/app"));
    // A workspace's own lock entry gives its dependencies
    CHECK(strings_are(aember_json_get(graph_package(graph, "@mono/lib@workspace:packages/lib"), "dependencies"), (const char *const[]){"has-flag@npm:4.0.0", NULL}));
    aember_json_free(graph);
    free(lock);
    temp_remove(root);
}

/// @brief Members without a lockfile.
static void test_members_without_a_lockfile(void) {
    test_host_reset();
    char *root = workspace("*", NULL);
    aember_json_t *graph = read_graph(npm_read_graph, root);
    CHECK(!aember_json_bool(aember_json_get(graph, "isResolved"), true));
    const aember_json_t *members = aember_json_get(graph, "members");
    CHECK(fields_are(members, "name", (const char *const[]){"@mono/app", "@mono/lib", NULL}));
    for (size_t i = 0; i < aember_json_count(members); i++) {
        const aember_json_t *dependencies = aember_json_get(aember_json_at(members, i), "dependencies");
        for (size_t j = 0; j < aember_json_count(dependencies); j++) {
            CHECK(aember_json_get_string(aember_json_at(dependencies, j), "resolvedID") == NULL);
        }
    }
    aember_json_free(graph);
    temp_remove(root);
}

// MARK: - Commands

/// The member changed, and the graph that has it
static const char *const member_json = "{\"name\": \"@mono/app\", \"path\": \"packages/app\", \"manifest\": \"/w/packages/app/package.json\", \"dependencies\": [{\"name\": \"chalk\", \"rule\": {\"type\": \"requirement\", \"value\": \"^4.1.0\"}, \"kind\": \"normal\"}], \"hasName\": true}";
static const char *const unnamed_json = "{\"name\": \"app\", \"path\": \"packages/app\", \"manifest\": \"/w/packages/app/package.json\", \"dependencies\": [{\"name\": \"chalk\", \"rule\": {\"type\": \"requirement\", \"value\": \"^4.1.0\"}, \"kind\": \"normal\"}], \"hasName\": false}";
static const char *const members_graph = "{\"rootName\": \"mono\", \"dependencies\": [], \"packages\": [], \"members\": [{\"name\": \"@mono/app\", \"path\": \"packages/app\", \"manifest\": \"/w/packages/app/package.json\", \"dependencies\": [{\"name\": \"chalk\", \"rule\": {\"type\": \"requirement\", \"value\": \"^4.1.0\"}, \"kind\": \"normal\"}], \"hasName\": true}]}";

/// @brief Whether a member's change makes a line.
static bool member_line_is(aember_call_fn function, const char *change, const char *member, const char *const *expected) {
    aember_status_t status;
    aember_json_t *reply = command_for(function, "/w/package.json", change, members_graph, member, &status);
    bool equal = status == AEMBER_OK && command_is(reply, expected);
    aember_json_free(reply);
    return equal;
}

/// @brief Whether a member's change is refused.
static bool member_refused(aember_call_fn function, const char *change, const char *member) {
    aember_status_t status;
    aember_json_t *reply = command_for(function, "/w/package.json", change, members_graph, member, &status);
    bool refused = status == AEMBER_FAILED && aember_json_get_string(reply, "error") != NULL;
    aember_json_free(reply);
    return refused;
}

/// @brief npm's commands for a member.
static void test_npm_member_commands(void) {
    test_host_reset();
    CHECK(member_line_is(npm_command, "{\"type\": \"add\", \"spec\": {\"name\": \"lodash\", \"rule\": {\"type\": \"upToNextMajor\", \"value\": \"4.17.0\"}}, \"kind\": \"dev\"}", member_json, (const char *const[]){"npm", "install", "lodash@^4.17.0", "--save-dev", "--workspace", "packages/app", NULL}));
    CHECK(member_line_is(npm_command, "{\"type\": \"remove\", \"name\": \"chalk\", \"kind\": \"normal\"}", member_json, (const char *const[]){"npm", "uninstall", "chalk", "--workspace", "packages/app", NULL}));
    CHECK(member_line_is(npm_command, "{\"type\": \"changeRule\", \"name\": \"chalk\", \"kind\": \"normal\", \"rule\": {\"type\": \"requirement\", \"value\": \"^5.0.0\"}}", member_json, (const char *const[]){"npm", "install", "chalk@^5.0.0", "--workspace", "packages/app", NULL}));
    CHECK(member_line_is(npm_command, "{\"type\": \"update\", \"names\": [\"chalk\"]}", member_json, (const char *const[]){"npm", "update", "chalk", NULL}));
    CHECK(member_line_is(npm_command, "{\"type\": \"resolve\"}", member_json, (const char *const[]){"npm", "install", NULL}));
    // The member's own dependency, not the root's
    CHECK(member_refused(npm_command, "{\"type\": \"changeRule\", \"name\": \"is-number\", \"kind\": \"dev\", \"rule\": {\"type\": \"requirement\", \"value\": \"^7\"}}", member_json));
}

/// @brief pnpm's commands for a member.
static void test_pnpm_member_commands(void) {
    test_host_reset();
    CHECK(member_line_is(pnpm_command, "{\"type\": \"add\", \"spec\": {\"name\": \"lodash\", \"rule\": null}, \"kind\": \"normal\"}", member_json, (const char *const[]){"pnpm", "--filter", "./packages/app", "add", "lodash", NULL}));
    CHECK(member_line_is(pnpm_command, "{\"type\": \"remove\", \"name\": \"chalk\", \"kind\": \"normal\"}", member_json, (const char *const[]){"pnpm", "--filter", "./packages/app", "remove", "chalk", NULL}));
    CHECK(member_line_is(pnpm_command, "{\"type\": \"changeRule\", \"name\": \"chalk\", \"kind\": \"normal\", \"rule\": {\"type\": \"exact\", \"value\": \"5.3.0\"}}", member_json, (const char *const[]){"pnpm", "--filter", "./packages/app", "add", "chalk@5.3.0", "--save-exact", NULL}));
    CHECK(member_line_is(pnpm_command, "{\"type\": \"update\", \"names\": []}", member_json, (const char *const[]){"pnpm", "update", NULL}));
}

/// @brief Whether Yarn's command for a member's change is a line.
static bool yarn_member_line_is(const char *change, const char *member, bool modern, const char *const *expected) {
    aember_json_t *parsed_change = json(change);
    aember_json_t *parsed_graph = json(members_graph);
    aember_json_t *parsed_member = json(member);
    aember_status_t status = yarn_reply_command(test_host_call("{}"), parsed_change, parsed_graph, parsed_member, modern);
    aember_json_t *reply = json(test_host_reply());
    bool equal = expected != NULL ? status == AEMBER_OK && command_is(reply, expected) : status == AEMBER_FAILED && error_is(reply, "cannotMake");
    aember_json_free(reply);
    aember_json_free(parsed_member);
    aember_json_free(parsed_graph);
    aember_json_free(parsed_change);
    return equal;
}

/// @brief Yarn's commands for a member, which needs a name.
static void test_yarn_member_commands(void) {
    test_host_reset();
    for (int modern = 0; modern <= 1; modern++) {
        CHECK(yarn_member_line_is("{\"type\": \"add\", \"spec\": {\"name\": \"lodash\", \"rule\": null}, \"kind\": \"dev\"}", member_json, modern, (const char *const[]){"yarn", "workspace", "@mono/app", "add", "lodash", "--dev", NULL}));
        CHECK(yarn_member_line_is("{\"type\": \"remove\", \"name\": \"chalk\", \"kind\": \"normal\"}", member_json, modern, (const char *const[]){"yarn", "workspace", "@mono/app", "remove", "chalk", NULL}));
        CHECK(yarn_member_line_is("{\"type\": \"changeRule\", \"name\": \"chalk\", \"kind\": \"normal\", \"rule\": {\"type\": \"requirement\", \"value\": \"^5.0.0\"}}", member_json, modern, (const char *const[]){"yarn", "workspace", "@mono/app", "add", "chalk@^5.0.0", NULL}));
        CHECK(yarn_member_line_is("{\"type\": \"resolve\"}", member_json, modern, (const char *const[]){"yarn", "install", NULL}));
        // Yarn names a workspace by its package name
        CHECK(yarn_member_line_is("{\"type\": \"add\", \"spec\": {\"name\": \"lodash\", \"rule\": null}, \"kind\": \"normal\"}", unnamed_json, modern, NULL));
    }
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_patterns_find_member_folders();
    test_members_are_found_a_folder_level_at_a_time();
    test_npm_workspace();
    test_pnpm_workspace();
    test_yarn_classic_workspace();
    test_yarn_modern_workspace();
    test_members_without_a_lockfile();
    test_npm_member_commands();
    test_pnpm_member_commands();
    test_yarn_member_commands();
    test_host_free();
    return finish("workspace_members_test");
}
