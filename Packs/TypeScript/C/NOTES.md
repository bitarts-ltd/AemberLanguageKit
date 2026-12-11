# TypeScript pack in C: notes

The port of the Swift pack that was in `Packs/TypeScript/Sources/` (TypeScriptPack,
TypeScriptBuildSystem, TSCOutputParser, PackCodeGraph, NPMBackend,
PNPMBackend, YarnBackend, LockfileText, PackageWorkspaces,
NodePackageChecks, NPMRegistrySearch) to the C ABI 0.2.

| File | What it is |
|---|---|
| `typescript_pack.c` | The descriptor: the three languages and their code graph rules, the two language servers and their tools, the build system, the output parser's functions, the three backends |
| `tsc_output.c/.h` | tsc's diagnostic lines and `tsc --version` |
| `node_version.c/.h` | Version order, npm ranges, version rules and updates (the SDK's PackageVersion, NPMVersionRange, VersionRule.allows, PackageUpdate.from) |
| `lockfile_text.c/.h` | The YAML subset pnpm and Yarn 2+ write, and Yarn 1's format |
| `node_graph.c/.h` | The graph and its JSON, package.json's sections, which tool a folder uses, workspaces, the commands and errors of a change |
| `npm_backend.c`, `pnpm_backend.c`, `yarn_backend.c` | Each backend's lockfile, graph and commands |
| `node_checks.c/.h` | .npmrc registries, registry search and versions, the update check, npm's, pnpm's and Yarn's audits |
| `node_backends.h` | The backends' functions |
| `tests/` | The Swift tests that need no network or real tools, and `test_host.c`, a host over this machine's files with canned runs and URLs; `grammar_stub.c` stands in for the grammars |

The tests read `../Tests/Fixtures` by default, which is right from
`Packs/TypeScript/C/`. A test's first argument overrides it.
`make check TEST_FLAGS="-fsanitize=address,undefined"` runs them.

## Grammars

The typescript and tsx scanners include `../../common/scanner.h`, which
includes `"tree_sitter/parser.h"` with no folder of its own, so
`GRAMMAR_FLAGS = -I../Grammar/typescript/src`, as Package.swift gives.
Each parser.c finds its own header beside it first. The shared scanner
functions are static and the external symbols have distinct prefixes,
so the three grammars link into one library.

`grammar_abi` follows the Swift pack: JavaScript 14, TypeScript 15, TSX
14. The generated parsers say otherwise (javascript/src/parser.c 15,
typescript and tsx 14). This is a mismatch in the Swift pack worth
checking; the C port keeps Swift's values for parity.

## Generated data

`pack_data.h` is pack-c-data.py's output with one fix by hand. The
JavaScript highlights query holds `"??="`, which a C11 compiler reads as
the trigraph `??=` (`#`). It fails `-Werror` and would change the query.
The header writes it `"?\?="`. pack-c-data.py should escape `?` before
`?` the same way, or `make data` will undo this.

## Tools

- **tsc**: MANAGED, npm package `typescript` at `7.0.2`, the first 7.x
  on npm (there is no 7.0.0); its `tsc --lsp --stdio` answers
  initialize. The server accepts only TypeScript 7 or later
  (`tsc --version`), so the pin must stay at 7 or above.
- **typescript-language-server**: MANAGED, npm package at `6.1.0`, the
  latest on npm in December 2026. 5.0 and 6.0 only raised the Node it
  needs, to 22.22.2, which the server's managed Node (26.14.0) meets.
  It needs a tsserver from
  TypeScript 5 or 6, which the managed install doesn't bring. The
  project's `node_modules` must have one, or the user installs it with
  the guidance's command.
- Both look in `node_modules/.bin`, npm's global folders and the path
  settings `tscPath` and `typescriptLanguageServerPath`. Guidance is
  brew and npm for tsc, and npm (with `typescript@6`) and brew (TS 7)
  for typescript-language-server.

## Not ported exactly

- **Yarn 1 or 2+ for commands.** Swift's YarnBackend kept `isModern`
  from its last read_graph. The C command function has no state, so
  each command reads it fresh: yarn.lock, else package.json's
  packageManager, else `.yarnrc.yml`. The check does the same.
- **Yarn 2+ descriptor lookup.** Swift's fallback took the first key
  starting `name@range::` in dictionary order, which isn't fixed. The C
  port takes the first in sorted order.
- **Batched file access.** Swift stat-ed every checkout in one call
  and read members' package.json files in one. The host has one stat
  and one read per path, so the tests that counted calls
  (`checkoutsOnlyWhenInstalled`, `pnpmCheckoutsAndLinks`,
  `membersAreFoundAFolderLevelAtATime`,
  `npmrcFilesAreTheHostUsersAndTheProjects`) check only the results.
  Workspace folders are still listed a level at a time.
- **Checks run one at a time.** Swift asked the registry for up to six
  packages at once. The C check asks in turn.
- **Registries.** search and search_details ask registry.npmjs.org, as
  Swift's search source did. The check uses the registries in
  `~/.npmrc` (HOME from the host's environment) and the project's
  `.npmrc`. A registry value is taken when its scheme starts with
  "http". Swift's `URL(string:)` also refused some malformed URLs that
  this accepts.
- **HTTP.** Swift sent a User-Agent and a 20-second timeout. The pack
  can't set headers or timeouts, so the host's `http_get` must. Any
  failed fetch is `offline`, 401 and 403 are `needsLogin`, other
  non-2xx are `status` (with `status`), and an answer that isn't an
  object is `unreadable`.
- **Error messages.** The English of Aember's descriptions:
  `“X” can’t be passed to the package manager: …` (invalidArgument,
  with `value`), `<Tool> can’t do this: <change title>.` (cannotMake,
  with `change` and `tool`; titles are Add X, Remove X, Update All
  Packages, Update a, b, and c, Change Version Rule of X, Resolve
  Packages), `Couldn't read package.json` (unreadable, with `file`),
  `<tool> not found` and `<command> took too long` in check problems.
- **Ordering.** Versions sort newest first with a stable sort (Swift's
  isn't guaranteed stable). Keys, names and paths compare byte by byte.
  "Couldn’t list the versions of …" sorts names byte by byte and joins
  them as English does (a, b, and c).
- **Text.** Trimming takes spaces and tabs, as `.whitespaces` does for
  ASCII; Unicode spaces aren't trimmed. tsc's pattern is matched by
  hand with ASCII `\S` and `\d`. A line or column too large for a
  64-bit number is left out, as Swift's `Int()` gave nil.
- **Advisory ids.** The URL's last path component is computed by hand:
  "" for a URL with no path, "/" for a path of "/" alone, as
  Foundation gives them. A numeric id prints as an integer.
- **Check result.** Swift's `PackageCheckResult.date` has no place in
  the reply.
- **find_tool** is NULL, so the host finds npm, pnpm and yarn as it
  finds any backend's tool. Swift's `checkTool` test has no counterpart.

## Needs testing through a host

- Running a real `tsc --version` for `accepts`; the tests answer it
  from a table.
- The check's `npm audit`, `pnpm audit` and `yarn audit` / `yarn npm
  audit` with the real tools, and registry fetches over the network
  (Swift's live test, `AEMBER_LIVE_PACKAGE_CHECKS`, has no counterpart).
- The managed installs of `typescript` and `typescript-language-server`,
  and whether the pinned versions exist.
- Highlighting with the compiled grammars and the inherited queries;
  the tests use stand-in grammar functions.
- The build and test commands running in a project, and the tsc parser
  on live output.
