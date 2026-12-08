# A language pack, built for each platform packs ship for.
#
# Targets:
#   all             builds the pack for this machine (the default)
#   all-platforms   builds it for every platform, on a Mac with zig:
#                   macos-universal.dylib, linux-x86_64.so, linux-arm64.so
#   clean           removes what make built
#
# Variables:
#   SDK      the SDK's folder, with include/ and src/ (default ..)
#   ZIG      zig, for the Linux builds (default zig)
#   SOURCES  the pack's C files; add your grammar's parser.c and scanner.c

SDK ?= ..
ZIG ?= zig
NAME = example
SOURCES = example_pack.c
BUILD = build

# The SDK's JSON helper is compiled into the pack
ALL_SOURCES = $(SOURCES) $(SDK)/src/aember_json.c
CFLAGS_PACK = -std=c11 -O2 -fPIC -fvisibility=hidden -I$(SDK)/include -Wall -Wextra

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
LOCAL = $(BUILD)/$(NAME).dylib
LOCAL_FLAGS = -dynamiclib
else
LOCAL = $(BUILD)/$(NAME).so
LOCAL_FLAGS = -shared
endif

# Linux packs are linked against glibc 2.17, so they load on any
# distribution from 2014 on
LINUX_GLIBC = 2.17

.PHONY: all all-platforms clean

all: $(LOCAL)

$(LOCAL): $(ALL_SOURCES)
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS_PACK) $(LOCAL_FLAGS) -o $@ $(ALL_SOURCES)

all-platforms: $(BUILD)/macos-universal.dylib $(BUILD)/linux-x86_64.so $(BUILD)/linux-arm64.so

$(BUILD)/macos-universal.dylib: $(ALL_SOURCES)
	mkdir -p $(BUILD)
	$(CC) $(CFLAGS_PACK) -dynamiclib -arch arm64 -arch x86_64 -mmacosx-version-min=11.0 -o $@ $(ALL_SOURCES)

$(BUILD)/linux-x86_64.so: $(ALL_SOURCES)
	mkdir -p $(BUILD)
	$(ZIG) cc -target x86_64-linux-gnu.$(LINUX_GLIBC) $(CFLAGS_PACK) -shared -s -o $@ $(ALL_SOURCES)

$(BUILD)/linux-arm64.so: $(ALL_SOURCES)
	mkdir -p $(BUILD)
	$(ZIG) cc -target aarch64-linux-gnu.$(LINUX_GLIBC) $(CFLAGS_PACK) -shared -s -o $@ $(ALL_SOURCES)

clean:
	rm -rf $(BUILD)
