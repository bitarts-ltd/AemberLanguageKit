/**
    @file aember_pack.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    The C interface between Aember's language packs and the programs that
    load them.
    @details
    A pack is a shared library that exports one function,
    aember_pack_entry(), which returns the pack's descriptor: its ABI
    version, its manifest, and tables of what it contributes.

    Two kinds of program load a pack. The editor reads only the
    descriptor's data and calls its grammars, to parse files as they are
    typed. The pack host, next to the project's files, runs the pack's
    functions too: detecting build systems, making build and package
    commands, reading package graphs, parsing build output, finding and
    preparing language servers.

    Data and behavior are kept apart:

    - **Data** is static, in the descriptor: languages, their queries and
      code graph rules, language servers' commands, package managers'
      file names. Nothing is computed to read it.
    - **Behavior** is functions in the contribution tables. Each takes an
      aember_call_t, whose input is JSON (or, where a function says so,
      plain text), and answers with JSON through the host's reply(). The
      shapes are documented with each function, and are the shapes the
      server's protocol carries, so a result passes through unchanged.
    - **The host** is a table of functions the loader gives the pack: the
      project's files, its processes, settings, HTTP and the log. They
      block until done: the pack host runs where the files are. Nothing in
      the table assumes POSIX: paths are UTF-8 strings, processes are
      opaque handles, and there are no file descriptors or signal numbers.

    **Versions.** AEMBER_PACK_ABI_MAJOR and AEMBER_PACK_ABI_MINOR are the
    ABI this header describes, and a pack's descriptor records the version
    it was built with. A loader takes a pack of its own major version and a
    minor version no newer than its own; while the major version is 0, the
    minor versions must be equal (aember_pack_abi_compatible()). A minor
    version only adds: functions at the end of the host table, fields at
    the end of the structures a pack fills in, and keys in JSON. A loader
    reads a field only from packs built for the minor version that added
    it, and a pack calls a host function only when the host's
    abi_minor has it. Structures marked frozen never change.

    **Threads.** A loader may make calls on any thread, and several at
    once, except that one output parser is only ever called from one
    thread at a time. A pack keeps no state between calls but what its
    output parsers hold, or guards it.

    **Memory.** What a pack passes the host stays the pack's; the host
    copies what it keeps. What the host returns through a pointer to a
    pointer is the host's allocation, which the pack gives back with
    release(). Strings are UTF-8 and NUL-terminated unless a length comes
    with them.

    **JSON.** Inputs are objects; a key that is absent and one whose value
    is null mean the same. A pack ignores keys it doesn't know, and a
    loader too. Paths are absolute and in the host's own form. Numbers
    that count (lines, columns, offsets) are integers; lines and columns
    are 1-based, offsets 0-based bytes of UTF-8.

    **Errors.** A function returns AEMBER_OK with its result, or another
    status with a reply of {"error": "<code>", "message": "<text for the
    user>", ...}: the codes each function can give are listed with it. A
    function that replies nothing replies null.
*/

#ifndef AEMBER_PACK_H
#define AEMBER_PACK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// The ABI's major version: a loader refuses a pack of another
#define AEMBER_PACK_ABI_MAJOR 0

/// The ABI's minor version: additions
#define AEMBER_PACK_ABI_MINOR 2

/// The symbol a pack exports
#define AEMBER_PACK_ENTRY_SYMBOL "aember_pack_entry"

/// Marks the entry point for export from the shared library
#if defined(_WIN32)
#define AEMBER_PACK_EXPORT __declspec(dllexport)
#else
#define AEMBER_PACK_EXPORT __attribute__((visibility("default")))
#endif

// MARK: - Common Types

/// @brief What a call or a host function came to.
typedef enum aember_status {
    /// Done
    AEMBER_OK = 0,
    /// It failed: the reply, if any, says why
    AEMBER_FAILED = 1,
    /// Nothing is at the path, or no such thing exists
    AEMBER_NOT_FOUND = 2,
    /// Something is already at the path
    AEMBER_EXISTS = 3,
    /// The host or the system refused it
    AEMBER_DENIED = 4,
    /// It ran past its time
    AEMBER_TIMED_OUT = 5,
    /// The call was canceled
    AEMBER_CANCELED = 6,
    /// The host, or this loader, doesn't do it
    AEMBER_UNSUPPORTED = 7
} aember_status_t;

/// @brief A key and its value. Frozen.
typedef struct aember_pair {
    const char *key;
    const char *value;
} aember_pair_t;

/// @brief Text shown to the user: English, and translations by language
/// code ("de", "pt-BR"). Frozen.
/// @details
/// The loader picks the translation for the user's preferred languages,
/// falling back from a region ("pt-BR") to its language ("pt"), and to
/// English last.
typedef struct aember_text {
    /// The English text; never NULL where a text is required
    const char *english;
    /// Translations, ended by a pair whose key is NULL; NULL for none
    const aember_pair_t *translations;
} aember_text_t;

/// @brief One call to a pack's function, made by the host.
/// @details
/// The host allocates it, so it grows at the end in later minor versions.
typedef struct aember_call aember_call_t;

/// @brief The host's services; see the host table below.
typedef struct aember_host aember_host_t;

/// @brief A function in a contribution table.
/// @param call The call: its input, and the host to reply through
/// @return AEMBER_OK with the result replied, or another status with an
/// error replied
typedef aember_status_t (*aember_call_fn)(aember_call_t *call);

struct aember_call {
    /// The host's services
    const aember_host_t *host;
    /// The call's input: JSON unless the function says otherwise
    const char *input;
    /// The input's length in bytes, without its terminating NUL
    size_t input_length;
    /// The project's root folder; NULL for a call that concerns no
    /// project (activate)
    const char *project_root;
    /// The host's own; a pack doesn't touch it
    void *host_data;
};

// MARK: - Languages

/// @brief A language's tree-sitter queries, as their source. Frozen.
typedef struct aember_queries {
    /// highlights.scm: names nodes with the capture names themes color
    /// (@keyword, @string, @function, ...)
    const char *highlights;
    /// injections.scm: other languages inside this one
    const char *injections;
    /// locals.scm: scopes, definitions and references
    const char *locals;
    /// folds.scm: what can be folded
    const char *folds;
} aember_queries_t;

/// @brief What kind of symbol a declaration is.
typedef enum aember_symbol_kind {
    AEMBER_SYMBOL_OTHER = 0,
    AEMBER_SYMBOL_FUNCTION,
    AEMBER_SYMBOL_METHOD,
    AEMBER_SYMBOL_INITIALIZER,
    AEMBER_SYMBOL_PROPERTY,
    AEMBER_SYMBOL_VARIABLE,
    AEMBER_SYMBOL_CONSTANT,
    AEMBER_SYMBOL_CLASS,
    AEMBER_SYMBOL_STRUCT,
    AEMBER_SYMBOL_ENUM,
    AEMBER_SYMBOL_EXTENSION,
    AEMBER_SYMBOL_ENUM_CASE,
    AEMBER_SYMBOL_PROTOCOL,
    AEMBER_SYMBOL_INTERFACE,
    AEMBER_SYMBOL_TYPE_ALIAS,
    AEMBER_SYMBOL_MODULE,
    AEMBER_SYMBOL_NAMESPACE,
    AEMBER_SYMBOL_MACRO
} aember_symbol_kind_t;

/// @brief A declaration's node type and the kind of symbol it declares.
/// Frozen.
typedef struct aember_symbol_rule {
    /// The node type ("function_item"); NULL ends a list
    const char *node_type;
    /// The kind it declares
    aember_symbol_kind_t kind;
} aember_symbol_rule_t;

/// @brief A declaration whose kind a keyword child decides. Frozen.
typedef struct aember_kind_keyword {
    /// The declaration's node type ("class_declaration"); NULL ends a list
    const char *node_type;
    /// The keyword child's node type ("struct")
    const char *keyword;
    /// The kind it makes the declaration
    aember_symbol_kind_t kind;
} aember_kind_keyword_t;

/// @brief A syntax tree's node, as the host hands it to a pack. Frozen.
/// @details
/// Opaque: a pack reads it only through the host's node functions, and
/// only during the call it came with.
typedef struct aember_node {
    uint64_t opaque[4];
} aember_node_t;

/// @brief How the code graph reads one language's syntax trees.
/// @details
/// Every name is a node type of the language's grammar. The walk is the
/// host's; a language says which node types are declarations and of what
/// kind, which are imports and anonymous functions, and where its grammar
/// names things unusually. A function declared directly in a class,
/// struct, enum, extension, protocol or interface is a method in every
/// language, and variables inside functions are locals, which the graph
/// leaves out. Lists of strings end with NULL; each list may be NULL.
typedef struct aember_code_graph {
    /// Declaration node types and their kinds. A declaration is named by
    /// its first identifier, unless name_fields or name_child_types say
    /// otherwise.
    const aember_symbol_rule_t *symbols;
    /// Declarations whose kind a keyword child decides
    const aember_kind_keyword_t *kind_keywords;
    /// Declarations named by a field: node type and field ("impl_item",
    /// "type")
    const aember_pair_t *name_fields;
    /// Declarations named by a child of a node type: node type and the
    /// child's type ("init_declaration", "init")
    const aember_pair_t *name_child_types;
    /// Declarations whose name is a use of another symbol, still counted
    /// as a use (a Rust impl's type)
    const char *const *names_are_uses;
    /// Import node types; their text is read as an import
    const char *const *imports;
    /// Anonymous function node types: named only by a "name" field, and
    /// their variables are locals
    const char *const *anonymous_functions;
    /// Declarator node types that name their declaration's own variable
    /// when first in it, and the declarations they do it in, one pair
    /// each ("variable_declarator", "lexical_declaration")
    const aember_pair_t *first_declarators;
    /// Modifiers that keep a declaration to its file ("private")
    const char *const *file_scoped_modifiers;
    /// For languages whose argument labels choose the function called:
    /// the node types that are calls; NULL when calls aren't read by
    /// their labels
    const char *const *call_node_types;
    /// @brief Reads a call by its labels.
    /// @details
    /// The node is of one of call_node_types, read through the host's
    /// node functions; the input is the file's text, not JSON.
    /// Reply: {"name": string or null, "shape": string, "labelLocations":
    /// [offset], "foldedCalls": [[start, end]]}, or null when the node
    /// isn't a call after all. name is null for a call that can't be
    /// counted (a reference, a subscript, a call of a call's result);
    /// shape is a key accepts understands; labelLocations are where the
    /// called name and argument labels start, which aren't uses;
    /// foldedCalls are nested calls the call took in, which aren't read
    /// again.
    aember_status_t (*call_shape)(aember_call_t *call, aember_node_t node);
    /// @brief Whether a call of a shape could call a declaration; errs
    /// toward true when the signature can't be read.
    /// @details
    /// Input: {"shape": string, "signature": string}, the signature as
    /// the code graph keeps it ("(at url: URL) -> Data"). Reply: boolean.
    aember_call_fn accepts;
} aember_code_graph_t;

/// @brief One language.
/// @details
/// Lists of strings end with NULL; each list may be NULL. Matching of
/// extensions and names ignores case.
typedef struct aember_language {
    /// The language's name, lowercase ("swift", "cpp", "tsx"): the name
    /// editors, themes and the loader's own definitions know it by
    const char *id;
    /// The name shown to the user ("C++")
    aember_text_t display_name;
    /// File extensions, without the dot ("swift")
    const char *const *extensions;
    /// Whole file names ("makefile")
    const char *const *file_names;
    /// Starts of file names ("makefile.")
    const char *const *file_name_prefixes;
    /// Interpreters in a shebang line, matched as the start of the
    /// interpreter's name ("python" matches python3)
    const char *const *shebang_interpreters;
    /// The language servers' name for it ("typescriptreact"); NULL when
    /// no server serves it
    const char *lsp_language_id;
    /// LSP names for particular extensions, where they differ ("mm",
    /// "objective-cpp")
    const aember_pair_t *lsp_language_ids_by_extension;
    /// What starts a line comment ("//"); NULL for none
    const char *line_comment;
    /// What starts and ends a block comment ("/*", "*/"); NULL for none
    const char *block_comment_start;
    const char *block_comment_end;
    /// What starts a documentation comment ("///"); NULL for none
    const char *doc_comment;
    /// The grammar's tree_sitter_<name>(), returning its const TSLanguage
    /// *; NULL uses the loader's own grammar for the language, if any
    const void *(*grammar)(void);
    /// The tree-sitter ABI version the grammar was generated for; 0 when
    /// not known
    int grammar_abi;
    /// The grammar's queries; a missing highlights query uses the
    /// loader's own for the language, if any
    aember_queries_t queries;
    /// A language whose queries come before this one's, for grammars
    /// whose queries only add to another's (TypeScript's to
    /// JavaScript's); NULL for none
    const char *inherits_queries_from;
    /// How the code graph reads the language's trees; NULL reads them
    /// with the loader's own table of common node names
    const aember_code_graph_t *code_graph;
} aember_language_t;

// MARK: - Language Servers

/// @brief When a running language server restarts; flags.
typedef enum aember_restart_trigger {
    /// The project's compilation database was written again
    AEMBER_RESTART_COMPILATION_DATABASE = 1 << 0,
    /// A buildServer.json was written for the project
    AEMBER_RESTART_BUILD_SERVER = 1 << 1
} aember_restart_trigger_t;

/// @brief One language server.
/// @details
/// Where several serve a language, the first found, by priority, runs.
/// Languages with the same server_key share one running server per
/// project. The functions are optional, and run on the project's host.
typedef struct aember_language_server {
    /// Its name, unique across packs ("clangd")
    const char *name;
    /// The command: a name found on the PATH and in the usual folders, or
    /// a path
    const char *executable;
    /// Its arguments; NULL-ended, or NULL for none
    const char *const *arguments;
    /// The LSP language IDs it serves; NULL-ended
    const char *const *languages;
    /// The key its languages share one server under; NULL gives each
    /// language its own
    const char *server_key;
    /// Lower runs first when several serve a language
    int priority;
    /// Folders to look in after the usual ones ("~/.cargo/bin"); "~" is
    /// the host user's home, and a component of "*" every folder there,
    /// newest version first; NULL-ended, or NULL
    const char *const *search_directories;
    /// Sent with initialize, as JSON; NULL for none
    const char *initialization_options;
    /// What to install, shown when it isn't found
    aember_text_t install_guidance;
    /// When it restarts: aember_restart_trigger_t flags
    uint32_t restart_triggers;
    /// @brief Finds the executable itself, before the usual search.
    /// @details
    /// Input: {}. Reply: the path as a string, or null when it isn't there.
    aember_call_fn locate;
    /// @brief Whether an executable found can serve LSP (a version
    /// check); one refused counts as not found.
    /// @details
    /// Input: {"path": string}. Reply: boolean.
    aember_call_fn accepts;
    /// @brief The arguments for the project.
    /// @details
    /// Input: {"arguments": [string]}, the configured arguments. Reply:
    /// [string].
    aember_call_fn project_arguments;
    /// @brief Runs before the server starts for the project.
    /// @details
    /// Input: {}. Reply: null.
    aember_call_fn prepare;
    /// The id of the tool (aember_tool_t) that provides the executable,
    /// found and installed as the tool says; NULL finds executable as
    /// above. locate still runs first. (0.2)
    const char *tool;
} aember_language_server_t;

// MARK: - Tools

/// @brief Where a tool comes from, and so whether the host may install it.
typedef enum aember_tool_kind {
    /// The project's own (a linter pinned with its plugins): found only in
    /// the project's folders, never installed
    AEMBER_TOOL_PROJECT = 0,
    /// Comes with a toolchain (clangd with LLVM, rust-analyzer with
    /// rustup): found next to it or on the PATH, guidance when missing
    AEMBER_TOOL_TOOLCHAIN = 1,
    /// Installed by the host when it isn't found, into a folder of its own
    /// for the user, as the tool's source says
    AEMBER_TOOL_MANAGED = 2
} aember_tool_kind_t;

/// @brief How a managed tool is installed.
typedef enum aember_tool_source {
    /// A release download per platform, checked by its SHA-256
    AEMBER_SOURCE_RELEASE = 0,
    /// An npm package at a version, run on the host's managed Node
    AEMBER_SOURCE_NPM = 1,
    /// A pip package at a version, in a virtual environment of its own,
    /// made with the host's Python
    AEMBER_SOURCE_PIP = 2
} aember_tool_source_t;

/// @brief A managed tool's download for one platform.
/// @details
/// The download is an archive (.tar.gz, .tgz, .tar.xz, .zip), a gzipped
/// executable (.gz), or the executable itself, told by the URL's end.
typedef struct aember_tool_release {
    /// "macos", "linux-x86_64", "linux-arm64"
    const char *platform;
    /// Where it is downloaded from
    const char *url;
    /// Its SHA-256, in lowercase hex
    const char *sha256;
    /// The executable's path in the archive; NULL when the download is the
    /// executable
    const char *executable;
} aember_tool_release_t;

/// @brief A command that installs a tool with a package manager, shown
/// when the host can't install it itself.
typedef struct aember_tool_guidance {
    /// "brew", "apt", "dnf", "pacman", "rustup", "npm", "pip", or "any"
    /// for words that suit every host
    const char *manager;
    /// The command, or the words for "any"
    const char *command;
} aember_tool_guidance_t;

/**
    @brief A program a pack's contributions run: a language server or a
    linter.
    @details
    The host finds a tool in this order, and reports where it came from:
    the project's folders (project_paths), a path the user set (the host
    setting path_setting), the PATH and search_directories, then, for a
    managed tool, the copy installed for the user. A tool of the project's
    is looked for only in the project. (0.2)
*/
typedef struct aember_tool {
    /// Unique across packs ("pylsp", "typescript-language-server")
    const char *id;
    /// The name shown in the setup report
    aember_text_t display_name;
    aember_tool_kind_t kind;
    /// The command's name ("pylsp")
    const char *executable;
    /// Folders in the project to look in, relative to its root
    /// ("node_modules/.bin", ".venv/bin"); NULL-ended, or NULL
    const char *const *project_paths;
    /// Folders to look in after the PATH, as a language server's;
    /// NULL-ended, or NULL
    const char *const *search_directories;
    /// The host setting that holds a path the user set ("pylspPath");
    /// NULL for none
    const char *path_setting;
    /// A managed tool's version, installed into a folder of its own
    const char *version;
    /// How a managed tool is installed
    aember_tool_source_t source;
    /// An npm or pip package's name, as its installer is given it
    /// ("python-lsp-server[all]")
    const char *package;
    /// A release tool's downloads; NULL-ended
    const aember_tool_release_t *const *releases;
    /// How to install it by hand; NULL-ended, or NULL
    const aember_tool_guidance_t *const *guidance;
} aember_tool_t;

// MARK: - Build Systems

/**
    @brief One kind of build system.
    @details
    The loader asks each build system to detect itself in the project's
    root, lowest priority first, and the project gets the first that does.
    The included ones: SwiftPM 100, Cargo 200, CMake 300, Ninja 400, Xcode
    500, Make 600, TypeScript 700, Python 800, PHP 900. A pack's build
    system with the id of one the loader already has takes its place.

    A detected system is JSON, passed back to the system's other
    functions as "system":

        {"id": string, "displayName": string, "buildFiles": [string],
         "state": any}

    id names the project's .aember/<id>-env files. buildFiles are paths
    relative to the root, preferred first; the compilation database's
    cache follows the first that exists, so it is the file that changes
    when the build does. state is the system's own, anything JSON holds
    (an Xcode project's path, a CMake build folder), and two detections
    with equal JSON are the same system.

    Commands come only from the build system or the project's
    .aember/build.json, never from an agent: an agent picks build or test
    and at most a filter, which the loader checks before a system sees it.

    Shapes:

        config (.aember/build.json, every key optional):
        {"build": [string], "test": [string], "testFilter": [string],
         "scheme": string, "destination": string, "configuration": string,
         "buildDirectory": string}

        command:
        {"steps": [{"executable": string, "arguments": [string]}],
         "environment": string, "report": {"path": string, "format":
         string} or null}

    A command's steps run in order until one fails, in the environment of
    the .aember/<environment>-env files. An executable is a name found on
    the PATH, a path relative to the root, or an absolute path. A report is
    what the command writes, read when it ends: format "junit" the loader
    reads itself, any other by the report reader of that id.
*/
typedef struct aember_build_system {
    /// The id of the systems it detects ("swiftpm")
    const char *id;
    /// Lower is asked first
    int priority;
    /// @brief Detects the system in the project's root.
    /// @details
    /// Input: {}. Reply: the system, or null when the root has none.
    aember_call_fn detect;
    /// @brief The command for an action, when build.json gives none;
    /// optional, NULL when the system has none.
    /// @details
    /// Input: {"system": system, "action": "build" or "test", "config":
    /// config or null, "filter": string or null, "outputDirectory":
    /// string, "tools": {name: path}}. filter is only given for test, and
    /// neither starts with "-" nor spans lines. outputDirectory is where
    /// reports go. tools are build tools to run in place of those found
    /// on the PATH ("cmake": "/path"), as tests give them.
    /// Reply: command.
    /// Errors: "unsupported" (no command for the action), "noCommand"
    /// (message: why), "badFilter" (message: why).
    aember_call_fn command;
    /// @brief Writes what the language servers need from the system;
    /// optional, NULL when they read the project's own files.
    /// @details
    /// Input: {"system": system, "tools": {name: path}}. Progress lines go
    /// to the host's output().
    /// Reply: {"kind": "generated" | "buildServer" | "native", "path":
    /// string}: a compile_commands.json written for clangd, a
    /// buildServer.json for sourcekit-lsp, or the file or folder the
    /// language server reads as it is.
    /// Errors: "toolNotFound" (tool: string), "failed" (message).
    aember_call_fn compilation_database;
} aember_build_system_t;

// MARK: - Build Output and Reports

/**
    @brief Reads one tool's console output, a line at a time.
    @details
    The loader makes a parser of each output parser for every run, and
    hands each line, without colors or carriage returns, to the parsers in
    turn: first a parser in the middle of a block, then every pack's
    parsers, and last the loader's own for compiler lines
    (path:line:column: error: message). The first that takes a line ends
    its turn, so a parser takes only lines it is sure are its tool's.

    A parser's replies carry what it found as operations on the run's
    records, applied in order:

        {"op": "add", "diagnostic": diagnostic}
            adds a diagnostic, unless the same one was added already
        {"op": "noteToLast", "note": note}
            adds a note to the last diagnostic
        {"op": "placeLast", "path": string, "line": int, "column": int}
            gives the last diagnostic a place, if it has none
        {"op": "test", "result": test}
            records a test's result, merged with what was recorded for the
            same name: a later outcome and duration replace the earlier,
            the first place is kept, and messages are joined
        {"op": "appendToMessage", "test": string, "line": string}
            appends a line to a test's message

        diagnostic: {"path": string, "line": int, "column": int,
                     "severity": "error" | "warning" | "note",
                     "message": string, "notes": [note]}
        note: {"path": string, "line": int, "column": int, "message":
               string}
        test: {"name": string, "displayName": string, "path": string,
               "line": int, "column": int, "outcome": "passed" | "failed" |
               "skipped", "message": string, "duration": seconds}

    Only severity, message, name and outcome are required.
*/
typedef struct aember_output_parser {
    /// Stable across versions ("cargo", "swift-testing")
    const char *id;
    /// @brief Makes a parser for one run.
    /// @param call Input: {}
    /// @return The parser's state, or NULL when it can't be made
    void *(*create)(aember_call_t *call);
    /// @brief Reads a line, if it is this parser's tool's.
    /// @details
    /// Input: the line's text, not JSON. Reply: {"taken": boolean,
    /// "readingBlock": boolean, "records": [operation]}. readingBlock says
    /// the lines that follow continue a block (a test's failure details),
    /// so the parser sees them first.
    aember_status_t (*read)(aember_call_t *call, void *parser);
    /// @brief Ends the output: completes anything being read.
    /// @details
    /// Input: {}. Reply: {"records": [operation]}.
    aember_status_t (*finish)(aember_call_t *call, void *parser);
    /// @brief Frees the parser.
    void (*destroy)(void *parser);
} aember_output_parser_t;

/// @brief Reads the reports of one format a command writes.
typedef struct aember_report_reader {
    /// The format it reads ("xcresult"), as commands name it
    const char *id;
    /// @brief Reads a report.
    /// @details
    /// Input: {"path": string}. Reply: {"diagnostics": [diagnostic] or
    /// null, "tests": [test] or null}, each null when the report has none
    /// to give, or null when it can't be read. Diagnostics from a report
    /// replace the console's only when the console gave none; tests
    /// replace the console's.
    aember_call_fn read;
} aember_report_reader_t;

// MARK: - Package Managers

/// @brief How the Add Package sheet asks for a package.
typedef enum aember_add_style {
    /// A name, a requirement string (^1.2, ~0.4) and a kind (Cargo, npm)
    AEMBER_ADD_REQUIREMENT = 0,
    /// A source, a version rule and the products to add to the root's
    /// targets (SwiftPM)
    AEMBER_ADD_SWIFT_PACKAGE = 1
} aember_add_style_t;

/**
    @brief One package manager, and its view of one manifest.
    @details
    A project can have several manifests (a Swift package with a
    package.json for its website); the loader asks every package manager
    for its manifest in the project's root, and reads each graph found
    without the network. A change is a command the loader runs as it runs
    a build, never run by the package manager's function itself.

    Every function after manifest gets "manifest": the manifest's path.
    Names, versions and requirements that would read as options (empty,
    starting with "-", or spanning lines) are refused with
    "invalidArgument".

    Shapes:

        rule: {"type": "upToNextMajor" | "upToNextMinor" | "exact" |
               "range" | "branch" | "revision" | "path" | "requirement",
               "value": string, "upper": string}
            value is the version, branch, revision, path or requirement as
            written; upper is a range's end, not included
        kind: "normal" | "dev" | "build" | "optional"
        dependency: {"name": string, "rule": rule or null, "kind": kind,
                     "location": string, "resolvedID": string}
        package: {"id": string, "name": string, "version": string,
                  "revision": string, "branch": string,
                  "source": {"type": "registry" | "git" | "path" |
                             "unknown", "value": string},
                  "checkout": string, "dependencies": [id]}
            id is unique in its graph (SwiftPM's identity, Cargo's
            "name version", an npm package's lockfile path); a registry's
            value is its URL when known
        member: {"name": string, "path": string, "manifest": string,
                 "dependencies": [dependency], "packageID": string,
                 "hasName": boolean}
            path is the member's folder relative to the root
        graph: {"rootName": string, "dependencies": [dependency],
                "packages": [package], "isResolved": boolean,
                "hasEdges": boolean, "isWorkspaceOnly": boolean,
                "targets": [string], "members": [member]}
        change: {"type": "add", "spec": {"name": string, "rule": rule or
                 null, "products": [{"product": string, "target":
                 string}]}, "kind": kind}
              | {"type": "remove", "name": string, "kind": kind}
              | {"type": "update", "names": [string]}   ([] updates all)
              | {"type": "changeRule", "name": string, "kind": kind,
                 "rule": rule}
              | {"type": "resolve"}
        command: {"manifestText": string or null, "steps": [{"executable":
                  string, "arguments": [string]}]}
            manifestText is the manifest after the loader's own edit,
            written before the steps run; null when the tool makes the
            whole change

    Errors: "toolMissing" (tool), "toolFailed" (command, message),
    "timedOut" (command), "unreadable" (message), "unsupported" (message),
    "notWrittenLiterally" (name), "invalidArgument" (value), "cannotMake"
    (change, tool), and for searches "offline", "status" (status),
    "needsLogin".
*/
typedef struct aember_package_backend {
    /// "swiftpm", "cargo", "npm"
    const char *id;
    /// The name of its folder when a project has several ("Swift",
    /// "Cargo", "npm")
    aember_text_t display_name;
    /// The command line tool it runs ("swift", "cargo")
    const char *tool_name;
    /// What to install to get the tool
    aember_text_t install_hint;
    /// The names of the manifests and lockfiles it reads, so a change to
    /// one reads the graph again; NULL-ended
    const char *const *package_file_names;
    /// The kinds of dependency the Add Package sheet offers (kind
    /// strings); NULL offers "normal" only
    const char *const *dependency_kinds;
    /// Whether a bare version (1.2.3) as a requirement means exactly it,
    /// as npm's does, rather than ^, as Cargo's does
    bool bare_version_is_exact;
    /// How the Add Package sheet asks for a package
    aember_add_style_t add_style;
    /// @brief The manifest it handles in a folder.
    /// @details
    /// Input: {"folder": string}. Reply: the manifest's path, or null.
    aember_call_fn manifest;
    /// @brief The files it reads the resolved graph from, whether they
    /// exist or not (Package.resolved, Cargo.lock).
    /// @details
    /// Input: {"manifest"}. Reply: [string].
    aember_call_fn lockfiles;
    /// @brief Finds its tool; optional, NULL finds tool_name on the
    /// host's PATH and in the folders package managers install into.
    /// @details
    /// Input: {"manifest"}. Reply: the tool's path, or null when missing.
    aember_call_fn find_tool;
    /// @brief Reads the direct dependencies and the resolved graph,
    /// without the network or a resolve.
    /// @details
    /// Input: {"manifest"}. Reply: graph.
    aember_call_fn read_graph;
    /// @brief The line declaring a dependency in the manifest, for Show
    /// in Manifest; optional.
    /// @details
    /// Input: {"manifest", "dependency": dependency, "manifestText":
    /// string}. Reply: the 1-based line, or null when it isn't written
    /// literally.
    aember_call_fn declaration_line;
    /// @brief The command that makes a change.
    /// @details
    /// With a workspace member, adding, removing and changing a rule act
    /// on the member's manifest; updating and resolving act on the whole
    /// workspace.
    /// Input: {"manifest", "change": change, "graph": graph, the one last
    /// read, "manifestText": string, the text of the manifest changed (the
    /// member's, with a member), "member": member or null}. Reply: command.
    aember_call_fn command;
    /// @brief Asks which packages have newer versions and known
    /// vulnerabilities; reaches the network, and never runs on its own.
    /// Optional.
    /// @details
    /// Input: {"manifest", "graph": graph}. Reply: {"updates":
    /// [{"packageID": string, "current": string, "compatible": string,
    /// "latest": string}], "advisories": [{"packageID": string, "version":
    /// string, "identifier": string, "title": string, "severity": string,
    /// "url": string}], "problems": [string]}. compatible is the newest
    /// version the rule allows, latest the newest there is, each only when
    /// newer than current; problems are what couldn't be checked, as lines
    /// for the user.
    aember_call_fn check;
    /// @brief Where the Add Package sheet may take a package from, for a
    /// manifest's folder; optional, NULL gives search alone when search is
    /// set, else none.
    /// @details
    /// Input: {"folder": string}. Reply: [{"source": "search" | "url" |
    /// "folder" | "registry", "searchable": boolean}], in the popup's
    /// order; searchable says search finds packages from it, rather than
    /// the user typing one.
    aember_call_fn add_sources;
    /// @brief Searches for packages; optional, NULL when packages are
    /// typed by name.
    /// @details
    /// Input: {"source": string, "folder": string, "query": string}.
    /// Reply: {"results": [{"name": string, "location": string, "summary":
    /// string, "latestVersion": string}], "listDate": string or null,
    /// "listNotice": string or null}. location is what the package manager
    /// is given to add it. listDate (ISO 8601) is when a list the source
    /// downloads was fetched, and listNotice why an older copy is in use.
    aember_call_fn search;
    /// @brief More about a search result, once it is selected; optional.
    /// @details
    /// Input: {"source": string, "folder": string, "result": result}.
    /// Reply: {"summary": string, "versions": [string], newest first,
    /// "products": [string]}.
    aember_call_fn search_details;
    /// @brief The name a dependency at a location is known by, to find it
    /// in the graph once added; optional, NULL takes the last path
    /// component, lowercased, without .git.
    /// @details
    /// Input: {"location": string}. Reply: string.
    aember_call_fn identity;
} aember_package_backend_t;

// MARK: - The Pack

/// @brief A pack: its ABI, manifest and contributions.
/// @details
/// Static data the pack returns from its entry point; the loader never
/// writes it. Contribution lists are arrays of pointers ended by NULL, and
/// may be NULL. A pack returns the same descriptor every time.
typedef struct aember_pack {
    /// AEMBER_PACK_ABI_MAJOR, as the pack was built. Frozen: first.
    uint32_t abi_major;
    /// AEMBER_PACK_ABI_MINOR, as the pack was built. Frozen: second.
    uint32_t abi_minor;
    /// Lowercase and stable across versions ("swift", "c-family")
    const char *id;
    /// The name shown in Settings
    aember_text_t name;
    /// The pack's version, "major.minor.patch"
    const char *version;
    /// One line about it
    aember_text_t summary;
    /// Who made it
    const char *author;
    /// Where to read about it; NULL for nowhere
    const char *homepage;
    /// @brief Called when the pack is enabled, before its functions;
    /// optional.
    /// @details
    /// Input: {}. Reply: null. A pack that fails isn't enabled.
    aember_call_fn activate;
    /// @brief Called when the pack is disabled; optional. Its code may
    /// stay loaded.
    void (*deactivate)(void);
    const aember_language_t *const *languages;
    const aember_language_server_t *const *language_servers;
    const aember_build_system_t *const *build_systems;
    const aember_package_backend_t *const *package_backends;
    const aember_output_parser_t *const *output_parsers;
    const aember_report_reader_t *const *report_readers;
    /// The programs its contributions run (0.2)
    const aember_tool_t *const *tools;
} aember_pack_t;

/// @brief The entry point every pack exports.
/// @details
/// Returns the descriptor, and does nothing else: a loader that only
/// reads data may give a host whose functions all fail.
/// @param host The host's services, valid while the pack is loaded
/// @return The descriptor
typedef const aember_pack_t *(*aember_pack_entry_fn)(const aember_host_t *host);

// MARK: - The Host

/// @brief Where a setting is kept.
typedef enum aember_scope {
    /// Reading: the narrowest scope that has it, project, then host, then
    /// user. Not for writing.
    AEMBER_SCOPE_ANY = 0,
    /// The project's .aember/packs.json, shared with its team
    AEMBER_SCOPE_PROJECT = 1,
    /// The host's, for what differs by machine (a tool's path)
    AEMBER_SCOPE_HOST = 2,
    /// The user's preferences, kept by the editor
    AEMBER_SCOPE_USER = 3
} aember_scope_t;

/// @brief A log line's level.
typedef enum aember_log_level {
    AEMBER_LOG_DEBUG = 0,
    AEMBER_LOG_INFO = 1,
    AEMBER_LOG_WARNING = 2,
    AEMBER_LOG_ERROR = 3
} aember_log_level_t;

/// @brief What kind of item a path names.
typedef enum aember_file_kind {
    AEMBER_FILE_REGULAR = 0,
    AEMBER_FILE_DIRECTORY = 1,
    AEMBER_FILE_SYMBOLIC_LINK = 2,
    AEMBER_FILE_OTHER = 3
} aember_file_kind_t;

/// @brief What a stat of a path tells. Frozen.
typedef struct aember_file_info {
    /// The item's kind; a symbolic link is AEMBER_FILE_SYMBOLIC_LINK
    aember_file_kind_t kind;
    /// What a link points to, or the item's own kind
    aember_file_kind_t resolved_kind;
    /// Whether a link's target is missing
    bool dangling;
    /// Whether anyone may execute it
    bool executable;
    /// Size in bytes
    uint64_t size;
    /// When its contents last changed, in milliseconds since 1970 UTC
    int64_t modified_ms;
} aember_file_info_t;

/// @brief How a write goes; flags.
typedef enum aember_write_flags {
    /// Replace the file in one step, so a reader never sees half of it
    AEMBER_WRITE_ATOMIC = 1 << 0,
    /// Make the missing folders above it
    AEMBER_WRITE_CREATE_FOLDERS = 1 << 1,
    /// Fail with AEMBER_EXISTS when something is already there
    AEMBER_WRITE_EXCLUSIVE = 1 << 2
} aember_write_flags_t;

/// @brief Where a process's standard error goes.
typedef enum aember_error_output {
    /// Delivered apart
    AEMBER_ERROR_SEPARATE = 0,
    /// Into standard output, as a terminal shows them
    AEMBER_ERROR_MERGED = 1,
    /// Nowhere
    AEMBER_ERROR_DISCARDED = 2
} aember_error_output_t;

/// @brief How to start a process. Frozen.
typedef struct aember_launch {
    /// The program: a path, or a name found on the host's PATH
    const char *executable;
    /// Its arguments, without the program's name; NULL-ended, or NULL
    const char *const *arguments;
    /// Its working folder; NULL for the project's root
    const char *directory;
    /// Variables set over the host's environment, "NAME=value";
    /// NULL-ended, or NULL
    const char *const *environment;
    /// Folders put first on its PATH, in order; NULL-ended, or NULL
    const char *const *path_prefix;
    /// Whether its standard input is a pipe written with
    /// process_write(); otherwise it reads end of file
    bool input_pipe;
    /// Its standard error
    aember_error_output_t error_output;
} aember_launch_t;

/// @brief What a run of a process printed and how it ended.
typedef struct aember_run_result {
    /// Its exit status, or 128 + the number of the signal that ended it
    int status;
    /// Whether it was stopped at its time limit; status is then
    /// meaningless
    bool timed_out;
    /// Its standard output, the host's allocation
    char *output;
    size_t output_length;
    /// Its standard error, when separate, the host's allocation
    char *error_output;
    size_t error_output_length;
} aember_run_result_t;

/// @brief A process the host started; opaque.
typedef struct aember_process aember_process_t;

/// @brief What a process reports.
typedef enum aember_process_event_kind {
    /// Bytes it wrote to standard output (or both, merged)
    AEMBER_PROCESS_OUTPUT = 0,
    /// Bytes it wrote to standard error, when separate
    AEMBER_PROCESS_ERROR_OUTPUT = 1,
    /// It ended, after all its output
    AEMBER_PROCESS_EXITED = 2
} aember_process_event_kind_t;

/// @brief One event of a process.
typedef struct aember_process_event {
    aember_process_event_kind_t kind;
    /// The bytes, for output; the host's allocation, valid until the next
    /// event or the process's release
    const char *data;
    size_t length;
    /// The exit status, for AEMBER_PROCESS_EXITED: as run's
    int status;
} aember_process_event_t;

/// @brief How to stop a process.
typedef enum aember_stop {
    /// Ask it to stop (SIGTERM, or the host's equivalent)
    AEMBER_STOP_TERMINATE = 0,
    /// Stop it now (SIGKILL)
    AEMBER_STOP_KILL = 1,
    /// Interrupt it, as Control-C does
    AEMBER_STOP_INTERRUPT = 2
} aember_stop_t;

/// @brief An HTTP response.
typedef struct aember_http_response {
    /// The HTTP status
    int status;
    /// The body, the host's allocation
    char *body;
    size_t body_length;
} aember_http_response_t;

/**
    @brief The host's services.
    @details
    Every function takes the call it is made for, and acts for its
    project: a relative path is relative to the project's root, and a
    process runs on the project's host. Functions that return data return
    AEMBER_OK and set their out parameters, or another status and leave
    them NULL. A pack checks abi_minor before calling a function a later
    minor version added.
*/
struct aember_host {
    /// The ABI the host was built with
    uint32_t abi_major;
    uint32_t abi_minor;
    /// The editor's version
    const char *app_version;
    /// The platform the pack runs on: "macos-arm64", "macos-x86_64",
    /// "linux-x86_64", "linux-arm64"
    const char *platform;

    /// @brief Gives back memory the host allocated.
    /// @param pointer What a host function returned; NULL does nothing
    void (*release)(void *pointer);

    /// @brief Answers a call with its result or its error.
    /// @details
    /// The last reply of a call wins.
    /// @param call The call
    /// @param json The reply, JSON
    /// @param length Its length in bytes
    void (*reply)(aember_call_t *call, const char *json, size_t length);

    /// @brief Writes a line to the log, under the pack's name.
    /// @param call The call, or NULL outside one
    /// @param level The line's level
    /// @param message The line
    void (*log)(aember_call_t *call, aember_log_level_t level, const char *message);

    /// @brief Reports a progress line, shown while the call runs.
    /// @param call The call
    /// @param line The line, without its newline
    void (*output)(aember_call_t *call, const char *line);

    /// @brief Whether the call was canceled; a pack checks between steps
    /// and returns AEMBER_CANCELED.
    /// @param call The call
    /// @return true once canceled
    bool (*canceled)(aember_call_t *call);

    /// @brief Reads a setting of the pack's.
    /// @param call The call
    /// @param scope Where to read it, or AEMBER_SCOPE_ANY for the
    /// narrowest scope that has it
    /// @param key The setting
    /// @param json Set to its value, JSON
    /// @return AEMBER_OK, or AEMBER_NOT_FOUND when unset
    aember_status_t (*setting)(aember_call_t *call, aember_scope_t scope, const char *key, char **json);

    /// @brief Changes a setting of the pack's.
    /// @param call The call
    /// @param scope Where to keep it: project, host or user
    /// @param key The setting
    /// @param json Its value, JSON, or NULL to remove it
    /// @return AEMBER_OK, or AEMBER_DENIED for a scope the host can't
    /// write
    aember_status_t (*set_setting)(aember_call_t *call, aember_scope_t scope, const char *key, const char *json);

    /// @brief Stats a path, without following a final symbolic link.
    /// @param call The call
    /// @param path The item
    /// @param info Set to what it is
    /// @return AEMBER_OK, AEMBER_NOT_FOUND, or AEMBER_FAILED
    aember_status_t (*stat)(aember_call_t *call, const char *path, aember_file_info_t *info);

    /// @brief Reads a file.
    /// @param call The call
    /// @param path The file
    /// @param data Set to its bytes, NUL-terminated past length
    /// @param length Set to its length
    /// @return AEMBER_OK, AEMBER_NOT_FOUND, or AEMBER_FAILED
    aember_status_t (*read)(aember_call_t *call, const char *path, char **data, size_t *length);

    /// @brief Lists a folder.
    /// @param call The call
    /// @param path The folder
    /// @param json Set to [{"name": string, "kind": "file" | "directory" |
    /// "symbolicLink" | "other", "resolvedKind": the same, "size": int,
    /// "modified": milliseconds, "executable": boolean}], in no order
    /// @return AEMBER_OK, AEMBER_NOT_FOUND, or AEMBER_FAILED
    aember_status_t (*list)(aember_call_t *call, const char *path, char **json);

    /// @brief Writes a file.
    /// @param call The call
    /// @param path The file
    /// @param data Its bytes
    /// @param length Their length
    /// @param flags aember_write_flags_t
    /// @return AEMBER_OK, AEMBER_EXISTS, AEMBER_NOT_FOUND (its folder),
    /// AEMBER_DENIED, or AEMBER_FAILED
    aember_status_t (*write)(aember_call_t *call, const char *path, const char *data, size_t length, uint32_t flags);

    /// @brief Makes a folder, and the missing folders above it; one that
    /// exists is fine.
    /// @param call The call
    /// @param path The folder
    /// @return AEMBER_OK, AEMBER_EXISTS (a file is there), or AEMBER_FAILED
    aember_status_t (*make_directory)(aember_call_t *call, const char *path);

    /// @brief Deletes an item, a folder with everything in it.
    /// @param call The call
    /// @param path The item
    /// @return AEMBER_OK, AEMBER_NOT_FOUND, or AEMBER_FAILED
    aember_status_t (*remove)(aember_call_t *call, const char *path);

    /// @brief Resolves symbolic links and relative parts of a path.
    /// @param call The call
    /// @param path The path
    /// @param real Set to the real path
    /// @return AEMBER_OK, AEMBER_NOT_FOUND, or AEMBER_FAILED
    aember_status_t (*real_path)(aember_call_t *call, const char *path, char **real);

    /// @brief The host's environment, which a process gets beneath its
    /// launch's; HOME is the home of the user the host runs as.
    /// @param call The call
    /// @param json Set to {name: value}
    /// @return AEMBER_OK
    aember_status_t (*environment)(aember_call_t *call, char **json);

    /// @brief Finds a program on the host's PATH, then in more folders.
    /// @param call The call
    /// @param name The program's name
    /// @param also More folders, NULL-ended, or NULL: "~" is the host
    /// user's home, and a component of "*" every folder there, in
    /// descending version order ("~/.nvm/versions/node/*/bin")
    /// @param path Set to its path
    /// @return AEMBER_OK, or AEMBER_NOT_FOUND
    aember_status_t (*find_executable)(aember_call_t *call, const char *name, const char *const *also, char **path);

    /// @brief Runs a process to its end, collecting what it printed.
    /// @param call The call; canceling it stops the process
    /// @param launch What to start; its input reads end of file
    /// @param timeout_ms Milliseconds before it is killed; 0 waits for
    /// ever
    /// @param result Set to how it ended and what it printed; release its
    /// output and error output
    /// @return AEMBER_OK (whatever its status), AEMBER_TIMED_OUT (result
    /// set, timed_out true), AEMBER_NOT_FOUND (no such program),
    /// AEMBER_CANCELED, or AEMBER_FAILED
    aember_status_t (*run)(aember_call_t *call, const aember_launch_t *launch, uint32_t timeout_ms, aember_run_result_t *result);

    /// @brief Starts a process whose events are read as they come.
    /// @param call The call; the process must be released before it ends
    /// @param launch What to start
    /// @param process Set to the process
    /// @return AEMBER_OK, AEMBER_NOT_FOUND, or AEMBER_FAILED
    aember_status_t (*spawn)(aember_call_t *call, const aember_launch_t *launch, aember_process_t **process);

    /// @brief Waits for a process's next event.
    /// @details
    /// After AEMBER_PROCESS_EXITED, every call gives it again.
    /// @param process The process
    /// @param event Set to the event
    /// @return AEMBER_OK, or AEMBER_CANCELED when its call was canceled
    aember_status_t (*process_next)(aember_process_t *process, aember_process_event_t *event);

    /// @brief Queues bytes for a process's standard input, when it is a
    /// pipe; does nothing once it was closed or the process ended.
    /// @param process The process
    /// @param data The bytes
    /// @param length Their length
    void (*process_write)(aember_process_t *process, const char *data, size_t length);

    /// @brief Closes a process's standard input after what was queued.
    /// @param process The process
    void (*process_close_input)(aember_process_t *process);

    /// @brief Stops a process and what it started.
    /// @param process The process
    /// @param how How
    void (*process_stop)(aember_process_t *process, aember_stop_t how);

    /// @brief Releases a process, killing it if it is still running.
    /// @param process The process
    void (*process_release)(aember_process_t *process);

    /// @brief Fetches a URL, for package checks and searches.
    /// @param call The call
    /// @param url The URL, http or https
    /// @param accept The Accept header; NULL for application/json
    /// @param response Set to the response, whatever its status
    /// @return AEMBER_OK, AEMBER_FAILED (no connection), AEMBER_TIMED_OUT,
    /// or AEMBER_CANCELED
    aember_status_t (*http_get)(aember_call_t *call, const char *url, const char *accept, aember_http_response_t *response);

    /// @brief A syntax node's type in its grammar ("call_expression"), or
    /// an anonymous node's text ("init", "[").
    /// @param call The call the node came with
    /// @param node The node
    /// @return The type, valid during the call
    const char *(*node_type)(aember_call_t *call, aember_node_t node);

    /// @brief Where a syntax node is in the file's text.
    /// @param call The call the node came with
    /// @param node The node
    /// @param start Set to its first byte's offset
    /// @param end Set to the offset just past it
    void (*node_range)(aember_call_t *call, aember_node_t node, uint32_t *start, uint32_t *end);

    /// @brief How many children a syntax node has, named and anonymous.
    /// @param call The call the node came with
    /// @param node The node
    /// @return The count
    uint32_t (*node_child_count)(aember_call_t *call, aember_node_t node);

    /// @brief A syntax node's child.
    /// @param call The call the node came with
    /// @param node The node
    /// @param index The child's index, below the count
    /// @return The child
    aember_node_t (*node_child)(aember_call_t *call, aember_node_t node, uint32_t index);

    /// @brief The field a syntax node's child is in ("name").
    /// @param call The call the node came with
    /// @param node The node
    /// @param index The child's index
    /// @return The field, valid during the call, or NULL
    const char *(*node_field_name)(aember_call_t *call, aember_node_t node, uint32_t index);
};

// MARK: - Versions

/// @brief Whether a loader takes a pack built for an ABI version.
/// @param pack_major The pack's major version
/// @param pack_minor The pack's minor version
/// @param host_major The loader's major version
/// @param host_minor The loader's minor version
/// @return true when the majors are equal and the pack's minor is no newer
/// (equal, while the major is 0)
static inline bool aember_pack_abi_compatible(uint32_t pack_major, uint32_t pack_minor, uint32_t host_major, uint32_t host_minor) {
    if (pack_major != host_major) {
        return false;
    }
    if (host_major == 0) {
        return pack_minor == host_minor;
    }
    return pack_minor <= host_minor;
}

#ifdef __cplusplus
}
#endif

#endif
