# The C SDK for Language Packs

The C interface between [Aember](https://aember.app)'s language packs and
the programs that load them, and its specification. It replaces the
Swift SDK in the folder above: packs move to it one at a time, and when
all have moved, this becomes the SDK.

A pack is a shared library that exports one function. Two kinds of
program load it:

- **The editor** reads the pack's data (its languages, their grammars and
  queries) to parse files as they are typed. It calls none of the pack's
  functions.
- **The pack host** runs next to the project's files, on the Mac for a
  local project and on the remote machine for a remote one, and runs the
  pack's functions: detecting build systems, making build and package
  commands, reading package graphs, parsing build output, finding and
  preparing language servers.

So a pack is built for every platform a pack host runs on: macOS (arm64
and x86_64, one universal library) and Linux (x86_64 and arm64).

- [Quick start](#quick-start)
- [This folder](#this-folder)
- [Versions](#versions)
- [The descriptor](#the-descriptor)
- [Functions](#functions)
- [The host](#the-host)
- [Settings](#settings)
- [Languages](#languages)
- [Language servers](#language-servers)
- [Code graph](#code-graph)
- [Build systems](#build-systems)
- [Build output and reports](#build-output-and-reports)
- [Package managers](#package-managers)
- [Text](#text)
- [Building for every platform](#building-for-every-platform)
- [Testing](#testing)

## Quick start

Copy `Template/`, rename `example` in `example_pack.c` and the Makefile to
your pack's identifier, and build:

```sh
make                 # for this machine
make all-platforms   # macos-universal.dylib, linux-x86_64.so, linux-arm64.so
```

The template gives one language and a language server. `tests/test_pack.c`
has one of everything; `include/aember_pack.h` says what each function
takes and replies.

## This folder

| Path | What it is |
|---|---|
| `include/aember_pack.h` | The interface: the descriptor, the contributions, the host table, every call's JSON |
| `include/aember_json.h`, `src/aember_json.c` | The JSON helper packs compile in |
| `include/aember_util.h`, `src/aember_util.c` | Helpers most packs need: growing buffers and string lists, paths in the project, reading files, the project's build environment, finding a tool, streaming a process's lines to the host, writing a compilation database |
| `pack.mk` | The shared Makefile the packs in `../Packs/` include: set a few variables and get `make`, `make check`, `make pack` and `make data` |
| `include/aember_loader.h`, `src/aember_loader.c` | For loaders that only read packs' data: a host whose functions all fail |
| `Template/` | A pack to start from, with a Makefile for every platform |
| `Scripts/make-pack-file.swift` | Makes a pack file from a pack's libraries, signed if given a key |
| `Scripts/pack-c-data.py` | Turns a pack's queries and string catalog into a C header |
| `tests/` | A test pack with one of everything, a test host that loads it and makes every call, the data-only host's tests, and the JSON helper's tests |
| `Makefile` | `make check` and `make sanitize` |

## Versions

`AEMBER_PACK_ABI_MAJOR` and `AEMBER_PACK_ABI_MINOR` are the ABI the header
describes, and a pack's descriptor records the version it was built with.
A loader takes a pack of its own major version and a minor version no
newer than its own. While the major version is 0, the minor versions must
be equal: 0.x may break between minor versions
(`aember_pack_abi_compatible()`).

From 1.0 a minor version only adds:

- functions at the end of the host table, which a pack calls only when the
  host's `abi_minor` has them;
- fields at the end of the structures a pack fills in, which a loader reads
  only from packs built for the minor version that added them;
- keys in JSON, which both sides ignore when they don't know them.

Structures marked *frozen* in the header never change. Contributions are
listed as arrays of pointers, never of structures, so a structure that grows
doesn't move the next one.

## The descriptor

A pack exports `aember_pack_entry()`, which returns its descriptor and does
nothing else:

```c
static const aember_pack_t pack = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR,
    .id = "zig",
    .name = {"Zig", NULL},
    .version = "1.0.0",
    .summary = {"Zig files and zls", NULL},
    .author = "You",
    .languages = languages,
    .language_servers = language_servers,
};

AEMBER_PACK_EXPORT const aember_pack_t *aember_pack_entry(const aember_host_t *host) {
    return &pack;
}
```

Everything that describes is static data in it: languages with their
extensions, comments, grammars, queries and code graph rules; language
servers' commands; package managers' file names and kinds. Lists are
NULL-ended. The descriptor is the same every time, and a pack keeps no
state but what its output parsers hold.

`activate` is called when the pack is enabled, before any of its other
functions, and `deactivate` when it is disabled; both are optional.

## Functions

Everything that does something is a function in a contribution, of one
form:

```c
aember_status_t detect(aember_call_t *call);
```

`call->input` is JSON (or, for an output parser's lines and a call shape's
file, plain text), `call->project_root` the project's root, and
`call->host` the host's services. The function answers through the host:

```c
aember_json_writer_t writer;
aember_json_writer_init(&writer);
aember_json_begin_object(&writer);
aember_json_field_string(&writer, "id", "zig");
aember_json_end_object(&writer);
return aember_json_reply(call, &writer, AEMBER_OK);
```

and returns `AEMBER_OK`, or another status with an error replied:

```c
return aember_reply_error(call, AEMBER_FAILED, "unsupported", "Zig has no test command here.");
```

An error is `{"error": "<code>", "message": "<for the user>", ...}`; the
codes each function gives are listed with it in the header.

The JSON shapes are the ones the server's protocol carries, so a result
passes from the pack to the editor unchanged. Their rules:

- Inputs are objects. An absent key and a null one mean the same. Each side
  ignores keys it doesn't know.
- Paths are absolute, in the host's form.
- Lines and columns are 1-based integers; offsets are 0-based bytes of
  UTF-8.
- A function that has nothing to answer replies `null`.

The JSON helper (`aember_json.h`) parses an input into a tree and builds a
reply. Its accessors take NULL and values of the wrong type, so a lookup
chain needs one check at its end:

```c
aember_json_t *input = aember_json_parse_input(call);
const char *target = aember_json_get_string(aember_json_get(aember_json_get(input, "system"), "state"), "target");
```

A loader may call a pack's functions on any thread, and several at once.

## The host

`aember_host_t` is the pack host's services, acting for the call's
project:

| Functions | For |
|---|---|
| `reply`, `log`, `output`, `canceled` | Answering, logging, progress lines, and noticing a canceled call |
| `setting`, `set_setting` | The pack's settings (see [Settings](#settings)) |
| `stat`, `read`, `list`, `write`, `make_directory`, `remove`, `real_path` | The project's files |
| `environment`, `find_executable`, `run`, `spawn`, `process_*` | Processes on the project's host |
| `http_get` | Package registries, for checks and searches |
| `node_*` | Syntax nodes, for call shapes |

They block until done: the pack host runs where the files are. A relative
path is relative to the project's root. What a function returns through a
pointer to a pointer is the host's, given back with `release()`; what the
pack passes in stays the pack's.

Nothing in the table assumes POSIX. Paths are UTF-8 strings, processes are
opaque handles stopped by `aember_stop_t` rather than signal numbers, and
an environment is a list of `NAME=value` strings, so the same ABI serves a
Windows host.

A pack never touches the disk or starts a process itself: everything goes
through the host, so it works the same wherever the project is, and tests
can give it a host of their own.

## Settings

A pack's settings have three scopes:

| Scope | Kept in | For |
|---|---|---|
| Project | the project's `.aember/packs.json`, under the pack's id | What the project's team shares |
| Host | the server's settings on that machine | What differs by machine: a tool's path, a toolchain's location |
| User | the editor's preferences, sent to the server | Everything else |

`setting(call, AEMBER_SCOPE_ANY, key, &json)` reads the narrowest scope that
has the key: project, then host, then user. A value is any JSON.
`set_setting` writes one scope; NULL removes the key.

## Languages

An `aember_language_t` says which files are the language's (extensions,
whole names, name prefixes, shebang interpreters, all matched ignoring
case), what language servers call it, its comments, and optionally its
tree-sitter grammar, queries and code graph rules.

The grammar is its `tree_sitter_<name>()` function, compiled into the pack
from the grammar's `parser.c` and `scanner.c`, with `grammar_abi` its
tree-sitter ABI version. The queries (`highlights`, `injections`,
`locals`, `folds`) are their source as strings. A language without a
grammar, or without highlights, is highlighted with the editor's own
definitions for it, where it has them. `inherits_queries_from` names a
language whose queries come first, for grammars whose queries only add to
another's.

## Language servers

An `aember_language_server_t` names the command, its arguments and the LSP
languages it serves. Where several servers serve a language, the first
found by priority runs; languages with the same `server_key` share one
server per project. `search_directories` are looked in after the usual
folders, with `~` as the host user's home and a `*` component standing for
every folder there, newest version first.

Four optional functions run on the project's host: `locate` finds the
executable itself, `accepts` checks one found (a version check),
`project_arguments` gives the arguments for a project, and `prepare` runs
before the server starts. `tool` names the tool that provides the
executable, when a pack declares one.

## Tools

An `aember_tool_t` describes a program the pack's contributions run, so the
host can find it, or install it, and report on it. Its `kind` says what the
host may do:

- `AEMBER_TOOL_PROJECT`: the project's own (ESLint with the project's
  plugins, a pinned Ruff). Looked for only in the project's folders
  (`project_paths`: `node_modules/.bin`, `.venv/bin`), never installed.
- `AEMBER_TOOL_TOOLCHAIN`: comes with a toolchain (`clangd`,
  `rust-analyzer`, `sourcekit-lsp`). Found on the `PATH` and in
  `search_directories`; when missing, the user gets `guidance`.
- `AEMBER_TOOL_MANAGED`: installed by the host when it isn't found, into a
  folder for the user (`~/.aember-server/tools/<id>/<version>/`), from its
  `source`: a release download per platform checked by SHA-256, an npm
  package run on the host's managed Node, or a pip package in a virtual
  environment of its own.

The host looks in the project's folders, then at a path the user set (the
host setting named `path_setting`), then on the `PATH` and in
`search_directories`, and last at the managed copy. `guidance` lists the
commands that install the tool with each package manager (`brew`, `apt`,
`dnf`, `pacman`, `rustup`, `npm`, `pip`), and the host shows those its
machine has.

```c
static const aember_tool_guidance_t ra_rustup = {"rustup", "rustup component add rust-analyzer"};
static const aember_tool_t rust_analyzer = {
    .id = "rust-analyzer",
    .display_name = {"rust-analyzer", NULL},
    .kind = AEMBER_TOOL_TOOLCHAIN,
    .executable = "rust-analyzer",
    .search_directories = (const char *const[]){"~/.cargo/bin", NULL},
    .guidance = (const aember_tool_guidance_t *const[]){&ra_rustup, NULL},
};
```

## Code graph

An `aember_code_graph_t` says how the code graph reads the language's
trees: which node types are declarations and of what kind
(`aember_symbol_kind_t`), which keyword decides a declaration's kind, which
field or child names it, which nodes are imports and anonymous functions,
which declarators name their declaration, and which modifiers keep a
declaration to its file.

A language whose argument labels choose the function called (Swift) gives
`call_node_types`, `call_shape` and `accepts`. `call_shape` reads a call
node through the host's `node_*` functions, with the file's text as its
input; `accepts` says whether a call of a shape could call a declaration.

## Build systems

An `aember_build_system_t` detects itself in a project's root (`detect`),
lowest `priority` first, and replies with the system as JSON: its `id`,
`displayName`, `buildFiles`, and a `state` of its own that is passed back to
its other functions. `command` gives the command for build or test, and
`compilation_database` writes what the language servers need. The header
has every shape.

## Build output and reports

An `aember_output_parser_t` reads one tool's console output a line at a
time, with a state of its own per run (`create`, `read`, `finish`,
`destroy`). It replies with operations on the run's records: add a
diagnostic, add a note to the last, give the last a place, record a test,
append to a test's message. A parser takes only lines it is sure are its
tool's; the loader reads compiler lines (`path:line:column: error: ...`)
itself.

An `aember_report_reader_t` reads a report a command wrote, in its format
(`junit` the loader reads itself).

## Package managers

An `aember_package_backend_t` finds its manifest in a folder, reads the
dependency graph without the network, makes the command for a change (add,
remove, update, change a rule, resolve), checks for updates and advisories,
and searches for packages to add. A change's command is run by the loader
as a build is, never by the pack. The header has the graph's and the
changes' shapes.

## Text

Text shown to the user is an `aember_text_t`: English, and translations by
language code (`{"de", "Beispiel"}`), NULL-ended. The loader picks the one
for the user's languages, falling back from a region (`pt-BR`) to its
language (`pt`), and to English last.

## Building for every platform

The template's Makefile builds the macOS library universal with the Mac's
compiler, and the Linux ones with `zig cc` against glibc 2.17, so they load
on any distribution from 2014 on. Everything a pack needs from outside it
comes from the host, so a pack links nothing but the C library.

A pack with a grammar, queries, a string catalog or tests can include
`pack.mk` instead, as the packs in `../Packs/*/C/` do. Its Makefile sets
`NAME`, `VERSION`, `DISPLAY_NAME`, `SUMMARY`, `LANGUAGES`,
`PACK_SOURCES`, `GRAMMAR_SOURCES` (with `GRAMMAR_FLAGS` when a grammar
needs more include folders), `TESTS` and `TEST_SUPPORT`, then
`include path/to/C/pack.mk`. `make` builds for this machine, `make check`
builds and runs each test in `tests/`, `make pack` builds every platform
into `build/<NAME>.aemberpack`, `make pack-macos` makes one without zig,
and `make data` writes `pack_data.h` from `../Queries` and
`../Strings.xcstrings` with `Scripts/pack-c-data.py`.

## Pack files

A pack ships as one `.aemberpack` file: a ustar archive of flat files,
holding `manifest.json`, which lists every other file with its SHA-256
and the library for each platform; an optional `signature.json`, an
Ed25519 signature of the manifest's bytes, so one signature covers every
file; and the libraries. The manifest also says what a loader lists
before it loads the pack: its name, summary, author and languages.

    Scripts/make-pack-file.swift --id python --version 1.0.0 --name Python \
        --language python --macos build/macos-universal.dylib \
        --linux-x86_64 build/linux-x86_64.so --linux-arm64 build/linux-arm64.so \
        --sign key.hex --output python.aemberpack

The key file holds an Ed25519 private key's 32-byte seed in hex. A loader
trusts a pack signed by a key it trusts, or one the user approved by its
manifest's SHA-256.

## Loaders that only read data

An editor that parses as the user types needs only a pack's languages:
their files, comments, queries, code graph rules and grammars. It calls
none of the pack's functions, but the entry point still takes a host:
`aember_loader.h` gives one whose functions all fail. The Swift package's
`CLanguagePack` reads a C pack's descriptor this way, as a `LanguagePack`
whose only contributions are its languages.

## Testing

`make check` builds the test pack, the test host, the data-only host's
test and the JSON helper's tests, and runs them; `make sanitize` does the same under AddressSanitizer
and UndefinedBehaviorSanitizer. The test host (`tests/test_host.c`) is a
whole host table on POSIX, with settings in memory, HTTP from canned
answers and syntax nodes built by hand; a pack's own tests can load the
pack the same way.

## License

MIT: see [LICENSE](../LICENSE).
