# Swift pack in C: notes

The port of the Swift pack that was in `Packs/Swift/Sources/` (the language and its code graph,
sourcekit-lsp, the SwiftPM and Xcode build systems, the swift test
output parser, the xcresult reader, the SwiftPM backend with search and
checks) to the C ABI 0.2.

| File | What it is |
|---|---|
| `swift_pack.c` | The descriptor, and everything that goes through the host: finding sourcekit-lsp, detection and commands, xcodebuild and xcode-build-server, xcresulttool, running swift and git, downloads and their cache |
| `swift_common.c/.h` | Text, path, URL, SHA-256 and version helpers |
| `swift_call_shape.c/.h` | The code graph's call shapes and signature binding |
| `swift_test_output.c/.h` | The swift test output parser |
| `xcresult.c/.h` | Reading xcresulttool's JSON |
| `swiftpm_backend.c/.h` | dump-package, Package.resolved, show-dependencies, registries, the graph, declarations, change commands |
| `swiftpm_manifest_editor.c/.h` | Removing a dependency from Package.swift, on the tree-sitter grammar |
| `swift_package_search.c/.h` | Git tags, the Swift Package Index's list and collections, registry releases, updates |
| `xcode.c/.h` | Bundles, schemes, build folders, compile commands from xcodebuild's log |
| `swift_syntax.h` | The few tree-sitter declarations the pack uses |
| `tests/*.c` | The Swift tests that need no real host; `swift_pack_test.c` runs the descriptor's functions through a host of canned answers |

The tests read `../Tests/Fixtures` by default, which is right from
`Packs/Swift/C/`. A test's first argument overrides it.

## Not ported exactly

- **Text is bytes.** Call shapes' label locations and folded calls, and
  the manifest editor's ranges, are byte offsets, not UTF-16 ones.
  Lowercasing and case-insensitive comparisons (identities, search
  ranking, scheme and bundle names) are ASCII only.
- **Paths** are standardized lexically. Symbolic links aren't resolved
  where Swift used `resolvingSymlinksInPath` or `standardizedFileURL`.
- **Regular expressions** (the test output parser, xcodebuild's log) are
  matched by hand with the same outcomes; `\s` and `\w` are ASCII.
- **Version rules.** A `requirement` rule (an npm-style range, which
  Swift read with NPMVersionRange) isn't evaluated, so no compatible
  version is given for it. dump-package never gives one.
- **The package list** is cached in the project host's data folder
  (`~/Library/Application Support/Aember/Packages` on a Mac,
  `$XDG_DATA_HOME/aember/packages` or `~/.local/share/aember/packages`
  on Linux) and read from there on every search; Swift also kept it in
  memory. Its age is the file's modification time. `listDate` is null
  for results that need no list (a URL typed in, an empty query).
- **Checks** list each package's versions one after another; Swift ran
  them concurrently.
- **Capabilities** and `canChangeRule` have no place in the ABI; a rule
  change for a path dependency is refused with `cannotMake`.

## Decisions

- **Xcode is the Mac's.** Xcode detection answers null unless the
  host's platform starts with "macos". SwiftPM's database configures
  xcode-build-server only on a Mac too (the Swift had no platform
  check, as it only ran on macOS); elsewhere it is `native`.
- **sourcekit-lsp** is an `AEMBER_TOOL_TOOLCHAIN` tool. Its guidance is
  apt (`swiftlang`), dnf (`swift-lang`) and an "any" line (Xcode or its
  Command Line Tools on a Mac, a swift.org toolchain on Linux). No
  version is pinned.
- **Errors** use the ABI's codes with the English of Aember's messages:
  `toolMissing` (`tool`), `timedOut` and `toolFailed` (`command`; the
  message is the tool's whole standard error), `invalidArgument`
  (`value`), `cannotMake` (`change`, `tool: "Swift"`),
  `notWrittenLiterally` (`name`), `unsupported` for a dependency the
  graph hasn't, and the search errors `offline`, `status` (`status`),
  `needsLogin` and `unreadable`, each with `host`. The check's problem
  line is "Couldn’t list the versions of a, b, and c."
- **Emptying the build folder.** The generator removes its build folder
  through the host before building. Swift threw the file system's error
  when that failed; here the message is "Couldn’t empty the build
  folder <path>." (`failed`).
- **The tree-sitter runtime** is compiled into the pack (the grammar's
  `runtime/`), with `TREE_SITTER_HIDE_SYMBOLS` so only
  `aember_pack_entry` is exported, and `_POSIX_C_SOURCE`/`_DEFAULT_SOURCE`
  so it builds with glibc. Checked: the macOS dylib and a zig-built
  linux-x86_64 .so (glibc 2.17) export only `aember_pack_entry`.

## To test through the host or the server

- `locate` on real hosts: /usr/bin, `xcrun --find`, Xcode's toolchain,
  and on Linux through `find_executable`.
- The Xcode flows with real tools: `xcodebuild -list -json` with the
  project's xcode environment, xcode-build-server's configuration and
  its fallback to the generator, the generator's build into its own
  folder (`remove`, then the log and its SwiftFileLists read through
  the host), and `xcrun xcresulttool` on a real bundle.
  XcodeBuildServerManagerTests were not ported.
- Real `swift package dump-package`, `show-dependencies --format json`
  and `add-dependency`/`add-target-dependency` runs, and `git ls-remote`
  for checks and details, with the 120-second limit and the tool's
  folder first on the PATH.
- `http_get` against the Swift Package Index (list and collections) and
  a registry: the Accept header, status codes and timeouts; the cache's
  writes (`AEMBER_WRITE_CREATE_FOLDERS`) and modification times.
- Registries from the host user's `~/.swiftpm` and the project's.
- The output parser in the loader's order, next to its own reader of
  compiler lines, and cancellation while tools run.
- The live check (`AEMBER_LIVE_PACKAGE_CHECKS`) was not ported.
- The field-by-field comparison of the language definition with the
  Swift pack's.
