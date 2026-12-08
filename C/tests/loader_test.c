/**
    @file loader_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    Tests for aember_loader.h: the test pack's descriptor read through the
    data-only host, its grammar called, and every host function failing.
*/

#include "aember_loader.h"

#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(condition) do { if (!(condition)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); failures++; } } while (0)

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: loader_test <test_pack>\n");
        return 2;
    }
    void *library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (library == NULL) {
        fprintf(stderr, "%s\n", dlerror());
        return 1;
    }
    const void *entry = dlsym(library, AEMBER_PACK_ENTRY_SYMBOL);
    CHECK(entry != NULL);
    const aember_host_t *host = aember_data_only_host("1.2.3", "macos");
    CHECK(host == aember_data_only_host("other", "linux-x86_64"));
    CHECK(strcmp(host->app_version, "1.2.3") == 0 && strcmp(host->platform, "macos") == 0);
    CHECK(host->abi_major == AEMBER_PACK_ABI_MAJOR && host->abi_minor == AEMBER_PACK_ABI_MINOR);
    if (entry != NULL) {
        const aember_pack_t *pack = aember_call_entry(entry, host);
        CHECK(pack != NULL && strcmp(pack->id, "test") == 0);
        CHECK(pack != NULL && pack->languages != NULL && pack->languages[0] != NULL);
        if (pack != NULL && pack->languages != NULL && pack->languages[0] != NULL) {
            const aember_language_t *language = pack->languages[0];
            CHECK(strcmp(language->id, "testlang") == 0);
            CHECK(language->grammar != NULL && aember_call_grammar(language) != NULL);
        }
    }
    aember_call_t call = {.host = host, .input = "{}", .input_length = 2, .project_root = NULL, .host_data = NULL};
    char *text = (char *)&call;
    size_t length = 1;
    CHECK(host->setting(&call, AEMBER_SCOPE_USER, "key", &text) == AEMBER_UNSUPPORTED && text == NULL);
    text = (char *)&call;
    CHECK(host->read(&call, "/etc/hosts", &text, &length) == AEMBER_UNSUPPORTED && text == NULL && length == 0);
    text = (char *)&call;
    CHECK(host->find_executable(&call, "sh", NULL, &text) == AEMBER_UNSUPPORTED && text == NULL);
    aember_process_t *process = (aember_process_t *)&call;
    CHECK(host->spawn(&call, NULL, &process) == AEMBER_UNSUPPORTED && process == NULL);
    CHECK(host->http_get(&call, "https://example.com", NULL, NULL) == AEMBER_UNSUPPORTED);
    CHECK(host->canceled(&call));
    host->reply(&call, "null", 4);
    host->log(&call, AEMBER_LOG_INFO, "nothing");
    if (failures == 0) {
        printf("loader: all tests passed\n");
    }
    return failures == 0 ? 0 : 1;
}
