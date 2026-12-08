/**
    @file aember_loader.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief
    A host for loaders that only read packs' data (aember_loader.h).
*/

#include "aember_loader.h"

#include <stddef.h>

static void data_release(void *pointer);
static void data_reply(aember_call_t *call, const char *json, size_t length);
static void data_log(aember_call_t *call, aember_log_level_t level, const char *message);
static void data_output(aember_call_t *call, const char *line);
static bool data_canceled(aember_call_t *call);
static aember_status_t data_setting(aember_call_t *call, aember_scope_t scope, const char *key, char **json);
static aember_status_t data_set_setting(aember_call_t *call, aember_scope_t scope, const char *key, const char *json);
static aember_status_t data_stat(aember_call_t *call, const char *path, aember_file_info_t *info);
static aember_status_t data_read(aember_call_t *call, const char *path, char **data, size_t *length);
static aember_status_t data_list(aember_call_t *call, const char *path, char **json);
static aember_status_t data_write(aember_call_t *call, const char *path, const char *data, size_t length, uint32_t flags);
static aember_status_t data_path(aember_call_t *call, const char *path);
static aember_status_t data_real_path(aember_call_t *call, const char *path, char **real);
static aember_status_t data_environment(aember_call_t *call, char **json);
static aember_status_t data_find_executable(aember_call_t *call, const char *name, const char *const *also, char **path);
static aember_status_t data_run(aember_call_t *call, const aember_launch_t *launch, uint32_t timeout_ms, aember_run_result_t *result);
static aember_status_t data_spawn(aember_call_t *call, const aember_launch_t *launch, aember_process_t **process);
static aember_status_t data_process_next(aember_process_t *process, aember_process_event_t *event);
static void data_process_write(aember_process_t *process, const char *data, size_t length);
static void data_process(aember_process_t *process);
static void data_process_stop(aember_process_t *process, aember_stop_t how);
static aember_status_t data_http_get(aember_call_t *call, const char *url, const char *accept, aember_http_response_t *response);
static const char *data_node_type(aember_call_t *call, aember_node_t node);
static void data_node_range(aember_call_t *call, aember_node_t node, uint32_t *start, uint32_t *end);
static uint32_t data_node_child_count(aember_call_t *call, aember_node_t node);
static aember_node_t data_node_child(aember_call_t *call, aember_node_t node, uint32_t index);
static const char *data_node_field_name(aember_call_t *call, aember_node_t node, uint32_t index);

static aember_host_t data_host = {
    .abi_major = AEMBER_PACK_ABI_MAJOR,
    .abi_minor = AEMBER_PACK_ABI_MINOR,
    .app_version = "",
    .platform = "",
    .release = data_release,
    .reply = data_reply,
    .log = data_log,
    .output = data_output,
    .canceled = data_canceled,
    .setting = data_setting,
    .set_setting = data_set_setting,
    .stat = data_stat,
    .read = data_read,
    .list = data_list,
    .write = data_write,
    .make_directory = data_path,
    .remove = data_path,
    .real_path = data_real_path,
    .environment = data_environment,
    .find_executable = data_find_executable,
    .run = data_run,
    .spawn = data_spawn,
    .process_next = data_process_next,
    .process_write = data_process_write,
    .process_close_input = data_process,
    .process_stop = data_process_stop,
    .process_release = data_process,
    .http_get = data_http_get,
    .node_type = data_node_type,
    .node_range = data_node_range,
    .node_child_count = data_node_child_count,
    .node_child = data_node_child,
    .node_field_name = data_node_field_name,
};

static int data_host_named = 0;

const aember_host_t *aember_data_only_host(const char *app_version, const char *platform) {
    if (!data_host_named) {
        data_host_named = 1;
        data_host.app_version = app_version != NULL ? app_version : "";
        data_host.platform = platform != NULL ? platform : "";
    }
    return &data_host;
}

const aember_pack_t *aember_call_entry(const void *entry, const aember_host_t *host) {
    aember_pack_entry_fn function = (aember_pack_entry_fn)(uintptr_t)entry;
    return function(host);
}

const void *aember_call_grammar(const aember_language_t *language) {
    return language->grammar();
}

static void data_release(void *pointer) {
    (void)pointer;
}

static void data_reply(aember_call_t *call, const char *json, size_t length) {
    (void)call;
    (void)json;
    (void)length;
}

static void data_log(aember_call_t *call, aember_log_level_t level, const char *message) {
    (void)call;
    (void)level;
    (void)message;
}

static void data_output(aember_call_t *call, const char *line) {
    (void)call;
    (void)line;
}

static bool data_canceled(aember_call_t *call) {
    (void)call;
    return true;
}

static aember_status_t data_setting(aember_call_t *call, aember_scope_t scope, const char *key, char **json) {
    (void)call;
    (void)scope;
    (void)key;
    if (json != NULL) {
        *json = NULL;
    }
    return AEMBER_UNSUPPORTED;
}

static aember_status_t data_set_setting(aember_call_t *call, aember_scope_t scope, const char *key, const char *json) {
    (void)call;
    (void)scope;
    (void)key;
    (void)json;
    return AEMBER_UNSUPPORTED;
}

static aember_status_t data_stat(aember_call_t *call, const char *path, aember_file_info_t *info) {
    (void)call;
    (void)path;
    (void)info;
    return AEMBER_UNSUPPORTED;
}

static aember_status_t data_read(aember_call_t *call, const char *path, char **data, size_t *length) {
    (void)call;
    (void)path;
    if (data != NULL) {
        *data = NULL;
    }
    if (length != NULL) {
        *length = 0;
    }
    return AEMBER_UNSUPPORTED;
}

static aember_status_t data_list(aember_call_t *call, const char *path, char **json) {
    (void)call;
    (void)path;
    if (json != NULL) {
        *json = NULL;
    }
    return AEMBER_UNSUPPORTED;
}

static aember_status_t data_write(aember_call_t *call, const char *path, const char *data, size_t length, uint32_t flags) {
    (void)call;
    (void)path;
    (void)data;
    (void)length;
    (void)flags;
    return AEMBER_UNSUPPORTED;
}

static aember_status_t data_path(aember_call_t *call, const char *path) {
    (void)call;
    (void)path;
    return AEMBER_UNSUPPORTED;
}

static aember_status_t data_real_path(aember_call_t *call, const char *path, char **real) {
    (void)call;
    (void)path;
    if (real != NULL) {
        *real = NULL;
    }
    return AEMBER_UNSUPPORTED;
}

static aember_status_t data_environment(aember_call_t *call, char **json) {
    (void)call;
    if (json != NULL) {
        *json = NULL;
    }
    return AEMBER_UNSUPPORTED;
}

static aember_status_t data_find_executable(aember_call_t *call, const char *name, const char *const *also, char **path) {
    (void)call;
    (void)name;
    (void)also;
    if (path != NULL) {
        *path = NULL;
    }
    return AEMBER_UNSUPPORTED;
}

static aember_status_t data_run(aember_call_t *call, const aember_launch_t *launch, uint32_t timeout_ms, aember_run_result_t *result) {
    (void)call;
    (void)launch;
    (void)timeout_ms;
    (void)result;
    return AEMBER_UNSUPPORTED;
}

static aember_status_t data_spawn(aember_call_t *call, const aember_launch_t *launch, aember_process_t **process) {
    (void)call;
    (void)launch;
    if (process != NULL) {
        *process = NULL;
    }
    return AEMBER_UNSUPPORTED;
}

static aember_status_t data_process_next(aember_process_t *process, aember_process_event_t *event) {
    (void)process;
    (void)event;
    return AEMBER_UNSUPPORTED;
}

static void data_process_write(aember_process_t *process, const char *data, size_t length) {
    (void)process;
    (void)data;
    (void)length;
}

static void data_process(aember_process_t *process) {
    (void)process;
}

static void data_process_stop(aember_process_t *process, aember_stop_t how) {
    (void)process;
    (void)how;
}

static aember_status_t data_http_get(aember_call_t *call, const char *url, const char *accept, aember_http_response_t *response) {
    (void)call;
    (void)url;
    (void)accept;
    (void)response;
    return AEMBER_UNSUPPORTED;
}

static const char *data_node_type(aember_call_t *call, aember_node_t node) {
    (void)call;
    (void)node;
    return NULL;
}

static void data_node_range(aember_call_t *call, aember_node_t node, uint32_t *start, uint32_t *end) {
    (void)call;
    (void)node;
    if (start != NULL) {
        *start = 0;
    }
    if (end != NULL) {
        *end = 0;
    }
}

static uint32_t data_node_child_count(aember_call_t *call, aember_node_t node) {
    (void)call;
    (void)node;
    return 0;
}

static aember_node_t data_node_child(aember_call_t *call, aember_node_t node, uint32_t index) {
    (void)call;
    (void)index;
    return node;
}

static const char *data_node_field_name(aember_call_t *call, aember_node_t node, uint32_t index) {
    (void)call;
    (void)node;
    (void)index;
    return NULL;
}
