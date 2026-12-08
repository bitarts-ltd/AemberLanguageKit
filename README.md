# AemberLanguageKit

The SDK for [Aember](https://aember.app)'s language packs, and their
specification. A language pack is one file per language,
`<id>.aemberpack`, that teaches Aember a language: which files are in
it, how to highlight them, which language server to run, which build
systems to detect and which package managers to use.

A pack is a shared library written in C against one header,
`C/include/aember_pack.h`, built for every platform a project can be
on (macOS, and Linux on x86_64 and arm64) and packed into one file.
The editor reads a pack's languages and grammars to parse as you
type; everything else the pack does (detecting build systems, making
commands, reading package graphs, parsing build output, finding
language servers) runs next to the project's files, on the Mac or on
a remote machine.

The specification, the quick start and the reference are in
[`C/README.md`](C/README.md).

Aember's own languages (Swift, C and C++ with Objective-C, Rust,
Python, TypeScript and JavaScript, and PHP) are packs too, and their
source is in `Packs/` as complete examples. `C/Template/` is a pack to
start from.

## This repository

| Path | What it is |
|---|---|
| `C/` | The SDK: the header, the JSON helper and utilities packs compile in, the data-only loader, `pack.mk`, the template, the tools that make pack files, and the SDK's tests |
| `Packs/<Name>/C/` | The packs Aember includes: PHP, Python, Rust, TypeScript, C Family and Swift, each with its tests |
| `Packs/<Name>/Grammar/` | Each pack's tree-sitter grammars, as they come upstream |
| `Packs/<Name>/Queries/`, `Strings.xcstrings` | Each pack's queries and text, compiled in by `make data` |
| `Packs/<Name>/Tests/Fixtures/` | Tools' saved output the packs' tests read |
| `Scripts/vendor-grammar.py` | Copies a tree-sitter grammar into a pack |
| `Package.swift` | `AemberPackABI`: the header and the data-only loader, for Swift apps that read packs |

```bash
make -C C check
```

```bash
make -C Packs/Rust/C check
```

## License

AemberLanguageKit, the included packs' code and the template are
under the MIT License (`LICENSE`). The tree-sitter grammars and
runtime in `Packs/*/Grammar/` are their authors', under the licenses
beside them (`LICENSE`, with the upstream repository and commit in
`SOURCE`). A pack you write is yours, under whatever license you
choose.
