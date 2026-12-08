# What every included C pack's Makefile shares: building the pack for
# this machine and for every platform, its pack file, and its generated
# header. A pack's Makefile sets these, then includes this file:
#
#   NAME             the pack's id ("python")
#   VERSION          its version
#   DISPLAY_NAME     its name, for the pack file's manifest
#   SUMMARY          its one line, for the manifest
#   LANGUAGES        its languages' ids, for the manifest
#   PACK_SOURCES     its C files (the SDK's aember_json.c and
#                    aember_util.c are added)
#   GRAMMAR_SOURCES  its grammars' C files, compiled without warnings
#   GRAMMAR_FLAGS    their include folders and defines
#   TESTS            its test programs' C files, each with a main
#   TEST_SUPPORT     its C files the tests link with
#
# Targets:
#   all             the pack for this machine (the default)
#   all-platforms   every platform, on a Mac with zig
#   pack            $(BUILD)/$(NAME).aemberpack from every platform
#   pack-macos      $(BUILD)/macos-only/$(NAME).aemberpack, without zig
#   data            pack_data.h from ../Queries and ../Strings.xcstrings
#   check           builds and runs the tests
#   clean           removes what make built
#
# Variables:
#   SDK    the SDK's C folder (default ../../../C)
#   ZIG    zig, for the Linux builds (default zig)
#   BUILD  where the builds go (default build)
#   SIGN   an Ed25519 key file to sign the pack file with (default none)
#   TEST_FLAGS  added to the tests' compiler flags (sanitizers)

SDK ?= ../../../C
ZIG ?= zig
BUILD ?= build

SDK_SOURCES = $(SDK)/src/aember_json.c $(SDK)/src/aember_util.c
ALL_PACK_SOURCES = $(PACK_SOURCES) $(SDK_SOURCES)
HEADERS = $(wildcard *.h) $(SDK)/include/aember_pack.h $(SDK)/include/aember_json.h $(SDK)/include/aember_util.h
CFLAGS_PACK = -std=c11 -O2 -fPIC -fvisibility=hidden -I$(abspath $(SDK))/include -I$(CURDIR) -Wall -Wextra -Werror
# The grammars are tree-sitter's generated C, kept as they come
CFLAGS_GRAMMAR = -std=c11 -O2 -fPIC -fvisibility=hidden $(GRAMMAR_FLAGS) -w

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
LOCAL = $(BUILD)/local/$(NAME).dylib
LOCAL_FLAGS = -dynamiclib
else
LOCAL = $(BUILD)/local/$(NAME).so
LOCAL_FLAGS = -shared
endif

LINUX_GLIBC = 2.17
SIGN_FLAGS = $(if $(SIGN),--sign $(SIGN),)
MANIFEST_FLAGS = --id $(NAME) --version $(VERSION) --name "$(DISPLAY_NAME)" --summary "$(SUMMARY)" --author BitArts $(foreach language,$(LANGUAGES),--language $(language)) $(SIGN_FLAGS)

.PHONY: all all-platforms pack pack-macos data check clean

all: $(LOCAL)

# $(1) the library, $(2) the compiler, $(3) its flags, $(4) the link flags
define build_for
	rm -rf $(dir $(1))obj
	mkdir -p $(dir $(1))obj
	cd $(dir $(1))obj && $(foreach source,$(ALL_PACK_SOURCES),$(2) $(CFLAGS_PACK) $(3) -c $(abspath $(source)) &&) true
	cd $(dir $(1))obj && $(foreach source,$(GRAMMAR_SOURCES),$(2) $(subst -I,-I$(CURDIR)/,$(CFLAGS_GRAMMAR)) $(3) -c $(abspath $(source)) -o grammar_$(subst /,_,$(source:.c=.o)) &&) true
	$(2) $(3) $(4) -o $(1) $(dir $(1))obj/*.o
endef

$(LOCAL): $(ALL_PACK_SOURCES) $(GRAMMAR_SOURCES) $(HEADERS)
	$(call build_for,$@,$(CC),,$(LOCAL_FLAGS))

all-platforms: $(BUILD)/macos/macos-universal.dylib $(BUILD)/linux-x86_64/linux-x86_64.so $(BUILD)/linux-arm64/linux-arm64.so

$(BUILD)/macos/macos-universal.dylib: $(ALL_PACK_SOURCES) $(GRAMMAR_SOURCES) $(HEADERS)
	$(call build_for,$@,$(CC),-arch arm64 -arch x86_64 -mmacosx-version-min=11.0,-dynamiclib)

$(BUILD)/linux-x86_64/linux-x86_64.so: $(ALL_PACK_SOURCES) $(GRAMMAR_SOURCES) $(HEADERS)
	$(call build_for,$@,$(ZIG) cc -target x86_64-linux-gnu.$(LINUX_GLIBC),,-shared -s)

$(BUILD)/linux-arm64/linux-arm64.so: $(ALL_PACK_SOURCES) $(GRAMMAR_SOURCES) $(HEADERS)
	$(call build_for,$@,$(ZIG) cc -target aarch64-linux-gnu.$(LINUX_GLIBC),,-shared -s)

pack: $(BUILD)/$(NAME).aemberpack

pack-macos: $(BUILD)/macos-only/$(NAME).aemberpack

$(BUILD)/$(NAME).aemberpack: $(BUILD)/macos/macos-universal.dylib $(BUILD)/linux-x86_64/linux-x86_64.so $(BUILD)/linux-arm64/linux-arm64.so
	$(SDK)/Scripts/make-pack-file.swift $(MANIFEST_FLAGS) --macos $(BUILD)/macos/macos-universal.dylib --linux-x86_64 $(BUILD)/linux-x86_64/linux-x86_64.so --linux-arm64 $(BUILD)/linux-arm64/linux-arm64.so --output $@

$(BUILD)/macos-only/$(NAME).aemberpack: $(BUILD)/macos/macos-universal.dylib
	mkdir -p $(BUILD)/macos-only
	$(SDK)/Scripts/make-pack-file.swift $(MANIFEST_FLAGS) --macos $(BUILD)/macos/macos-universal.dylib --output $@

TEST_PROGRAMS = $(foreach test,$(TESTS),$(BUILD)/tests/$(basename $(notdir $(test))))

$(BUILD)/tests/%: tests/%.c $(TEST_SUPPORT) $(SDK_SOURCES) $(HEADERS)
	mkdir -p $(BUILD)/tests
	$(CC) -std=c11 -O1 -g -I. -I$(SDK)/include -Wall -Wextra -Werror $(TEST_FLAGS) -o $@ $< $(TEST_SUPPORT) $(SDK_SOURCES)

check: $(TEST_PROGRAMS)
	$(foreach program,$(TEST_PROGRAMS),$(program) &&) true

data:
	$(SDK)/Scripts/pack-c-data.py .. pack_data.h

clean:
	rm -rf $(BUILD)
