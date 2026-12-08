# The Python pack in C, built for each platform packs ship for.
#
# Targets:
#   all             builds the pack for this machine (the default)
#   all-platforms   builds it for every platform, on a Mac with zig
#   pack            builds python.aemberpack from every platform's build
#   pack-macos      builds python.aemberpack with only the macOS library,
#                   without zig
#   data            generates pack_data.h from ../Queries and
#                   ../Strings.xcstrings
#   clean           removes what make built
#
# Variables:
#   SDK   the SDK's C folder (default ../../../C)
#   ZIG   zig, for the Linux builds (default zig)
#   SIGN  an Ed25519 key file to sign the pack file with (default none)

SDK ?= ../../../C
ZIG ?= zig
NAME = python
VERSION = 1.0.0
BUILD = build

PACK_SOURCES = python_pack.c $(SDK)/src/aember_json.c
GRAMMAR_SOURCES = ../Grammar/src/parser.c ../Grammar/src/scanner.c
HEADERS = pack_data.h $(SDK)/include/aember_pack.h $(SDK)/include/aember_json.h
CFLAGS_PACK = -std=c11 -O2 -fPIC -fvisibility=hidden -I$(SDK)/include -Wall -Wextra -Werror
# The grammar is tree-sitter's generated C, kept as it comes
CFLAGS_GRAMMAR = -std=c11 -O2 -fPIC -fvisibility=hidden -I../Grammar/src -w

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

.PHONY: all all-platforms pack pack-macos data clean

all: $(LOCAL)

# One recipe per target: the pack's sources with warnings, the grammar's
# without, linked together
define build_for
	mkdir -p $(dir $(1))/obj
	$(2) $(CFLAGS_PACK) $(3) -c python_pack.c -o $(dir $(1))/obj/python_pack.o
	$(2) $(CFLAGS_PACK) $(3) -c $(SDK)/src/aember_json.c -o $(dir $(1))/obj/aember_json.o
	$(2) $(CFLAGS_GRAMMAR) $(3) -c ../Grammar/src/parser.c -o $(dir $(1))/obj/parser.o
	$(2) $(CFLAGS_GRAMMAR) $(3) -c ../Grammar/src/scanner.c -o $(dir $(1))/obj/scanner.o
	$(2) $(3) $(4) -o $(1) $(dir $(1))/obj/python_pack.o $(dir $(1))/obj/aember_json.o $(dir $(1))/obj/parser.o $(dir $(1))/obj/scanner.o
endef

$(LOCAL): $(PACK_SOURCES) $(GRAMMAR_SOURCES) $(HEADERS)
	$(call build_for,$@,$(CC),,$(LOCAL_FLAGS))

all-platforms: $(BUILD)/macos/macos-universal.dylib $(BUILD)/linux-x86_64/linux-x86_64.so $(BUILD)/linux-arm64/linux-arm64.so

$(BUILD)/macos/macos-universal.dylib: $(PACK_SOURCES) $(GRAMMAR_SOURCES) $(HEADERS)
	$(call build_for,$@,$(CC),-arch arm64 -arch x86_64 -mmacosx-version-min=11.0,-dynamiclib)

$(BUILD)/linux-x86_64/linux-x86_64.so: $(PACK_SOURCES) $(GRAMMAR_SOURCES) $(HEADERS)
	$(call build_for,$@,$(ZIG) cc -target x86_64-linux-gnu.$(LINUX_GLIBC),,-shared -s)

$(BUILD)/linux-arm64/linux-arm64.so: $(PACK_SOURCES) $(GRAMMAR_SOURCES) $(HEADERS)
	$(call build_for,$@,$(ZIG) cc -target aarch64-linux-gnu.$(LINUX_GLIBC),,-shared -s)

pack: $(BUILD)/$(NAME).aemberpack

pack-macos: $(BUILD)/macos-only/$(NAME).aemberpack

$(BUILD)/$(NAME).aemberpack: $(BUILD)/macos/macos-universal.dylib $(BUILD)/linux-x86_64/linux-x86_64.so $(BUILD)/linux-arm64/linux-arm64.so
	$(SDK)/Scripts/make-pack-file.swift --id $(NAME) --version $(VERSION) --name Python --summary "Python files, pylsp and pytest" --author BitArts --language python --macos $(BUILD)/macos/macos-universal.dylib --linux-x86_64 $(BUILD)/linux-x86_64/linux-x86_64.so --linux-arm64 $(BUILD)/linux-arm64/linux-arm64.so $(SIGN_FLAGS) --output $@

$(BUILD)/macos-only/$(NAME).aemberpack: $(BUILD)/macos/macos-universal.dylib
	mkdir -p $(BUILD)/macos-only
	$(SDK)/Scripts/make-pack-file.swift --id $(NAME) --version $(VERSION) --name Python --summary "Python files, pylsp and pytest" --author BitArts --language python --macos $(BUILD)/macos/macos-universal.dylib $(SIGN_FLAGS) --output $@

data:
	$(SDK)/Scripts/pack-c-data.py .. pack_data.h

clean:
	rm -rf $(BUILD)
