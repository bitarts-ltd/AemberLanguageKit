# The Rust pack in C; see the SDK's C/pack.mk for the targets.

NAME = rust
VERSION = 2.0.0
DISPLAY_NAME = Rust
SUMMARY = Rust files, rust-analyzer, Cargo builds and crates
LANGUAGES = rust
PACK_SOURCES = rust_pack.c cargo_backend.c cargo_output.c
GRAMMAR_SOURCES = ../Grammar/src/parser.c ../Grammar/src/scanner.c
TESTS = tests/cargo_output_test.c tests/cargo_backend_test.c tests/rust_pack_test.c
TEST_SUPPORT = rust_pack.c cargo_backend.c cargo_output.c tests/grammar_stub.c

include ../../../C/pack.mk
