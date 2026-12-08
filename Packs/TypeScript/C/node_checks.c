/**
    @file node_checks.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Check for Updates and registry search for npm, pnpm and Yarn.
    @details
    The port of the Swift pack's NodePackageChecks.swift and
    NPMRegistrySearch.swift.

    - npm asks the registry (the project's .npmrc's, else the user's,
      else registry.npmjs.org) for each direct dependency's versions and
      matches them with the dependency's range; `npm audit --json` gives
      the advisories.
    - pnpm and Yarn ask the registries as npm does. `pnpm audit --json`
      and Yarn 1's `yarn audit --json` (a line of JSON per advisory)
      report in npm's older format (advisories with findings by version);
      Yarn 2+'s `yarn npm audit --all --recursive --json` gives a line per
      advisory with the versions in the tree.

    Searching asks the registry's /-/v1/search, and a package's versions
    its abbreviated metadata (the install-v1 document).
*/

#include "node_checks.h"
#include "node_backends.h"
#include "node_version.h"

#include <stdlib.h>
#include <string.h>

/// How long a package manager may run, in milliseconds
#define TOOL_TIMEOUT_MS 120000

/// The Accept header of a package's abbreviated metadata
#define ABBREVIATED_METADATA "application/vnd.npm.install-v1+json"

/// The problem line for packages whose versions couldn't be listed
#define FAILED_FORMAT "Couldn\xE2\x80\x99t list the versions of %s."

// MARK: - Text

/// @brief Whether a character is a space or a tab.
static bool is_blank(char c) {
    return c == ' ' || c == '\t';
}

/// @brief Whether a character ends a line.
static bool is_newline(char c) {
    return c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

/// @brief A copy of a stretch of text without blanks at its ends.
static char *trimmed(const char *start, size_t length, bool newlines) {
    const char *end = start + length;
    while (start < end && (is_blank(*start) || (newlines && is_newline(*start)))) {
        start++;
    }
    while (end > start && (is_blank(end[-1]) || (newlines && is_newline(end[-1])))) {
        end--;
    }
    return aember_copy(start, (size_t)(end - start));
}

/// @brief A copy of text in lowercase ASCII.
static char *lowercased(const char *text, size_t length) {
    char *copy = aember_copy(text, length);
    for (size_t index = 0; copy != NULL && index < length; index++) {
        if (copy[index] >= 'A' && copy[index] <= 'Z') {
            copy[index] = (char)(copy[index] - 'A' + 'a');
        }
    }
    return copy;
}

/// @brief The last component of a URL's path, as Foundation's
/// lastPathComponent gives it.
/// @return It, allocated
static char *url_last_component(const char *url) {
    const char *scheme = strstr(url, "://");
    const char *path = scheme != NULL ? strchr(scheme + 3, '/') : strchr(url, '/');
    if (path == NULL) {
        return aember_copy("", 0);
    }
    size_t length = strcspn(path, "?#");
    while (length > 1 && path[length - 1] == '/') {
        length--;
    }
    if (length == 1) {
        return aember_copy("/", 1);
    }
    const char *start = path + length;
    while (start > path && start[-1] != '/') {
        start--;
    }
    return aember_copy(start, (size_t)(path + length - start));
}

/// @brief Whether a value reads as an http or https URL: a scheme that
/// starts with "http", then a colon.
static bool is_http_url(const char *value) {
    size_t length = strcspn(value, ":");
    if (value[length] != ':' || length == 0 || value[0] < 'a' || value[0] > 'z') {
        return false;
    }
    for (size_t index = 0; index < length; index++) {
        char c = value[index];
        bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.';
        if (!allowed) {
            return false;
        }
    }
    for (const char *c = value; *c != '\0'; c++) {
        if (*c == ' ' || *c == '"' || *c == '<' || *c == '>' || *c == '\\') {
            return false;
        }
    }
    return aember_has_prefix(value, "http");
}

// MARK: - Registries

void node_registries_init(node_registries_t *registries) {
    registries->registry = aember_copy(NODE_DEFAULT_REGISTRY, strlen(NODE_DEFAULT_REGISTRY));
    aember_strings_init(&registries->scopes);
    aember_strings_init(&registries->urls);
    registries->failed = registries->registry == NULL;
}

void node_registries_free(node_registries_t *registries) {
    free(registries->registry);
    aember_strings_free(&registries->scopes);
    aember_strings_free(&registries->urls);
    registries->registry = NULL;
}

/// @brief Sets a scope's registry.
static void set_scope(node_registries_t *registries, char *scope, char *url) {
    for (size_t index = 0; index < registries->scopes.count; index++) {
        if (strcmp(registries->scopes.items[index], scope) == 0) {
            free(registries->urls.items[index]);
            registries->urls.items[index] = url;
            free(scope);
            return;
        }
    }
    aember_strings_add_owned(&registries->scopes, scope);
    aember_strings_add_owned(&registries->urls, url);
}

/// @brief Takes one .npmrc line.
static void read_line(node_registries_t *registries, const char *start, size_t length) {
    char *line = trimmed(start, length, false);
    const char *equals = line != NULL ? strchr(line, '=') : NULL;
    if (line == NULL || line[0] == '#' || line[0] == ';' || equals == NULL) {
        free(line);
        return;
    }
    char *key = trimmed(line, (size_t)(equals - line), false);
    char *value = trimmed(equals + 1, strlen(equals + 1), false);
    size_t value_length = value != NULL ? strlen(value) : 0;
    if (value_length >= 2 && value[0] == '"' && value[value_length - 1] == '"') {
        memmove(value, value + 1, value_length - 2);
        value_length -= 2;
        value[value_length] = '\0';
    }
    if (value_length > 0 && value[value_length - 1] == '/') {
        value[--value_length] = '\0';
    }
    if (key != NULL && value != NULL && is_http_url(value)) {
        size_t key_length = strlen(key);
        static const char suffix[] = ":registry";
        if (strcmp(key, "registry") == 0) {
            free(registries->registry);
            registries->registry = value;
            value = NULL;
        } else if (key[0] == '@' && key_length >= sizeof(suffix) - 1 && aember_has_suffix(key, suffix)) {
            char *scope = lowercased(key, key_length - (sizeof(suffix) - 1));
            if (scope == NULL) {
                registries->failed = true;
            } else {
                set_scope(registries, scope, value);
                value = NULL;
            }
        }
    }
    free(value);
    free(key);
    free(line);
}

void node_registries_read(node_registries_t *registries, const char *text) {
    const char *cursor = text;
    while (true) {
        size_t length = 0;
        while (cursor[length] != '\0' && !is_newline(cursor[length])) {
            length++;
        }
        read_line(registries, cursor, length);
        if (cursor[length] == '\0') {
            break;
        }
        cursor += length + 1;
    }
}

const char *node_registries_for(const node_registries_t *registries, const char *name) {
    const char *slash = name[0] == '@' ? strchr(name, '/') : NULL;
    if (slash == NULL) {
        return registries->registry;
    }
    char *scope = lowercased(name, (size_t)(slash - name));
    const char *found = registries->registry;
    for (size_t index = 0; scope != NULL && index < registries->scopes.count; index++) {
        if (strcmp(registries->scopes.items[index], scope) == 0) {
            found = registries->urls.items[index];
        }
    }
    free(scope);
    return found;
}

/// @brief The host's HOME, or NULL.
/// @return It, allocated
static char *home_folder(aember_call_t *call) {
    char *json = NULL;
    if (call->host->environment(call, &json) != AEMBER_OK || json == NULL) {
        return NULL;
    }
    aember_json_t *environment = aember_json_parse(json, strlen(json));
    call->host->release(json);
    const char *home = aember_json_get_string(environment, "HOME");
    char *copy = home != NULL && home[0] != '\0' ? aember_copy(home, strlen(home)) : NULL;
    aember_json_free(environment);
    return copy;
}

void node_registries_load(aember_call_t *call, const char *folder, node_registries_t *registries) {
    node_registries_init(registries);
    char *home = home_folder(call);
    char *paths[2] = {home != NULL ? aember_path_join(home, ".npmrc") : NULL, aember_path_join(folder, ".npmrc")};
    for (size_t index = 0; index < 2; index++) {
        char *text = paths[index] != NULL ? aember_read_file(call, paths[index], NULL) : NULL;
        if (text != NULL) {
            node_registries_read(registries, text);
        }
        free(text);
        free(paths[index]);
    }
    free(home);
}

// MARK: - Registry Answers

char *node_url_component(const char *text) {
    static const char hex[] = "0123456789ABCDEF";
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    for (const unsigned char *c = (const unsigned char *)text; *c != '\0'; c++) {
        bool allowed = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '.' || *c == '_' || *c == '~';
        if (allowed) {
            aember_buffer_append(&buffer, (const char *)c, 1);
        } else {
            char escaped[3] = {'%', hex[*c >> 4], hex[*c & 15]};
            aember_buffer_append(&buffer, escaped, 3);
        }
    }
    return aember_buffer_take(&buffer);
}

char *node_details_url(const char *registry, const char *name) {
    bool scoped = name[0] == '@';
    char *component = node_url_component(scoped ? name + 1 : name);
    char *url = component != NULL ? aember_format("%s/%s%s", registry, scoped ? "@" : "", component) : NULL;
    free(component);
    return url;
}

char *node_url_host(const char *url) {
    const char *scheme = strstr(url, "://");
    if (scheme == NULL) {
        return aember_copy(url, strlen(url));
    }
    const char *start = scheme + 3;
    size_t length = strcspn(start, "/?#");
    const char *at = memchr(start, '@', length);
    if (at != NULL) {
        length -= (size_t)(at + 1 - start);
        start = at + 1;
    }
    const char *colon = memchr(start, ':', length);
    return aember_copy(start, colon != NULL ? (size_t)(colon - start) : length);
}

bool node_write_search(aember_json_writer_t *writer, const aember_json_t *answer) {
    const aember_json_t *objects = aember_json_get(answer, "objects");
    if (aember_json_type(objects) != AEMBER_JSON_ARRAY) {
        return false;
    }
    for (size_t index = 0; index < aember_json_count(objects); index++) {
        if (aember_json_type(aember_json_at(objects, index)) != AEMBER_JSON_OBJECT) {
            return false;
        }
    }
    aember_json_begin_array(writer);
    for (size_t index = 0; index < aember_json_count(objects); index++) {
        const aember_json_t *package = aember_json_get(aember_json_at(objects, index), "package");
        const char *name = aember_json_get_string(package, "name");
        if (aember_json_type(package) != AEMBER_JSON_OBJECT || name == NULL) {
            continue;
        }
        const char *description = aember_json_get_string(package, "description");
        char *summary = description != NULL ? trimmed(description, strlen(description), true) : NULL;
        aember_json_begin_object(writer);
        aember_json_field_string(writer, "name", name);
        aember_json_field_string(writer, "location", name);
        aember_json_field_string(writer, "summary", summary);
        aember_json_field_string(writer, "latestVersion", aember_json_get_string(package, "version"));
        aember_json_end_object(writer);
        free(summary);
    }
    aember_json_end_array(writer);
    return true;
}

bool node_parse_versions(const aember_json_t *object, aember_strings_t *versions) {
    const aember_json_t *list = aember_json_get(object, "versions");
    if (aember_json_type(list) != AEMBER_JSON_OBJECT) {
        return false;
    }
    for (size_t index = 0; index < aember_json_count(list); index++) {
        aember_strings_add(versions, aember_json_key_at(list, index));
    }
    node_version_newest_first(versions);
    const char *latest = aember_json_get_string(aember_json_get(object, "dist-tags"), "latest");
    for (size_t index = 0; latest != NULL && index < versions->count; index++) {
        if (strcmp(versions->items[index], latest) == 0) {
            char *found = versions->items[index];
            memmove(&versions->items[1], &versions->items[0], index * sizeof(char *));
            versions->items[0] = found;
            break;
        }
    }
    return true;
}

/// @brief Why a fetch failed, for its reply.
typedef struct fetch_error {
    /// "offline", "status", "needsLogin", "unreadable", "canceled", or NULL
    const char *code;
    char *message;
    int status;
} fetch_error_t;

/// @brief Fetches a URL's JSON object through the host.
/// @param call The call
/// @param url The URL
/// @param accept The Accept header, or NULL for JSON
/// @param error Set when it fails
/// @return The object, or NULL with error set
static aember_json_t *fetch_object(aember_call_t *call, const char *url, const char *accept, fetch_error_t *error) {
    memset(error, 0, sizeof(*error));
    aember_http_response_t response;
    memset(&response, 0, sizeof(response));
    aember_status_t status = call->host->http_get(call, url, accept, &response);
    char *host = node_url_host(url);
    const char *name = host != NULL ? host : url;
    aember_json_t *object = NULL;
    if (status == AEMBER_CANCELED) {
        error->code = "canceled";
    } else if (status != AEMBER_OK) {
        error->code = "offline";
        error->message = aember_format("Couldn\xE2\x80\x99t reach %s.", name);
    } else if (response.status == 401 || response.status == 403) {
        error->code = "needsLogin";
        error->message = aember_format("%s needs a login; type the version.", name);
    } else if (response.status < 200 || response.status >= 300) {
        error->code = "status";
        error->status = response.status;
        error->message = aember_format("%s answered with error %d.", name, response.status);
    } else {
        object = aember_json_parse(response.body != NULL ? response.body : "", response.body != NULL ? response.body_length : 0);
        if (aember_json_type(object) != AEMBER_JSON_OBJECT) {
            aember_json_free(object);
            object = NULL;
            error->code = "unreadable";
            error->message = aember_format("Couldn\xE2\x80\x99t read the answer from %s.", name);
        }
    }
    call->host->release(response.body);
    free(host);
    return object;
}

/// @brief Replies a fetch's error, and frees it.
static aember_status_t reply_fetch_error(aember_call_t *call, fetch_error_t *error) {
    if (strcmp(error->code, "canceled") == 0) {
        free(error->message);
        return aember_reply_error(call, AEMBER_CANCELED, "canceled", NULL);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_field_string(&writer, "error", error->code);
    aember_json_field_string(&writer, "message", error->message != NULL ? error->message : "Out of memory.");
    if (strcmp(error->code, "status") == 0) {
        aember_json_field_integer(&writer, "status", error->status);
    }
    aember_json_end_object(&writer);
    free(error->message);
    return aember_json_reply(call, &writer, AEMBER_FAILED);
}

/// @brief Replies that the registry's answer didn't read.
static aember_status_t reply_unreadable_answer(aember_call_t *call, const char *url) {
    char *host = node_url_host(url);
    char *message = aember_format("Couldn\xE2\x80\x99t read the answer from %s.", host != NULL ? host : url);
    aember_status_t status = aember_reply_error(call, AEMBER_FAILED, "unreadable", message != NULL ? message : "Out of memory.");
    free(message);
    free(host);
    return status;
}

aember_status_t node_search(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *query = aember_json_get_string(input, "query");
    char *component = node_url_component(query != NULL ? query : "");
    char *url = component != NULL ? aember_format(NODE_DEFAULT_REGISTRY "/-/v1/search?size=25&text=%s", component) : NULL;
    free(component);
    aember_json_free(input);
    if (url == NULL) {
        return aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
    }
    fetch_error_t error;
    aember_json_t *answer = fetch_object(call, url, NULL, &error);
    if (answer == NULL) {
        free(url);
        return reply_fetch_error(call, &error);
    }
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "results");
    bool read = node_write_search(&writer, answer);
    aember_json_free(answer);
    if (!read) {
        aember_json_writer_free(&writer);
        aember_status_t status = reply_unreadable_answer(call, url);
        free(url);
        return status;
    }
    free(url);
    aember_json_key(&writer, "listDate");
    aember_json_null_value(&writer);
    aember_json_key(&writer, "listNotice");
    aember_json_null_value(&writer);
    aember_json_end_object(&writer);
    return aember_json_reply(call, &writer, AEMBER_OK);
}

/// @brief Fetches a package's versions from a registry.
/// @param call The call
/// @param registry The registry
/// @param name The package
/// @param versions Gets the versions, the latest tag first
/// @param error Set when it fails; its code is NULL when it didn't
/// @return true when the versions were read
static bool fetch_versions(aember_call_t *call, const char *registry, const char *name, aember_strings_t *versions, fetch_error_t *error, char **url_out) {
    char *url = node_details_url(registry, name);
    memset(error, 0, sizeof(*error));
    if (url == NULL) {
        error->code = "failed";
        return false;
    }
    aember_json_t *object = fetch_object(call, url, ABBREVIATED_METADATA, error);
    bool read = object != NULL && node_parse_versions(object, versions);
    aember_json_free(object);
    if (object != NULL && !read) {
        char *host = node_url_host(url);
        error->code = "unreadable";
        error->message = aember_format("Couldn\xE2\x80\x99t read the answer from %s.", host != NULL ? host : url);
        free(host);
    }
    if (url_out != NULL) {
        *url_out = url;
    } else {
        free(url);
    }
    return read;
}

aember_status_t node_search_details(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const aember_json_t *result = aember_json_get(input, "result");
    const char *location = aember_json_get_string(result, "location");
    aember_strings_t versions;
    aember_strings_init(&versions);
    fetch_error_t error;
    aember_status_t status;
    if (!fetch_versions(call, NODE_DEFAULT_REGISTRY, location != NULL ? location : "", &versions, &error, NULL)) {
        if (strcmp(error.code, "failed") == 0) {
            status = aember_reply_error(call, AEMBER_FAILED, "failed", "Out of memory.");
        } else {
            status = reply_fetch_error(call, &error);
        }
    } else {
        aember_json_writer_t writer;
        aember_json_writer_init(&writer);
        aember_json_begin_object(&writer);
        aember_json_key(&writer, "summary");
        aember_json_string_value(&writer, aember_json_get_string(result, "summary"));
        aember_json_field_strings(&writer, "versions", aember_strings_list(&versions));
        aember_json_field_strings(&writer, "products", NULL);
        aember_json_end_object(&writer);
        status = aember_json_reply(call, &writer, AEMBER_OK);
    }
    aember_strings_free(&versions);
    aember_json_free(input);
    return status;
}

// MARK: - The Graph's JSON

/// @brief A package of the graph, by id.
static const aember_json_t *graph_package(const aember_json_t *graph, const char *id) {
    const aember_json_t *packages = aember_json_get(graph, "packages");
    for (size_t index = 0; id != NULL && index < aember_json_count(packages); index++) {
        const aember_json_t *package = aember_json_at(packages, index);
        const char *package_id = aember_json_get_string(package, "id");
        if (package_id != NULL && strcmp(package_id, id) == 0) {
            return package;
        }
    }
    return NULL;
}

/// @brief The first direct dependency resolved to a package.
static const aember_json_t *dependency_of(const aember_json_t *graph, const char *id) {
    const aember_json_t *dependencies = aember_json_get(graph, "dependencies");
    for (size_t index = 0; index < aember_json_count(dependencies); index++) {
        const aember_json_t *dependency = aember_json_at(dependencies, index);
        const char *resolved = aember_json_get_string(dependency, "resolvedID");
        if (resolved != NULL && strcmp(resolved, id) == 0) {
            return dependency;
        }
    }
    return NULL;
}

void node_checked_packages(const aember_json_t *graph, aember_strings_t *ids) {
    const aember_json_t *dependencies = aember_json_get(graph, "dependencies");
    for (size_t index = 0; index < aember_json_count(dependencies); index++) {
        const aember_json_t *dependency = aember_json_at(dependencies, index);
        const aember_json_t *rule = aember_json_get(dependency, "rule");
        const char *type = aember_json_get_string(rule, "type");
        const char *value = aember_json_get_string(rule, "value");
        const aember_json_t *package = graph_package(graph, aember_json_get_string(dependency, "resolvedID"));
        const char *source = aember_json_get_string(aember_json_get(package, "source"), "type");
        if (type == NULL || strcmp(type, "requirement") != 0 || value == NULL || !node_range_is_valid(value) || package == NULL || source == NULL || strcmp(source, "registry") != 0) {
            continue;
        }
        aember_strings_add(ids, aember_json_get_string(package, "id"));
    }
}

// MARK: - Problems

char *node_tool_problem(const char *command, const char *message) {
    const char *cursor = message != NULL ? message : "";
    while (*cursor != '\0') {
        const char *end = cursor;
        while (*end != '\0' && !is_newline(*end)) {
            end++;
        }
        for (const char *c = cursor; c < end; c++) {
            if (!is_blank(*c)) {
                return aember_copy(cursor, (size_t)(end - cursor));
            }
        }
        cursor = *end != '\0' ? end + 1 : end;
    }
    return aember_format("%s failed", command);
}

char *node_english_list(const aember_strings_t *names) {
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    for (size_t index = 0; index < names->count; index++) {
        if (index > 0) {
            if (names->count == 2) {
                aember_buffer_append_string(&buffer, " and ");
            } else {
                aember_buffer_append_string(&buffer, index + 1 == names->count ? ", and " : ", ");
            }
        }
        aember_buffer_append_string(&buffer, names->items[index]);
    }
    return aember_buffer_take(&buffer);
}

// MARK: - Audits

/// @brief Writes one advisory.
static void write_advisory(aember_json_writer_t *writer, const aember_json_t *package, const char *identifier, const char *title, const char *severity, const char *url) {
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "packageID", aember_json_get_string(package, "id"));
    aember_json_field_string(writer, "version", aember_json_get_string(package, "version"));
    aember_json_field_string(writer, "identifier", identifier);
    aember_json_field_string(writer, "title", title != NULL ? title : identifier);
    aember_json_field_string(writer, "severity", severity);
    aember_json_field_string(writer, "url", url);
    aember_json_end_object(writer);
}

/// @brief A value as Swift's "\(value)" shows it: a string as it is, an
/// integer in digits.
/// @return It, allocated, or NULL for a value that is neither
static char *described(const aember_json_t *value) {
    if (aember_json_type(value) == AEMBER_JSON_STRING) {
        return aember_copy(aember_json_string(value), aember_json_string_length(value));
    }
    if (aember_json_type(value) == AEMBER_JSON_NUMBER) {
        double number = aember_json_number(value, 0);
        int64_t integer = aember_json_integer(value, 0);
        if ((double)integer == number) {
            return aember_format("%lld", (long long)integer);
        }
        return aember_format("%g", number);
    }
    if (aember_json_type(value) == AEMBER_JSON_BOOL) {
        return aember_format("%d", aember_json_bool(value, false) ? 1 : 0);
    }
    return NULL;
}

/// @brief An advisory's identifier: the given one, else its URL's last
/// component, else its number, else a fallback.
/// @return It, allocated
static char *advisory_identifier(const char *given, const char *url, const aember_json_t *number, const char *fallback) {
    if (given != NULL) {
        return aember_copy(given, strlen(given));
    }
    if (url != NULL) {
        return url_last_component(url);
    }
    char *text = described(number);
    return text != NULL ? text : aember_copy(fallback, strlen(fallback));
}

/// @brief Whether a version is among the strings of a JSON list, or the
/// list has none.
static bool version_listed(const aember_strings_t *versions, const aember_json_t *package) {
    if (versions->count == 0) {
        return true;
    }
    const char *version = aember_json_get_string(package, "version");
    return version != NULL && aember_strings_contains(versions, version);
}

void node_write_npm_audit(aember_json_writer_t *writer, const aember_json_t *report, const aember_json_t *graph) {
    const aember_json_t *vulnerabilities = aember_json_get(report, "vulnerabilities");
    if (aember_json_type(vulnerabilities) != AEMBER_JSON_OBJECT) {
        return;
    }
    aember_strings_t names;
    aember_strings_init(&names);
    node_sorted_keys(vulnerabilities, &names);
    const aember_json_t *packages = aember_json_get(graph, "packages");
    for (size_t index = 0; index < names.count; index++) {
        const char *name = names.items[index];
        const aember_json_t *entry = aember_json_get(vulnerabilities, name);
        if (aember_json_type(entry) != AEMBER_JSON_OBJECT) {
            continue;
        }
        aember_strings_t nodes;
        aember_strings_init(&nodes);
        const aember_json_t *listed = aember_json_get(entry, "nodes");
        bool all_strings = aember_json_type(listed) == AEMBER_JSON_ARRAY;
        for (size_t node = 0; all_strings && node < aember_json_count(listed); node++) {
            all_strings = aember_json_type(aember_json_at(listed, node)) == AEMBER_JSON_STRING;
        }
        if (all_strings) {
            for (size_t node = 0; node < aember_json_count(listed); node++) {
                aember_strings_add(&nodes, aember_json_string(aember_json_at(listed, node)));
            }
        } else {
            for (size_t package = 0; package < aember_json_count(packages); package++) {
                const char *package_name = aember_json_get_string(aember_json_at(packages, package), "name");
                if (package_name != NULL && strcmp(package_name, name) == 0) {
                    aember_strings_add(&nodes, aember_json_get_string(aember_json_at(packages, package), "id"));
                }
            }
        }
        const aember_json_t *via = aember_json_get(entry, "via");
        for (size_t node = 0; node < nodes.count; node++) {
            const aember_json_t *package = graph_package(graph, nodes.items[node]);
            if (package == NULL) {
                continue;
            }
            for (size_t item = 0; aember_json_type(via) == AEMBER_JSON_ARRAY && item < aember_json_count(via); item++) {
                const aember_json_t *advisory = aember_json_at(via, item);
                if (aember_json_type(advisory) != AEMBER_JSON_OBJECT) {
                    continue;
                }
                const char *url = aember_json_get_string(advisory, "url");
                char *identifier = advisory_identifier(NULL, url, aember_json_get(advisory, "source"), name);
                write_advisory(writer, package, identifier, aember_json_get_string(advisory, "title"), aember_json_get_string(advisory, "severity"), url);
                free(identifier);
            }
        }
        aember_strings_free(&nodes);
    }
    aember_strings_free(&names);
}

void node_write_legacy_advisories(aember_json_writer_t *writer, const aember_json_t *const *advisories, size_t count, const aember_json_t *graph) {
    const aember_json_t *packages = aember_json_get(graph, "packages");
    for (size_t index = 0; index < count; index++) {
        const aember_json_t *advisory = advisories[index];
        const char *module = aember_json_get_string(advisory, "module_name");
        if (module == NULL) {
            continue;
        }
        aember_strings_t versions;
        aember_strings_init(&versions);
        const aember_json_t *findings = aember_json_get(advisory, "findings");
        for (size_t finding = 0; aember_json_type(findings) == AEMBER_JSON_ARRAY && finding < aember_json_count(findings); finding++) {
            const char *version = aember_json_get_string(aember_json_at(findings, finding), "version");
            if (version != NULL && !aember_strings_contains(&versions, version)) {
                aember_strings_add(&versions, version);
            }
        }
        const char *url = aember_json_get_string(advisory, "url");
        char *identifier = advisory_identifier(aember_json_get_string(advisory, "github_advisory_id"), url, aember_json_get(advisory, "id"), module);
        for (size_t item = 0; item < aember_json_count(packages); item++) {
            const aember_json_t *package = aember_json_at(packages, item);
            const char *name = aember_json_get_string(package, "name");
            if (name == NULL || strcmp(name, module) != 0 || !version_listed(&versions, package)) {
                continue;
            }
            write_advisory(writer, package, identifier, aember_json_get_string(advisory, "title"), aember_json_get_string(advisory, "severity"), url);
        }
        free(identifier);
        aember_strings_free(&versions);
    }
}

bool node_write_pnpm_audit(aember_json_writer_t *writer, const aember_json_t *report, const aember_json_t *graph) {
    const aember_json_t *advisories = aember_json_get(report, "advisories");
    if (aember_json_type(advisories) != AEMBER_JSON_OBJECT) {
        return false;
    }
    aember_strings_t keys;
    aember_strings_init(&keys);
    node_sorted_keys(advisories, &keys);
    const aember_json_t **sorted = keys.count > 0 ? calloc(keys.count, sizeof(aember_json_t *)) : NULL;
    size_t count = 0;
    for (size_t index = 0; sorted != NULL && index < keys.count; index++) {
        const aember_json_t *advisory = aember_json_get(advisories, keys.items[index]);
        if (aember_json_type(advisory) == AEMBER_JSON_OBJECT) {
            sorted[count++] = advisory;
        }
    }
    node_write_legacy_advisories(writer, sorted, count, graph);
    free(sorted);
    aember_strings_free(&keys);
    return true;
}

/// @brief The JSON objects on an output's lines.
/// @param output The output
/// @param length Its length
/// @param count Set to how many
/// @return The objects, each to free, in an array to free
static aember_json_t **json_lines(const char *output, size_t length, size_t *count) {
    *count = 0;
    aember_json_t **lines = NULL;
    size_t start = 0;
    while (start < length) {
        size_t end = start;
        while (end < length && !is_newline(output[end])) {
            end++;
        }
        if (end > start) {
            aember_json_t *line = aember_json_parse(output + start, end - start);
            if (aember_json_type(line) == AEMBER_JSON_OBJECT) {
                aember_json_t **grown = realloc(lines, (*count + 1) * sizeof(aember_json_t *));
                if (grown != NULL) {
                    lines = grown;
                    lines[(*count)++] = line;
                    line = NULL;
                }
            }
            aember_json_free(line);
        }
        start = end + 1;
    }
    return lines;
}

/// @brief Writes Yarn 2+'s advisories, a line each.
static void write_modern_yarn_audit(aember_json_writer_t *writer, aember_json_t *const *lines, size_t count, const aember_json_t *graph) {
    const aember_json_t *packages = aember_json_get(graph, "packages");
    for (size_t index = 0; index < count; index++) {
        const char *name = aember_json_get_string(lines[index], "value");
        const aember_json_t *details = aember_json_get(lines[index], "children");
        if (name == NULL || aember_json_type(details) != AEMBER_JSON_OBJECT) {
            continue;
        }
        aember_strings_t versions;
        aember_strings_init(&versions);
        const aember_json_t *tree = aember_json_get(details, "Tree Versions");
        bool all_strings = aember_json_type(tree) == AEMBER_JSON_ARRAY;
        for (size_t item = 0; all_strings && item < aember_json_count(tree); item++) {
            all_strings = aember_json_type(aember_json_at(tree, item)) == AEMBER_JSON_STRING;
        }
        for (size_t item = 0; all_strings && item < aember_json_count(tree); item++) {
            const char *version = aember_json_string(aember_json_at(tree, item));
            if (!aember_strings_contains(&versions, version)) {
                aember_strings_add(&versions, version);
            }
        }
        const char *url = aember_json_get_string(details, "URL");
        char *identifier = advisory_identifier(NULL, url, aember_json_get(details, "ID"), name);
        for (size_t item = 0; item < aember_json_count(packages); item++) {
            const aember_json_t *package = aember_json_at(packages, item);
            const char *package_name = aember_json_get_string(package, "name");
            if (package_name == NULL || strcmp(package_name, name) != 0 || !version_listed(&versions, package)) {
                continue;
            }
            write_advisory(writer, package, identifier, aember_json_get_string(details, "Issue"), aember_json_get_string(details, "Severity"), url);
        }
        free(identifier);
        aember_strings_free(&versions);
    }
}

bool node_write_yarn_audit(aember_json_writer_t *writer, const char *output, size_t length, int status, bool modern, const aember_json_t *graph) {
    size_t count = 0;
    aember_json_t **lines = json_lines(output, length, &count);
    bool report = true;
    if (count == 0) {
        report = status == 0;
    } else if (modern) {
        write_modern_yarn_audit(writer, lines, count, graph);
    } else {
        const aember_json_t **advisories = calloc(count, sizeof(aember_json_t *));
        size_t found = 0;
        bool summary = false;
        for (size_t index = 0; advisories != NULL && index < count; index++) {
            const char *type = aember_json_get_string(lines[index], "type");
            if (type != NULL && strcmp(type, "auditSummary") == 0) {
                summary = true;
            }
            if (type == NULL || strcmp(type, "auditAdvisory") != 0) {
                continue;
            }
            const aember_json_t *advisory = aember_json_get(aember_json_get(lines[index], "data"), "advisory");
            if (aember_json_type(advisory) == AEMBER_JSON_OBJECT) {
                advisories[found++] = advisory;
            }
        }
        // Yarn 1 always ends with its summary; an error line alone isn't
        // a report
        report = advisories != NULL && (found > 0 || summary);
        if (report) {
            node_write_legacy_advisories(writer, advisories, found, graph);
        }
        free(advisories);
    }
    for (size_t index = 0; index < count; index++) {
        aember_json_free(lines[index]);
    }
    free(lines);
    return report;
}

// MARK: - Running the Audit

/// @brief What a tool printed and how it exited.
typedef struct tool_output {
    int status;
    char *output;
    size_t output_length;
    char *error_text;
} tool_output_t;

/// @brief The folders package managers install into, past the PATH.
static const char *const tool_directories[] = {"~/.cargo/bin", "~/.volta/bin", "~/.bun/bin", NULL};

/// @brief Runs a package manager in a folder, with its own folder first on
/// the PATH, for at most two minutes.
/// @param call The call
/// @param tool The tool's name
/// @param arguments Its arguments, NULL-ended
/// @param folder The folder it runs in
/// @param result Set to what it printed and how it exited
/// @param problem Set to toolMissing's or timedOut's message when it
/// didn't run to its end
/// @return AEMBER_OK, AEMBER_CANCELED, or AEMBER_FAILED with problem set
static aember_status_t run_tool(aember_call_t *call, const char *tool, const char *const *arguments, const char *folder, tool_output_t *result, char **problem) {
    const aember_host_t *host = call->host;
    memset(result, 0, sizeof(*result));
    *problem = NULL;
    char *path = NULL;
    if (host->find_executable(call, tool, tool_directories, &path) != AEMBER_OK || path == NULL) {
        *problem = aember_format("%s not found", tool);
        return AEMBER_FAILED;
    }
    char *tool_folder = node_folder_of(path);
    const char *path_prefix[] = {tool_folder, NULL};
    aember_launch_t launch = {
        .executable = path,
        .arguments = arguments,
        .directory = folder,
        .path_prefix = tool_folder != NULL && tool_folder[0] != '\0' ? path_prefix : NULL,
        .error_output = AEMBER_ERROR_SEPARATE,
    };
    aember_run_result_t run;
    memset(&run, 0, sizeof(run));
    aember_status_t status = host->run(call, &launch, TOOL_TIMEOUT_MS, &run);
    host->release(path);
    free(tool_folder);
    if (status == AEMBER_OK) {
        result->status = run.status;
        result->output_length = run.output != NULL ? run.output_length : 0;
        result->output = aember_copy(run.output != NULL ? run.output : "", result->output_length);
        result->error_text = aember_copy(run.error_output != NULL ? run.error_output : "", run.error_output != NULL ? run.error_output_length : 0);
    }
    host->release(run.output);
    host->release(run.error_output);
    if (status == AEMBER_OK) {
        if (result->output == NULL || result->error_text == NULL) {
            free(result->output);
            free(result->error_text);
            memset(result, 0, sizeof(*result));
            *problem = aember_format("%s failed", tool);
            return AEMBER_FAILED;
        }
        return AEMBER_OK;
    }
    if (status == AEMBER_CANCELED) {
        return AEMBER_CANCELED;
    }
    if (status == AEMBER_TIMED_OUT) {
        aember_buffer_t command;
        aember_buffer_init(&command);
        aember_buffer_append_string(&command, tool);
        for (size_t index = 0; arguments != NULL && arguments[index] != NULL; index++) {
            aember_buffer_append_string(&command, " ");
            aember_buffer_append_string(&command, arguments[index]);
        }
        char *text = aember_buffer_take(&command);
        *problem = aember_format("%s took too long", text != NULL ? text : tool);
        free(text);
    } else {
        *problem = aember_format("%s not found", tool);
    }
    return AEMBER_FAILED;
}

/// @brief Runs a check's audit and writes its advisories.
/// @param call The call
/// @param audit Which audit
/// @param folder The manifest's folder
/// @param graph The graph's JSON
/// @param writer Gets advisory objects, in an array already begun
/// @param problems Gets why there are none when it failed
/// @return AEMBER_OK, or AEMBER_CANCELED
static aember_status_t run_audit(aember_call_t *call, node_audit_t audit, const char *folder, const aember_json_t *graph, aember_json_writer_t *writer, aember_strings_t *problems) {
    static const char *const npm_arguments[] = {"audit", "--json", NULL};
    const char *tool = audit == NODE_AUDIT_NPM ? "npm" : (audit == NODE_AUDIT_PNPM ? "pnpm" : "yarn");
    const char *const *arguments = audit == NODE_AUDIT_YARN_MODERN || audit == NODE_AUDIT_YARN_CLASSIC ? yarn_audit_arguments(audit == NODE_AUDIT_YARN_MODERN) : npm_arguments;
    tool_output_t output;
    char *problem = NULL;
    aember_status_t status = run_tool(call, tool, arguments, folder, &output, &problem);
    if (status == AEMBER_CANCELED) {
        return AEMBER_CANCELED;
    }
    if (status != AEMBER_OK) {
        aember_strings_add_owned(problems, problem);
        return AEMBER_OK;
    }
    aember_buffer_t command;
    aember_buffer_init(&command);
    aember_buffer_append_string(&command, tool);
    for (size_t index = 0; arguments[index] != NULL; index++) {
        aember_buffer_append_string(&command, " ");
        aember_buffer_append_string(&command, arguments[index]);
    }
    char *command_line = aember_buffer_take(&command);
    const char *line = command_line != NULL ? command_line : tool;
    if (audit == NODE_AUDIT_YARN_CLASSIC || audit == NODE_AUDIT_YARN_MODERN) {
        if (!node_write_yarn_audit(writer, output.output, output.output_length, output.status, audit == NODE_AUDIT_YARN_MODERN, graph)) {
            aember_strings_add_owned(problems, node_tool_problem(line, output.error_text));
        }
    } else {
        aember_json_t *report = aember_json_parse(output.output, output.output_length);
        const aember_json_t *error = aember_json_get(report, "error");
        if (aember_json_type(report) != AEMBER_JSON_OBJECT) {
            aember_strings_add_owned(problems, node_tool_problem(line, output.error_text));
        } else if (aember_json_type(error) == AEMBER_JSON_OBJECT) {
            const char *message = aember_json_get_string(error, audit == NODE_AUDIT_NPM ? "summary" : "message");
            if (message == NULL) {
                message = aember_json_get_string(error, "code");
            }
            aember_strings_add_owned(problems, node_tool_problem(line, message != NULL ? message : ""));
        } else if (audit == NODE_AUDIT_NPM) {
            node_write_npm_audit(writer, report, graph);
        } else if (!node_write_pnpm_audit(writer, report, graph)) {
            aember_strings_add_owned(problems, node_tool_problem(line, output.error_text));
        }
        aember_json_free(report);
    }
    free(command_line);
    free(output.output);
    free(output.error_text);
    return AEMBER_OK;
}

// MARK: - The Check

/// @brief Orders strings byte by byte, for qsort.
static int compare_strings(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/// @brief Writes an update.
static void write_update(aember_json_writer_t *writer, const char *id, const char *current, const node_update_t *update) {
    aember_json_begin_object(writer);
    aember_json_field_string(writer, "packageID", id);
    aember_json_field_string(writer, "current", current);
    aember_json_field_string(writer, "compatible", update->compatible);
    aember_json_field_string(writer, "latest", update->latest);
    aember_json_end_object(writer);
}

aember_status_t node_check(aember_call_t *call, node_audit_t audit) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *manifest = aember_json_get_string(input, "manifest");
    const aember_json_t *graph = aember_json_get(input, "graph");
    char *folder = manifest != NULL ? node_folder_of(manifest) : aember_copy(".", 1);
    node_registries_t registries;
    node_registries_load(call, folder != NULL ? folder : ".", &registries);
    aember_strings_t ids;
    aember_strings_t failed;
    aember_strings_t problems;
    aember_strings_init(&ids);
    aember_strings_init(&failed);
    aember_strings_init(&problems);
    node_checked_packages(graph, &ids);
    aember_json_writer_t writer;
    aember_json_writer_init(&writer);
    aember_json_begin_object(&writer);
    aember_json_key(&writer, "updates");
    aember_json_begin_array(&writer);
    bool canceled = false;
    for (size_t index = 0; !canceled && index < ids.count; index++) {
        const aember_json_t *package = graph_package(graph, ids.items[index]);
        const char *current = aember_json_get_string(package, "version");
        const char *package_name = aember_json_get_string(package, "name");
        if (current == NULL) {
            continue;
        }
        const aember_json_t *dependency = dependency_of(graph, ids.items[index]);
        const char *name = aember_json_get_string(dependency, "name");
        if (name == NULL) {
            name = package_name != NULL ? package_name : "";
        }
        aember_strings_t versions;
        aember_strings_init(&versions);
        fetch_error_t error;
        if (fetch_versions(call, node_registries_for(&registries, name), name, &versions, &error, NULL)) {
            const aember_json_t *rule = aember_json_get(dependency, "rule");
            node_update_t update;
            const char *latest = versions.count > 0 ? versions.items[0] : NULL;
            if (node_update_from(current, &versions, latest, aember_json_type(rule) == AEMBER_JSON_OBJECT ? rule : NULL, &update)) {
                write_update(&writer, ids.items[index], current, &update);
                free(update.compatible);
                free(update.latest);
            }
        } else if (error.code != NULL && strcmp(error.code, "canceled") == 0) {
            canceled = true;
        } else {
            aember_strings_add(&failed, package_name != NULL ? package_name : name);
        }
        free(error.message);
        aember_strings_free(&versions);
    }
    aember_json_end_array(&writer);
    if (failed.count > 0) {
        qsort(failed.items, failed.count, sizeof(char *), compare_strings);
        char *list = node_english_list(&failed);
        aember_strings_add_owned(&problems, aember_format(FAILED_FORMAT, list != NULL ? list : ""));
        free(list);
    }
    aember_json_key(&writer, "advisories");
    aember_json_begin_array(&writer);
    if (!canceled && run_audit(call, audit, folder != NULL ? folder : ".", graph, &writer, &problems) == AEMBER_CANCELED) {
        canceled = true;
    }
    aember_json_end_array(&writer);
    aember_json_field_strings(&writer, "problems", aember_strings_list(&problems));
    aember_json_end_object(&writer);
    aember_status_t status;
    if (canceled) {
        aember_json_writer_free(&writer);
        status = aember_reply_error(call, AEMBER_CANCELED, "canceled", NULL);
    } else {
        status = aember_json_reply(call, &writer, AEMBER_OK);
    }
    aember_strings_free(&problems);
    aember_strings_free(&failed);
    aember_strings_free(&ids);
    node_registries_free(&registries);
    free(folder);
    aember_json_free(input);
    return status;
}

aember_status_t npm_check(aember_call_t *call) {
    return node_check(call, NODE_AUDIT_NPM);
}

aember_status_t pnpm_check(aember_call_t *call) {
    return node_check(call, NODE_AUDIT_PNPM);
}

aember_status_t yarn_check(aember_call_t *call) {
    aember_json_t *input = aember_json_parse_input(call);
    const char *manifest = aember_json_get_string(input, "manifest");
    char *folder = manifest != NULL ? node_folder_of(manifest) : NULL;
    bool modern = folder != NULL && yarn_is_modern(call, folder);
    free(folder);
    aember_json_free(input);
    return node_check(call, modern ? NODE_AUDIT_YARN_MODERN : NODE_AUDIT_YARN_CLASSIC);
}
