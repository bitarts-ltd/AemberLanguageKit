# The Swift pack in C; see the SDK's C/pack.mk for the targets.

NAME = swift
VERSION = 1.0.0
DISPLAY_NAME = Swift
SUMMARY = Swift files, sourcekit-lsp, Swift packages and Xcode projects
LANGUAGES = swift
PACK_SOURCES = swift_pack.c swift_common.c swift_call_shape.c swift_test_output.c xcresult.c swiftpm_backend.c swiftpm_manifest_editor.c swift_package_search.c xcode.c
# The tree-sitter runtime is compiled in for the manifest editor, its
# symbols hidden so they don't clash with the host's; it needs POSIX's
# and glibc's declarations (fdopen, le16toh) beside C11
GRAMMAR_SOURCES = ../Grammar/src/parser.c ../Grammar/src/scanner.c ../Grammar/runtime/src/lib.c
GRAMMAR_FLAGS = -I../Grammar/runtime/include -I../Grammar/runtime/src -D_POSIX_C_SOURCE=200112L -D_DEFAULT_SOURCE -DTREE_SITTER_HIDE_SYMBOLS -DTREE_SITTER_HIDDEN_SYMBOLS
TESTS = tests/swift_test_output_test.c tests/xcresult_test.c tests/swift_call_shape_test.c tests/swift_call_shape_reader_test.c tests/swiftpm_manifest_editor_test.c tests/swiftpm_backend_test.c tests/swiftpm_command_test.c tests/swift_package_search_test.c tests/xcode_test.c tests/swift_pack_test.c
TEST_GRAMMAR = $(BUILD)/test-grammar/parser.o $(BUILD)/test-grammar/scanner.o $(BUILD)/test-grammar/lib.o
TEST_SUPPORT = $(PACK_SOURCES) $(TEST_GRAMMAR)

include ../../../C/pack.mk

# The grammar and runtime the tests link, compiled once
$(BUILD)/test-grammar/parser.o: ../Grammar/src/parser.c
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS_GRAMMAR) -c $< -o $@

$(BUILD)/test-grammar/scanner.o: ../Grammar/src/scanner.c
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS_GRAMMAR) -c $< -o $@

$(BUILD)/test-grammar/lib.o: ../Grammar/runtime/src/lib.c
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS_GRAMMAR) -c $< -o $@
