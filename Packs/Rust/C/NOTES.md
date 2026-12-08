# Rust pack in C: notes

The port of the Swift pack that was in `Packs/Rust/Sources/` (RustPack, CargoBuildSystem,
CargoOutputParser, CargoBackend, CargoChecks, CratesIOSearch,
PackCodeGraph) to the C ABI 0.2.

| File | What it is |
|---|---|
| `rust_pack.c` | The descriptor: the language, rust-analyzer and its tool, the Cargo build system, the output parser's functions, the Cargo backend's functions (running cargo, reading files, asking crates.io through the host) |
| `cargo_backend.c/.h` | What the backend reads and makes without the host: cargo metadata, Cargo.lock, the graph, the declaration line, change commands, the dry run, cargo audit, crates.io's answers, version ordering |
| `cargo_output.c/.h` | The cargo output parser |
| `tests/cargo_output_test.c` | CargoOutputParserTests, plus the older panic form and the panic block |
| `tests/cargo_backend_test.c` | CargoBackendTests, CargoCommandTests, CargoChecksTests and CratesIOSearchTests that need no host |
| `tests/rust_pack_test.c` | RustPackTests and the Swift tests that used a fake runner, a temp folder or a stub server, run through the pack's functions with a host of canned answers |
| `tests/grammar_stub.c` | A `tree_sitter_rust()` stand-in so the tests link `rust_pack.c` without the grammar |

The tests read `../Tests/Fixtures` by default, which is right from
`Packs/Rust/C/`. A test's first argument overrides it.

## Not ported exactly

- **Symlinks in paths.** Swift resolved symlinks in the manifest's path
  and in cargo's `manifest_path`s (`resolvingSymlinksInPath`) to find
  the root package and members' relative paths. The C pack resolves the
  manifest through the host's `real_path` and standardizes cargo's paths
  without the disk (cargo already prints real paths). Foundation's habit
  of dropping a leading `/private` is not copied.
- **Listing Cargo's source folders.** Swift listed `registry/src` and
  `git/checkouts` in one batched call, then their subfolders in one more
  (2 calls). The host has one `list` per folder, so it is 2 + one per
  registry or checkout folder. The result is the same.
- **HTTP headers.** Swift sent `User-Agent: Aember/<version> (macOS;
  package search)` (crates.io wants one) with a 20-second timeout. The
  pack can't set headers, so the host's `http_get` must send a
  User-Agent. Any `http_get` failure or timeout is `offline`, as Swift's
  were; 401 and 403 are `needsLogin`; other non-2xx are `status`.
- **Error messages.** The messages are the English of Aember's
  `errorDescription`s: `cargo not found` (toolMissing, with `tool`),
  `<command> took too long` (timedOut, with `command`), `Couldn't read
  cargo metadata` (unreadable), the invalidArgument text (with `value`),
  and `Cargo can’t do this: <change title>.` (cannotMake, with `change`
  and `tool: "Cargo"`; change titles follow the app's English, including
  its list format "a, b, and c"). For toolFailed, `message` is cargo's
  whole standard error, as `PackageError.toolFailed` carried it, and
  `command` is its command. When there's no standard error it is
  `<command> failed`.
- **Check result.** Swift's `PackageCheckResult.date` has no place in
  the ABI's reply.
- **Regular expressions.** The parser's and the dry run's patterns are
  matched by hand, with the same backtracking outcomes. `\s` is ASCII
  whitespace, and `\w` takes bytes from 0x80 up as word characters, so
  Unicode spaces aren't spaces.
- **Loose typing.** Swift's `as? Int` and `as? [[String: Any]]` casts
  are followed: a list with any non-object is treated as missing. Some
  NSNumber bridging quirks (a boolean read as 1) are not copied.
- **Advisory URLs.** Swift fell back to RustSec's page when
  `URL(string:)` failed. Here an empty URL, or one with spaces or
  characters URLs can't hold, falls back.
- **Sorting.** Members (by path) and versions (newest first) use a
  stable insertion sort; Swift's sort is stable in practice.
- **add_sources and identity** stay NULL. The Swift backend used the
  protocol's defaults (search only; the last path component, lowercased,
  without `.git`), and NULL gives the same.

## Decisions

- **rust-analyzer** is an `AEMBER_TOOL_TOOLCHAIN` tool found in
  `~/.cargo/bin`. Its guidance is brew, rustup, dnf, pacman and an "any"
  line. apt is left out because Debian's and Ubuntu's packaging of it
  varies. No version is pinned and there's no `path_setting`, as the
  Swift definition had neither.
- **Build command.** As in Swift, any action other than `build` makes
  the test command (`cargo test [filter]`), environment `cargo`, no
  report. There's no `compilation_database`: rust-analyzer reads
  Cargo.toml.
- **Tool runs** follow ProcessPackageToolRunner: cargo is found on the
  PATH and in `~/.cargo/bin`, `~/.volta/bin` and `~/.bun/bin`, run in
  the manifest's folder with its own folder first on the PATH, standard
  error kept apart, and a 120-second limit.
- **Helpers in the pack, not the SDK.** These could move to
  `aember_util` for other package backends: lexical path
  standardization and `packageDisplayPath`, `PackageVersion` ordering
  and `newestFirst`, percent-encoding (`packageURLComponent`), the tool
  runner (find, run, the toolMissing and timedOut errors), and
  `toolProblem`.
- The backend's display name uses the catalog's "Cargo" (its
  translations are all "Cargo").

## To test through the host or the server

- Real `cargo metadata --no-deps --offline`, `cargo update --dry-run
  --verbose` and `cargo audit --json` runs on macOS and Linux, with
  `find_executable` expanding `~/.cargo/bin` and the PATH prefix taking
  effect.
- `real_path` on a manifest under a symlinked folder (`/tmp` on macOS)
  matching cargo's `manifest_path`.
- `list` giving `resolvedKind: "directory"` for symlinked checkouts.
- `http_get` against crates.io: the User-Agent header, the status codes
  and timeouts.
- The output parser in the loader's order, next to its own reader of
  compiler lines: rustc's `error[E0425]: …` read by the loader, then
  this parser's `placeLast` from ` --> path:line:column`.
- Cancellation while cargo runs (a `canceled` reply).
- The live check (`AEMBER_LIVE_PACKAGE_CHECKS`, against crates.io) was
  not ported.
- The grammar itself: the tests only check that the descriptor points to
  `tree_sitter_rust` with ABI 15. The library build compiles and links
  `parser.c` and `scanner.c` and exports `aember_pack_entry`.
- The field-by-field comparison of the language definition with the
  Swift pack's.
