# The TypeScript pack in C; see the SDK's C/pack.mk for the targets.
#
# The typescript and tsx scanners include ../../common/scanner.h, which
# includes "tree_sitter/parser.h" from no folder of its own, so the
# grammars get typescript/src's, as the Swift package gives them. Each
# parser.c finds its own beside it first. The scanners' shared functions
# are static, so the three grammars link into one library.

NAME = typescript
VERSION = 1.0.0
DISPLAY_NAME = TypeScript
SUMMARY = TypeScript and JavaScript files, their language servers, and npm, pnpm and Yarn
LANGUAGES = javascript typescript tsx
PACK_SOURCES = typescript_pack.c tsc_output.c node_version.c lockfile_text.c node_graph.c npm_backend.c pnpm_backend.c yarn_backend.c node_checks.c
GRAMMAR_SOURCES = ../Grammar/typescript/src/parser.c ../Grammar/typescript/src/scanner.c ../Grammar/tsx/src/parser.c ../Grammar/tsx/src/scanner.c ../Grammar/javascript/src/parser.c ../Grammar/javascript/src/scanner.c
GRAMMAR_FLAGS = -I../Grammar/typescript/src
TESTS = tests/tsc_output_test.c tests/node_version_test.c tests/npm_test.c tests/node_managers_test.c tests/workspace_members_test.c tests/node_checks_test.c tests/typescript_pack_test.c
TEST_SUPPORT = typescript_pack.c tsc_output.c node_version.c lockfile_text.c node_graph.c npm_backend.c pnpm_backend.c yarn_backend.c node_checks.c tests/test_host.c tests/grammar_stub.c

include ../../../C/pack.mk
