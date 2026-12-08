# The C SDK for language packs
#
# Targets:
#   all        builds the tests and the template pack (the default)
#   check      builds and runs the tests
#   sanitize   builds with AddressSanitizer and UndefinedBehaviorSanitizer and runs the tests
#   clean      removes what make built
#
# Variables:
#   CC         the compiler (default cc)
#   CFLAGS     added to the compiler's flags
#   BUILD      the folder built into (default build)

BUILD ?= build
UNAME_S := $(shell uname -s)

ifeq ($(UNAME_S),Darwin)
SHARED = -dynamiclib
SO = dylib
DL_LIBS =
else
SHARED = -shared -fPIC
SO = so
DL_LIBS = -ldl
endif

WARNINGS = -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wconversion -Wno-sign-conversion -Werror
BASE_CFLAGS = -std=c11 -O2 -g -fPIC -fvisibility=hidden -Iinclude $(WARNINGS)
ALL_CFLAGS = $(BASE_CFLAGS) $(CFLAGS)

JSON = src/aember_json.c
UTIL = src/aember_util.c
HEADERS = include/aember_pack.h include/aember_json.h include/aember_loader.h include/aember_util.h
LOADER = src/aember_loader.c

.PHONY: all check test sanitize clean

all: $(BUILD)/json_test $(BUILD)/util_test $(BUILD)/loader_test $(BUILD)/test_host $(BUILD)/test_pack.$(SO) $(BUILD)/old_pack.$(SO) $(BUILD)/example.$(SO)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/json_test: tests/json_test.c $(JSON) $(HEADERS) | $(BUILD)
	$(CC) $(ALL_CFLAGS) -o $@ tests/json_test.c $(JSON)

$(BUILD)/util_test: tests/util_test.c $(UTIL) $(JSON) $(HEADERS) | $(BUILD)
	$(CC) $(ALL_CFLAGS) -o $@ tests/util_test.c $(UTIL) $(JSON)

$(BUILD)/loader_test: tests/loader_test.c $(LOADER) $(HEADERS) | $(BUILD)
	$(CC) $(ALL_CFLAGS) -o $@ tests/loader_test.c $(LOADER) $(DL_LIBS)

# The host's own declarations are its tests', not a pack's
$(BUILD)/test_host: tests/test_host.c $(JSON) $(HEADERS) | $(BUILD)
	$(CC) $(ALL_CFLAGS) -Wno-missing-prototypes -o $@ tests/test_host.c $(JSON) $(DL_LIBS)

$(BUILD)/test_pack.$(SO): tests/test_pack.c $(JSON) $(HEADERS) | $(BUILD)
	$(CC) $(ALL_CFLAGS) -Wno-missing-prototypes $(SHARED) -o $@ tests/test_pack.c $(JSON)

$(BUILD)/old_pack.$(SO): tests/old_pack.c $(HEADERS) | $(BUILD)
	$(CC) $(ALL_CFLAGS) -Wno-missing-prototypes $(SHARED) -o $@ tests/old_pack.c

$(BUILD)/example.$(SO): Template/example_pack.c $(JSON) $(HEADERS) | $(BUILD)
	$(CC) $(ALL_CFLAGS) -Wno-missing-prototypes $(SHARED) -o $@ Template/example_pack.c $(JSON)

check test: all
	$(BUILD)/json_test
	$(BUILD)/util_test
	$(BUILD)/loader_test $(BUILD)/test_pack.$(SO)
	$(BUILD)/test_host $(BUILD)/test_pack.$(SO) $(BUILD)/old_pack.$(SO)

sanitize:
	$(MAKE) BUILD=build-sanitize CFLAGS="-O1 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all" check

clean:
	rm -rf build build-sanitize
