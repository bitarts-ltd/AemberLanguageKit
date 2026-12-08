/**
    @file swift_common.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief What the Swift pack's files share: text, paths, URLs, SHA-256,
    and the versions package managers order.
    @details
    Plain C for the Foundation the Swift pack used (CharacterSet,
    URL, ListFormatter, CryptoKit's SHA256) and for AemberLanguageKit's
    PackageVersion and VersionRule.allows. See swift_common.h.
*/

#include "swift_common.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// MARK: - Text

/// @brief Whether a byte is ASCII white space.
/// @param c The byte
/// @return true for space, tab, line feed, carriage return, vertical tab
/// and form feed
bool sw_is_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

/// @brief The length of a space of CharacterSet.whitespaces at text.
/// @param text The text
/// @param length The bytes left
/// @return The space's length in bytes, or 0
size_t sw_whitespace_length(const char *text, size_t length) {
    const unsigned char *bytes = (const unsigned char *)text;
    if (length == 0) {
        return 0;
    }
    if (bytes[0] == ' ' || bytes[0] == '\t') {
        return 1;
    }
    // U+00A0
    if (length >= 2 && bytes[0] == 0xC2 && bytes[1] == 0xA0) {
        return 2;
    }
    if (length >= 3) {
        // U+1680
        if (bytes[0] == 0xE1 && bytes[1] == 0x9A && bytes[2] == 0x80) {
            return 3;
        }
        // U+2000 to U+200A, U+202F, U+205F
        if (bytes[0] == 0xE2 && bytes[1] == 0x80 && (bytes[2] <= 0x8A || bytes[2] == 0xAF)) {
            return 3;
        }
        if (bytes[0] == 0xE2 && bytes[1] == 0x81 && bytes[2] == 0x9F) {
            return 3;
        }
        // U+3000
        if (bytes[0] == 0xE3 && bytes[1] == 0x80 && bytes[2] == 0x80) {
            return 3;
        }
    }
    return 0;
}

/// @brief The length of a line break at text, or 0.
/// @param text The text
/// @param length The bytes left
/// @return The break's length in bytes
static size_t newline_length(const char *text, size_t length) {
    const unsigned char *bytes = (const unsigned char *)text;
    if (length == 0) {
        return 0;
    }
    if (bytes[0] == '\n' || bytes[0] == '\r' || bytes[0] == '\v' || bytes[0] == '\f') {
        return 1;
    }
    // U+0085
    if (length >= 2 && bytes[0] == 0xC2 && bytes[1] == 0x85) {
        return 2;
    }
    // U+2028, U+2029
    if (length >= 3 && bytes[0] == 0xE2 && bytes[1] == 0x80 && (bytes[2] == 0xA8 || bytes[2] == 0xA9)) {
        return 3;
    }
    return 0;
}

/// @brief The length of a space, or a line break when asked, ending just
/// before end.
/// @param text The text's start
/// @param end Where the space would end
/// @param newlines Whether line breaks count
/// @return Its length, or 0
static size_t trailing_space_length(const char *text, size_t end, bool newlines) {
    for (size_t size = 1; size <= 3 && size <= end; size++) {
        const char *start = text + end - size;
        size_t found = sw_whitespace_length(start, size);
        if (found == 0 && newlines) {
            found = newline_length(start, size);
        }
        if (found == size) {
            return size;
        }
    }
    return 0;
}

char *sw_trim(const char *text, size_t length, bool newlines) {
    size_t start = 0;
    while (start < length) {
        size_t size = sw_whitespace_length(text + start, length - start);
        if (size == 0 && newlines) {
            size = newline_length(text + start, length - start);
        }
        if (size == 0) {
            break;
        }
        start += size;
    }
    size_t end = length;
    while (end > start) {
        size_t size = trailing_space_length(text, end, newlines);
        if (size == 0 || end - size < start) {
            break;
        }
        end -= size;
    }
    return aember_copy(text + start, end - start);
}

char *sw_lowercase(const char *text) {
    char *copy = aember_copy(text, strlen(text));
    if (copy != NULL) {
        for (char *c = copy; *c != '\0'; c++) {
            if (*c >= 'A' && *c <= 'Z') {
                *c = (char)(*c - 'A' + 'a');
            }
        }
    }
    return copy;
}

bool sw_contains(const char *text, const char *part) {
    return text != NULL && part != NULL && strstr(text, part) != NULL;
}

bool sw_same(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return a == b;
    }
    return strcmp(a, b) == 0;
}

bool sw_parse_int(const char *text, size_t length, long long *value) {
    size_t index = 0;
    bool negative = false;
    if (length > 0 && (text[0] == '+' || text[0] == '-')) {
        negative = text[0] == '-';
        index = 1;
    }
    if (index == length) {
        return false;
    }
    long long result = 0;
    for (; index < length; index++) {
        if (text[index] < '0' || text[index] > '9') {
            return false;
        }
        int digit = text[index] - '0';
        if (result > (LLONG_MAX - digit) / 10) {
            return false;
        }
        result = result * 10 + digit;
    }
    *value = negative ? -result : result;
    return true;
}

bool sw_parse_double(const char *text, size_t length, double *value) {
    if (length == 0 || length > 63 || sw_is_space((unsigned char)text[0])) {
        return false;
    }
    char copy[64];
    memcpy(copy, text, length);
    copy[length] = '\0';
    // strtod reads hexadecimal and the locale's separator; Double()
    // takes decimal only, so keep to digits, signs, dots and exponents
    for (size_t index = 0; index < length; index++) {
        char c = copy[index];
        if (!((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E')) {
            return false;
        }
    }
    char *end = NULL;
    errno = 0;
    double result = strtod(copy, &end);
    if (end != copy + length || errno == ERANGE) {
        return false;
    }
    *value = result;
    return true;
}

/// @brief Merges two sorted runs of items, stably.
static void merge_runs(char **items, char **scratch, size_t start, size_t middle, size_t end, int (*compare)(const char *, const char *, void *), void *context) {
    size_t left = start;
    size_t right = middle;
    size_t out = start;
    while (left < middle && right < end) {
        if (compare(items[right], items[left], context) < 0) {
            scratch[out++] = items[right++];
        } else {
            scratch[out++] = items[left++];
        }
    }
    while (left < middle) {
        scratch[out++] = items[left++];
    }
    while (right < end) {
        scratch[out++] = items[right++];
    }
    memcpy(items + start, scratch + start, (end - start) * sizeof(char *));
}

void sw_sort(char **items, size_t count, int (*compare)(const char *, const char *, void *), void *context) {
    if (count < 2) {
        return;
    }
    char **scratch = malloc(count * sizeof(char *));
    if (scratch == NULL) {
        // Insertion sort needs no memory, and is stable
        for (size_t i = 1; i < count; i++) {
            char *item = items[i];
            size_t j = i;
            while (j > 0 && compare(item, items[j - 1], context) < 0) {
                items[j] = items[j - 1];
                j--;
            }
            items[j] = item;
        }
        return;
    }
    for (size_t width = 1; width < count; width *= 2) {
        for (size_t start = 0; start + width < count; start += 2 * width) {
            size_t end = start + 2 * width < count ? start + 2 * width : count;
            merge_runs(items, scratch, start, start + width, end, compare, context);
        }
    }
    free(scratch);
}

int sw_compare_text(const char *a, const char *b, void *context) {
    (void)context;
    return strcmp(a, b);
}

char *sw_english_list(const char *const *names, size_t count) {
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    for (size_t index = 0; index < count; index++) {
        if (index > 0) {
            if (count == 2) {
                aember_buffer_append_string(&buffer, " and ");
            } else if (index == count - 1) {
                aember_buffer_append_string(&buffer, ", and ");
            } else {
                aember_buffer_append_string(&buffer, ", ");
            }
        }
        aember_buffer_append_string(&buffer, names[index]);
    }
    return aember_buffer_take(&buffer);
}

// MARK: - Paths

char *sw_standardize_path(const char *path) {
    size_t length = strlen(path);
    bool absolute = length > 0 && path[0] == '/';
    // Components kept, as offsets and lengths into path
    size_t *starts = malloc((length / 2 + 2) * sizeof(size_t));
    size_t *lengths = malloc((length / 2 + 2) * sizeof(size_t));
    if (starts == NULL || lengths == NULL) {
        free(starts);
        free(lengths);
        return NULL;
    }
    size_t count = 0;
    size_t index = 0;
    while (index < length) {
        while (index < length && path[index] == '/') {
            index++;
        }
        size_t start = index;
        while (index < length && path[index] != '/') {
            index++;
        }
        size_t size = index - start;
        if (size == 0 || (size == 1 && path[start] == '.')) {
            continue;
        }
        if (size == 2 && path[start] == '.' && path[start + 1] == '.') {
            if (count > 0 && !(lengths[count - 1] == 2 && path[starts[count - 1]] == '.' && path[starts[count - 1] + 1] == '.')) {
                count--;
                continue;
            }
            if (absolute) {
                continue;
            }
        }
        starts[count] = start;
        lengths[count] = size;
        count++;
    }
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    if (absolute) {
        aember_buffer_append_string(&buffer, "/");
    }
    for (size_t i = 0; i < count; i++) {
        if (i > 0) {
            aember_buffer_append_string(&buffer, "/");
        }
        aember_buffer_append(&buffer, path + starts[i], lengths[i]);
    }
    free(starts);
    free(lengths);
    return aember_buffer_take(&buffer);
}

char *sw_last_component(const char *path) {
    size_t end = strlen(path);
    while (end > 1 && path[end - 1] == '/') {
        end--;
    }
    if (end == 1 && path[0] == '/') {
        return aember_copy("/", 1);
    }
    size_t start = end;
    while (start > 0 && path[start - 1] != '/') {
        start--;
    }
    return aember_copy(path + start, end - start);
}

const char *sw_path_extension(const char *name) {
    const char *dot = strrchr(name, '.');
    const char *slash = strrchr(name, '/');
    if (dot == NULL || dot == name || (slash != NULL && dot < slash) || dot[1] == '\0') {
        return "";
    }
    return dot + 1;
}

char *sw_delete_extension(const char *name) {
    const char *extension = sw_path_extension(name);
    if (extension[0] == '\0') {
        return aember_copy(name, strlen(name));
    }
    return aember_copy(name, (size_t)(extension - 1 - name));
}

char *sw_parent_folder(const char *path) {
    size_t end = strlen(path);
    while (end > 1 && path[end - 1] == '/') {
        end--;
    }
    while (end > 0 && path[end - 1] != '/') {
        end--;
    }
    while (end > 1 && path[end - 1] == '/') {
        end--;
    }
    if (end == 0) {
        return aember_copy(".", 1);
    }
    return aember_copy(path, end);
}

// MARK: - URLs

char *sw_url_host(const char *url) {
    const char *scheme_end = strstr(url, "://");
    if (scheme_end == NULL) {
        return NULL;
    }
    const char *start = scheme_end + 3;
    const char *end = start;
    while (*end != '\0' && *end != '/' && *end != '?' && *end != '#') {
        end++;
    }
    // User information before an @
    for (const char *at = end; at > start; at--) {
        if (at[-1] == '@') {
            start = at;
            break;
        }
    }
    const char *host_end = start;
    if (*start == '[') {
        while (host_end < end && *host_end != ']') {
            host_end++;
        }
        if (host_end < end) {
            host_end++;
        }
    } else {
        while (host_end < end && *host_end != ':') {
            host_end++;
        }
    }
    if (host_end == start) {
        return NULL;
    }
    return aember_copy(start, (size_t)(host_end - start));
}

char *sw_percent_encode(const char *text) {
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    for (const unsigned char *c = (const unsigned char *)text; *c != '\0'; c++) {
        if ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '.' || *c == '_' || *c == '~') {
            aember_buffer_append(&buffer, (const char *)c, 1);
        } else {
            aember_buffer_appendf(&buffer, "%%%02X", *c);
        }
    }
    return aember_buffer_take(&buffer);
}

/// @brief A hexadecimal digit's value, or -1.
static int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

char *sw_percent_decode(const char *text, size_t length) {
    char *result = malloc(length + 1);
    if (result == NULL) {
        return NULL;
    }
    size_t out = 0;
    for (size_t index = 0; index < length; index++) {
        if (text[index] == '%' && index + 2 < length && hex_value(text[index + 1]) >= 0 && hex_value(text[index + 2]) >= 0) {
            result[out++] = (char)(hex_value(text[index + 1]) * 16 + hex_value(text[index + 2]));
            index += 2;
        } else {
            result[out++] = text[index];
        }
    }
    result[out] = '\0';
    return result;
}

char *sw_url_append(const char *base, const char *const *components) {
    aember_buffer_t buffer;
    aember_buffer_init(&buffer);
    size_t length = strlen(base);
    while (length > 0 && base[length - 1] == '/') {
        length--;
    }
    aember_buffer_append(&buffer, base, length);
    for (size_t index = 0; components[index] != NULL; index++) {
        aember_buffer_append_string(&buffer, "/");
        aember_buffer_append_string(&buffer, components[index]);
    }
    return aember_buffer_take(&buffer);
}

// MARK: - SHA-256

static const uint32_t sha256_constants[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

/// @brief Rotates a word right.
static uint32_t rotate_right(uint32_t value, unsigned count) {
    return (value >> count) | (value << (32 - count));
}

/// @brief Processes one 64-byte block.
static void sha256_block(uint32_t state[8], const uint8_t block[64]) {
    uint32_t words[64];
    for (int i = 0; i < 16; i++) {
        words[i] = (uint32_t)block[i * 4] << 24 | (uint32_t)block[i * 4 + 1] << 16 | (uint32_t)block[i * 4 + 2] << 8 | (uint32_t)block[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotate_right(words[i - 15], 7) ^ rotate_right(words[i - 15], 18) ^ (words[i - 15] >> 3);
        uint32_t s1 = rotate_right(words[i - 2], 17) ^ rotate_right(words[i - 2], 19) ^ (words[i - 2] >> 10);
        words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3], e = state[4], f = state[5], g = state[6], h = state[7];
    for (int i = 0; i < 64; i++) {
        uint32_t s1 = rotate_right(e, 6) ^ rotate_right(e, 11) ^ rotate_right(e, 25);
        uint32_t choice = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + choice + sha256_constants[i] + words[i];
        uint32_t s0 = rotate_right(a, 2) ^ rotate_right(a, 13) ^ rotate_right(a, 22);
        uint32_t majority = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + majority;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void sw_sha256(const void *data, size_t length, uint8_t digest[32]) {
    uint32_t state[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const uint8_t *bytes = data;
    size_t offset = 0;
    while (length - offset >= 64) {
        sha256_block(state, bytes + offset);
        offset += 64;
    }
    uint8_t block[128];
    size_t rest = length - offset;
    memset(block, 0, sizeof(block));
    if (rest > 0) {
        memcpy(block, bytes + offset, rest);
    }
    block[rest] = 0x80;
    size_t total = rest + 1 + 8 <= 64 ? 64 : 128;
    uint64_t bits = (uint64_t)length * 8;
    for (int i = 0; i < 8; i++) {
        block[total - 1 - i] = (uint8_t)(bits >> (8 * i));
    }
    sha256_block(state, block);
    if (total == 128) {
        sha256_block(state, block + 64);
    }
    for (int i = 0; i < 8; i++) {
        digest[i * 4] = (uint8_t)(state[i] >> 24);
        digest[i * 4 + 1] = (uint8_t)(state[i] >> 16);
        digest[i * 4 + 2] = (uint8_t)(state[i] >> 8);
        digest[i * 4 + 3] = (uint8_t)state[i];
    }
}

// MARK: - Versions

bool sw_version_parts(const char *text, sw_version_parts_t *parts) {
    parts->numbers = NULL;
    parts->count = 0;
    parts->prerelease = NULL;
    const char *start = text;
    if (*start == 'v' || *start == 'V') {
        start++;
    }
    size_t length = strcspn(start, "+");
    size_t numbers_length = 0;
    while (numbers_length < length && start[numbers_length] != '-') {
        numbers_length++;
    }
    // One number per dot, each of digits only
    size_t capacity = 1;
    for (size_t i = 0; i < numbers_length; i++) {
        if (start[i] == '.') {
            capacity++;
        }
    }
    long long *numbers = malloc(capacity * sizeof(long long));
    if (numbers == NULL) {
        return false;
    }
    size_t count = 0;
    size_t piece = 0;
    for (size_t i = 0; i <= numbers_length; i++) {
        if (i == numbers_length || start[i] == '.') {
            long long value = 0;
            if (!sw_parse_int(start + piece, i - piece, &value)) {
                free(numbers);
                return false;
            }
            numbers[count++] = value;
            piece = i + 1;
        }
    }
    parts->numbers = numbers;
    parts->count = count;
    if (numbers_length < length) {
        parts->prerelease = aember_copy(start + numbers_length + 1, length - numbers_length - 1);
        if (parts->prerelease == NULL) {
            free(numbers);
            parts->numbers = NULL;
            parts->count = 0;
            return false;
        }
    }
    return true;
}

void sw_version_parts_free(sw_version_parts_t *parts) {
    free(parts->numbers);
    free(parts->prerelease);
    parts->numbers = NULL;
    parts->prerelease = NULL;
    parts->count = 0;
}

bool sw_version_is_release(const char *text) {
    sw_version_parts_t parts;
    if (!sw_version_parts(text, &parts)) {
        return false;
    }
    bool release = parts.prerelease == NULL;
    sw_version_parts_free(&parts);
    return release;
}

/// @brief The next dot-separated identifier of a pre-release, skipping
/// empty ones as split(separator:) does.
/// @param cursor The position, moved past the identifier
/// @param start Set to its start
/// @return Its length, or 0 at the end
static size_t next_identifier(const char **cursor, const char **start) {
    while (**cursor == '.') {
        (*cursor)++;
    }
    *start = *cursor;
    while (**cursor != '\0' && **cursor != '.') {
        (*cursor)++;
    }
    return (size_t)(*cursor - *start);
}

/// @brief Orders two pre-releases by their identifiers.
static bool prerelease_is_older(const char *lhs, const char *rhs) {
    const char *left = lhs;
    const char *right = rhs;
    for (;;) {
        const char *a = NULL;
        const char *b = NULL;
        size_t a_length = next_identifier(&left, &a);
        size_t b_length = next_identifier(&right, &b);
        if (a_length == 0 || b_length == 0) {
            return a_length == 0 && b_length != 0;
        }
        if (a_length == b_length && memcmp(a, b, a_length) == 0) {
            continue;
        }
        long long x = 0;
        long long y = 0;
        bool a_number = sw_parse_int(a, a_length, &x);
        bool b_number = sw_parse_int(b, b_length, &y);
        if (a_number && b_number) {
            return x < y;
        }
        if (a_number != b_number) {
            return a_number;
        }
        size_t shorter = a_length < b_length ? a_length : b_length;
        int order = memcmp(a, b, shorter);
        return order < 0 || (order == 0 && a_length < b_length);
    }
}

bool sw_version_is_older(const char *lhs, const char *rhs) {
    sw_version_parts_t left;
    sw_version_parts_t right;
    bool left_reads = sw_version_parts(lhs, &left);
    bool right_reads = sw_version_parts(rhs, &right);
    if (!left_reads) {
        if (right_reads) {
            sw_version_parts_free(&right);
            return true;
        }
        return strcmp(lhs, rhs) < 0;
    }
    if (!right_reads) {
        sw_version_parts_free(&left);
        return false;
    }
    size_t count = left.count > right.count ? left.count : right.count;
    bool decided = false;
    bool older = false;
    for (size_t index = 0; index < count && !decided; index++) {
        long long a = index < left.count ? left.numbers[index] : 0;
        long long b = index < right.count ? right.numbers[index] : 0;
        if (a != b) {
            decided = true;
            older = a < b;
        }
    }
    if (!decided) {
        if (left.prerelease == NULL) {
            older = false;
        } else if (right.prerelease == NULL) {
            older = true;
        } else {
            older = prerelease_is_older(left.prerelease, right.prerelease);
        }
    }
    sw_version_parts_free(&left);
    sw_version_parts_free(&right);
    return older;
}

/// @brief Newest first, for sw_sort.
static int newer_first(const char *a, const char *b, void *context) {
    (void)context;
    if (sw_version_is_older(b, a)) {
        return -1;
    }
    if (sw_version_is_older(a, b)) {
        return 1;
    }
    return 0;
}

bool sw_versions_newest_first(const char *const *versions, size_t count, aember_strings_t *sorted) {
    aember_strings_t unique;
    aember_strings_init(&unique);
    for (size_t index = 0; index < count; index++) {
        if (!aember_strings_contains(&unique, versions[index])) {
            aember_strings_add(&unique, versions[index]);
        }
    }
    if (unique.failed) {
        aember_strings_free(&unique);
        return false;
    }
    sw_sort(unique.items, unique.count, newer_first, NULL);
    for (size_t index = 0; index < unique.count; index++) {
        aember_strings_add(sorted, unique.items[index]);
    }
    aember_strings_free(&unique);
    return !sorted->failed;
}

char *sw_versions_latest(const char *const *versions, size_t count) {
    aember_strings_t sorted;
    aember_strings_init(&sorted);
    if (!sw_versions_newest_first(versions, count, &sorted) || sorted.count == 0) {
        aember_strings_free(&sorted);
        return NULL;
    }
    const char *found = sorted.items[0];
    for (size_t index = 0; index < sorted.count; index++) {
        if (sw_version_is_release(sorted.items[index])) {
            found = sorted.items[index];
            break;
        }
    }
    char *copy = aember_copy(found, strlen(found));
    aember_strings_free(&sorted);
    return copy;
}

bool sw_version_is_within(const char *version, const char *lower, const char *upper) {
    return !sw_version_is_older(version, lower) && sw_version_is_older(version, upper);
}

bool sw_rule_allows(const char *type, const char *value, const char *upper, const char *version, bool *allowed) {
    if (type == NULL || value == NULL) {
        return false;
    }
    if (strcmp(type, "upToNextMajor") == 0 || strcmp(type, "upToNextMinor") == 0) {
        sw_version_parts_t parts;
        if (!sw_version_parts(value, &parts)) {
            return false;
        }
        long long major = parts.count > 0 ? parts.numbers[0] : 0;
        long long minor = parts.count > 1 ? parts.numbers[1] : 0;
        sw_version_parts_free(&parts);
        char bound[64];
        if (strcmp(type, "upToNextMajor") == 0) {
            snprintf(bound, sizeof(bound), "%lld.0.0", major + 1);
        } else {
            snprintf(bound, sizeof(bound), "%lld.%lld.0", major, minor + 1);
        }
        *allowed = sw_version_is_within(version, value, bound);
        return true;
    }
    if (strcmp(type, "exact") == 0) {
        *allowed = !sw_version_is_older(version, value) && !sw_version_is_older(value, version);
        return true;
    }
    if (strcmp(type, "range") == 0 && upper != NULL) {
        *allowed = sw_version_is_within(version, value, upper);
        return true;
    }
    return false;
}

// MARK: - Package Identities

char *sw_package_identity(const char *location) {
    // The last of the pieces between slashes, empty pieces left out
    size_t length = strlen(location);
    while (length > 0 && location[length - 1] == '/') {
        length--;
    }
    size_t start = length;
    while (start > 0 && location[start - 1] != '/') {
        start--;
    }
    if (length == 0) {
        start = 0;
        length = strlen(location);
    }
    size_t size = length - start;
    if (size >= 4 && strncmp(location + start + size - 4, ".git", 4) == 0) {
        size -= 4;
    }
    char *last = aember_copy(location + start, size);
    if (last == NULL) {
        return NULL;
    }
    char *lowered = sw_lowercase(last);
    free(last);
    return lowered;
}
