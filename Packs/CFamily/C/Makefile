# The C family pack in C; see the SDK's C/pack.mk for the targets.

NAME = c-family
VERSION = 2.0.0
DISPLAY_NAME = C Family
SUMMARY = C, C++ and Objective-C files, clangd, and CMake, Ninja and Make builds
LANGUAGES = c cpp
PACK_SOURCES = cfamily_pack.c make_database.c
GRAMMAR_SOURCES = ../Grammar/c/src/parser.c ../Grammar/cpp/src/parser.c ../Grammar/cpp/src/scanner.c
TESTS = tests/make_test.c
TEST_SUPPORT = make_database.c

include ../../../C/pack.mk
