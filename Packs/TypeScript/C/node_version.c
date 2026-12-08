/**
    @file node_version.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Version strings ordered as package managers order them, npm's
    version ranges, and the updates a package's versions offer.
    @details
    The port of the SDK's PackageVersion, NPMVersionRange,
    VersionRule.allows and PackageUpdate.from, in plain C: a version's
    numbers are read as whole numbers, at most 32 of them, and its
    pre-release compared by its dot-separated identifiers.
*/

#include "node_version.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

/// The most numbers a version is read with
#define MAX_NUMBERS 32

/// @brief A version's numbers and pre-release.
typedef struct version_parts {
    long long numbers[MAX_NUMBERS];
    size_t count;
    /// Whether it has a pre-release, which may be empty ("1.0.0-")
    bool has_prerelease;
    const char *prerelease;
    size_t prerelease_length;
} version_parts_t;

/// @brief Reads a whole number, as Swift's Int() does: an optional sign
/// and digits, all of the text.
/// @param text The text
/// @param length Its length
/// @param number Set to the number
/// @return false when it isn't one or doesn't fit
static bool parse_integer(const char *text, size_t length, long long *number) {
    size_t index = 0;
    bool negative = false;
    if (length > 0 && (text[0] == '+' || text[0] == '-')) {
        negative = text[0] == '-';
        index = 1;
    }
    if (index == length) {
        return false;
    }
    long long value = 0;
    for (; index < length; index++) {
        if (text[index] < '0' || text[index] > '9') {
            return false;
        }
        int digit = text[index] - '0';
        if (value > (LLONG_MAX - digit) / 10) {
            return false;
        }
        value = value * 10 + digit;
    }
    *number = negative ? -value : value;
    return true;
}

/// @brief Reads a version's parts: a leading "v" dropped, build metadata
/// after "+" ignored.
/// @param text The version
/// @param parts Set to its parts
/// @return false when it doesn't start with whole numbers
static bool version_parse(const char *text, version_parts_t *parts) {
    const char *start = text;
    if (*start == 'v' || *start == 'V') {
        start++;
    }
    const char *end = strchr(start, '+');
    if (end == NULL) {
        end = start + strlen(start);
    }
    const char *dash = memchr(start, '-', (size_t)(end - start));
    const char *numbers_end = dash != NULL ? dash : end;
    parts->count = 0;
    parts->has_prerelease = dash != NULL;
    parts->prerelease = dash != NULL ? dash + 1 : NULL;
    parts->prerelease_length = dash != NULL ? (size_t)(end - dash - 1) : 0;
    const char *piece = start;
    while (true) {
        const char *dot = memchr(piece, '.', (size_t)(numbers_end - piece));
        const char *piece_end = dot != NULL ? dot : numbers_end;
        long long number = 0;
        if (!parse_integer(piece, (size_t)(piece_end - piece), &number) || parts->count == MAX_NUMBERS) {
            return false;
        }
        parts->numbers[parts->count++] = number;
        if (dot == NULL) {
            break;
        }
        piece = dot + 1;
    }
    return true;
}

bool node_version_is_version(const char *text) {
    version_parts_t parts;
    return text != NULL && version_parse(text, &parts);
}

bool node_version_is_release(const char *text) {
    version_parts_t parts;
    return text != NULL && version_parse(text, &parts) && !parts.has_prerelease;
}

size_t node_version_number_count(const char *text) {
    version_parts_t parts;
    return text != NULL && version_parse(text, &parts) ? parts.count : 0;
}

long long node_version_number(const char *text, size_t index) {
    version_parts_t parts;
    if (text == NULL || !version_parse(text, &parts) || index >= parts.count) {
        return 0;
    }
    return parts.numbers[index];
}

/// @brief Compares two byte strings as text.
/// @return <0, 0 or >0
static int compare_bytes(const char *a, size_t a_length, const char *b, size_t b_length) {
    int order = memcmp(a, b, a_length < b_length ? a_length : b_length);
    if (order != 0) {
        return order;
    }
    return a_length < b_length ? -1 : (a_length > b_length ? 1 : 0);
}

/// @brief The next non-empty dot-separated identifier of a pre-release.
/// @param cursor Where to look from; moved past it
/// @param end The pre-release's end
/// @param start Set to the identifier
/// @param length Set to its length
/// @return false when there are no more
static bool next_identifier(const char **cursor, const char *end, const char **start, size_t *length) {
    while (*cursor < end && **cursor == '.') {
        (*cursor)++;
    }
    if (*cursor >= end) {
        return false;
    }
    *start = *cursor;
    while (*cursor < end && **cursor != '.') {
        (*cursor)++;
    }
    *length = (size_t)(*cursor - *start);
    return true;
}

/// @brief Orders two pre-releases by their identifiers: numbers by
/// value, before words, which compare as text; the shorter list first.
static bool prerelease_is_older(const char *lhs, size_t lhs_length, const char *rhs, size_t rhs_length) {
    const char *left = lhs;
    const char *right = rhs;
    size_t left_count = 0;
    size_t right_count = 0;
    while (true) {
        const char *a = NULL;
        const char *b = NULL;
        size_t a_length = 0;
        size_t b_length = 0;
        bool has_a = next_identifier(&left, lhs + lhs_length, &a, &a_length);
        bool has_b = next_identifier(&right, rhs + rhs_length, &b, &b_length);
        left_count += has_a;
        right_count += has_b;
        if (!has_a || !has_b) {
            // Count what is left on the longer side
            const char *skip = NULL;
            size_t skip_length = 0;
            while (has_a && next_identifier(&left, lhs + lhs_length, &skip, &skip_length)) {
                left_count++;
            }
            while (has_b && next_identifier(&right, rhs + rhs_length, &skip, &skip_length)) {
                right_count++;
            }
            return left_count < right_count;
        }
        if (compare_bytes(a, a_length, b, b_length) == 0) {
            continue;
        }
        long long x = 0;
        long long y = 0;
        bool a_number = parse_integer(a, a_length, &x);
        bool b_number = parse_integer(b, b_length, &y);
        if (a_number && b_number) {
            return x < y;
        }
        if (a_number) {
            return true;
        }
        if (b_number) {
            return false;
        }
        return compare_bytes(a, a_length, b, b_length) < 0;
    }
}

bool node_version_is_older(const char *lhs, const char *rhs) {
    version_parts_t left;
    version_parts_t right;
    bool left_is_version = version_parse(lhs, &left);
    bool right_is_version = version_parse(rhs, &right);
    if (!left_is_version) {
        return right_is_version || strcmp(lhs, rhs) < 0;
    }
    if (!right_is_version) {
        return false;
    }
    size_t count = left.count > right.count ? left.count : right.count;
    for (size_t index = 0; index < count; index++) {
        long long a = index < left.count ? left.numbers[index] : 0;
        long long b = index < right.count ? right.numbers[index] : 0;
        if (a != b) {
            return a < b;
        }
    }
    if (!left.has_prerelease) {
        return false;
    }
    if (!right.has_prerelease) {
        return true;
    }
    return prerelease_is_older(left.prerelease, left.prerelease_length, right.prerelease, right.prerelease_length);
}

/// @brief Sorts strings newest first, keeping the order of equal ones.
static void merge_newest_first(char **items, char **scratch, size_t count) {
    if (count < 2) {
        return;
    }
    size_t half = count / 2;
    merge_newest_first(items, scratch, half);
    merge_newest_first(items + half, scratch, count - half);
    size_t left = 0;
    size_t right = half;
    size_t out = 0;
    while (left < half && right < count) {
        // The right one goes first only when strictly newer
        if (node_version_is_older(items[left], items[right])) {
            scratch[out++] = items[right++];
        } else {
            scratch[out++] = items[left++];
        }
    }
    while (left < half) {
        scratch[out++] = items[left++];
    }
    while (right < count) {
        scratch[out++] = items[right++];
    }
    memcpy(items, scratch, count * sizeof(char *));
}

bool node_version_newest_first(aember_strings_t *versions) {
    size_t kept = 0;
    for (size_t index = 0; index < versions->count; index++) {
        bool seen = false;
        for (size_t earlier = 0; earlier < kept && !seen; earlier++) {
            seen = strcmp(versions->items[earlier], versions->items[index]) == 0;
        }
        if (seen) {
            free(versions->items[index]);
        } else {
            versions->items[kept++] = versions->items[index];
        }
    }
    versions->count = kept;
    if (versions->items != NULL) {
        versions->items[kept] = NULL;
    }
    if (kept < 2) {
        return true;
    }
    char **scratch = malloc(kept * sizeof(char *));
    if (scratch == NULL) {
        return false;
    }
    merge_newest_first(versions->items, scratch, kept);
    free(scratch);
    return true;
}

// MARK: - npm Ranges

/// @brief One bound of a comparator set.
typedef struct bound {
    char *version;
    bool inclusive;
} bound_t;

/// @brief Versions in a set are within both bounds, or are the exact one.
typedef struct comparator_set {
    bound_t lower;
    bound_t upper;
    char *exact;
} comparator_set_t;

struct node_range {
    comparator_set_t *sets;
    size_t count;
    /// Whether the range names a pre-release, so pre-releases can match
    bool mentions_prerelease;
};

/// @brief A version with x, X or * parts, or parts left out.
typedef struct partial {
    long long numbers[3];
    size_t count;
    bool has_prerelease;
    const char *prerelease;
    size_t prerelease_length;
} partial_t;

/// @brief Reads a partial version (1, 1.2, 1.x, 1.2.3-beta, *).
/// @return false when it doesn't read
static bool parse_partial(const char *text, size_t length, partial_t *partial) {
    memset(partial, 0, sizeof(*partial));
    if (length > 0 && (text[0] == 'v' || text[0] == '=')) {
        text++;
        length--;
    }
    if (length == 0 || (length == 1 && (text[0] == '*' || text[0] == 'x' || text[0] == 'X'))) {
        return true;
    }
    const char *plus = memchr(text, '+', length);
    if (plus != NULL) {
        length = (size_t)(plus - text);
    }
    const char *dash = memchr(text, '-', length);
    size_t numbers_length = dash != NULL ? (size_t)(dash - text) : length;
    if (dash != NULL) {
        partial->has_prerelease = true;
        partial->prerelease = dash + 1;
        partial->prerelease_length = length - numbers_length - 1;
    }
    const char *piece = text;
    const char *end = text + numbers_length;
    while (true) {
        const char *dot = memchr(piece, '.', (size_t)(end - piece));
        const char *piece_end = dot != NULL ? dot : end;
        size_t piece_length = (size_t)(piece_end - piece);
        if (piece_length == 1 && (piece[0] == 'x' || piece[0] == 'X' || piece[0] == '*')) {
            break;
        }
        long long number = 0;
        if (!parse_integer(piece, piece_length, &number) || partial->count >= 3) {
            return false;
        }
        partial->numbers[partial->count++] = number;
        if (dot == NULL) {
            break;
        }
        piece = dot + 1;
    }
    return true;
}

/// @brief Three numbers joined with dots, and a pre-release.
static char *join_numbers(const long long *numbers, size_t count, const char *prerelease, size_t prerelease_length, bool has_prerelease) {
    long long parts[3] = {0, 0, 0};
    for (size_t index = 0; index < count && index < 3; index++) {
        parts[index] = numbers[index];
    }
    if (has_prerelease) {
        return aember_format("%lld.%lld.%lld-%.*s", parts[0], parts[1], parts[2], (int)prerelease_length, prerelease);
    }
    return aember_format("%lld.%lld.%lld", parts[0], parts[1], parts[2]);
}

/// @brief The version with missing parts as 0.
static char *partial_floor(const partial_t *partial) {
    return join_numbers(partial->numbers, partial->count, partial->prerelease, partial->prerelease_length, partial->has_prerelease);
}

/// @brief The first version past what the partial covers (1.2 → 1.3.0);
/// NULL for none.
static char *partial_ceiling(const long long *numbers, size_t count) {
    if (count == 0) {
        return NULL;
    }
    long long parts[3] = {0, 0, 0};
    for (size_t index = 0; index < count && index < 3; index++) {
        parts[index] = numbers[index];
    }
    parts[count - 1] += 1;
    return join_numbers(parts, 3, NULL, 0, false);
}

/// @brief Raises a set's lower bound, unless it is already higher;
/// takes the version.
static void raise_lower(comparator_set_t *set, char *version, bool inclusive) {
    if (set->lower.version != NULL && node_version_is_older(version, set->lower.version)) {
        free(version);
        return;
    }
    free(set->lower.version);
    set->lower.version = version;
    set->lower.inclusive = inclusive;
}

/// @brief Lowers a set's upper bound, unless it is already lower; takes
/// the version.
static void lower_upper(comparator_set_t *set, char *version, bool inclusive) {
    if (set->upper.version != NULL && node_version_is_older(set->upper.version, version)) {
        free(version);
        return;
    }
    free(set->upper.version);
    set->upper.version = version;
    set->upper.inclusive = inclusive;
}

/// @brief Narrows a set by one comparator.
/// @return false if the comparator doesn't read, or out of memory
static bool apply_comparator(const char *comparator, size_t length, comparator_set_t *set) {
    static const char *const operators[] = {">=", "<=", ">", "<", "^", "~=", "~>", "~", "=", NULL};
    const char *op = "";
    for (size_t index = 0; operators[index] != NULL; index++) {
        size_t op_length = strlen(operators[index]);
        if (length >= op_length && memcmp(comparator, operators[index], op_length) == 0) {
            op = operators[index];
            break;
        }
    }
    size_t op_length = strlen(op);
    partial_t partial;
    if (!parse_partial(comparator + op_length, length - op_length, &partial)) {
        return false;
    }
    bool full = partial.count >= 3;
    if (strcmp(op, "^") == 0) {
        char *floor = partial_floor(&partial);
        if (floor == NULL) {
            return false;
        }
        raise_lower(set, floor, true);
        if (partial.count == 0) {
            return true;
        }
        // The first non-zero part given is the one that can't change
        size_t index = partial.count - 1;
        for (size_t i = 0; i < partial.count; i++) {
            if (partial.numbers[i] != 0) {
                index = i;
                break;
            }
        }
        long long parts[3] = {0, 0, 0};
        for (size_t i = 0; i <= index; i++) {
            parts[i] = partial.numbers[i];
        }
        parts[index] += 1;
        char *upper = join_numbers(parts, 3, NULL, 0, false);
        if (upper == NULL) {
            return false;
        }
        lower_upper(set, upper, false);
    } else if (strcmp(op, "~") == 0 || strcmp(op, "~>") == 0 || strcmp(op, "~=") == 0) {
        char *floor = partial_floor(&partial);
        if (floor == NULL) {
            return false;
        }
        raise_lower(set, floor, true);
        if (partial.count == 0) {
            return true;
        }
        char *ceiling = partial_ceiling(partial.numbers, partial.count == 1 ? 1 : 2);
        if (ceiling == NULL) {
            return false;
        }
        lower_upper(set, ceiling, false);
    } else if (strcmp(op, ">=") == 0) {
        char *floor = partial_floor(&partial);
        if (floor == NULL) {
            return false;
        }
        raise_lower(set, floor, true);
    } else if (strcmp(op, ">") == 0) {
        if (full) {
            char *floor = partial_floor(&partial);
            if (floor == NULL) {
                return false;
            }
            raise_lower(set, floor, false);
        } else if (partial.count > 0) {
            char *ceiling = partial_ceiling(partial.numbers, partial.count);
            if (ceiling == NULL) {
                return false;
            }
            raise_lower(set, ceiling, true);
        } else {
            // >* allows nothing
            char *none = aember_copy("0.0.0", 5);
            if (none == NULL) {
                return false;
            }
            lower_upper(set, none, false);
        }
    } else if (strcmp(op, "<") == 0) {
        char *floor = partial_floor(&partial);
        if (floor == NULL) {
            return false;
        }
        lower_upper(set, floor, false);
    } else if (strcmp(op, "<=") == 0) {
        if (full) {
            char *floor = partial_floor(&partial);
            if (floor == NULL) {
                return false;
            }
            lower_upper(set, floor, true);
        } else if (partial.count > 0) {
            char *ceiling = partial_ceiling(partial.numbers, partial.count);
            if (ceiling == NULL) {
                return false;
            }
            lower_upper(set, ceiling, false);
        }
    } else if (full) {
        char *floor = partial_floor(&partial);
        if (floor == NULL) {
            return false;
        }
        free(set->exact);
        set->exact = floor;
    } else {
        char *floor = partial_floor(&partial);
        if (floor == NULL) {
            return false;
        }
        raise_lower(set, floor, true);
        if (partial.count > 0) {
            char *ceiling = partial_ceiling(partial.numbers, partial.count);
            if (ceiling == NULL) {
                return false;
            }
            lower_upper(set, ceiling, false);
        }
    }
    return true;
}

/// @brief Frees a set's bounds.
static void set_free(comparator_set_t *set) {
    free(set->lower.version);
    free(set->upper.version);
    free(set->exact);
    memset(set, 0, sizeof(*set));
}

/// @brief Whether a character is a space or a tab.
static bool is_blank(char character) {
    return character == ' ' || character == '\t';
}

/// @brief Whether a character is white space, as a regular expression's
/// \s is.
static bool is_space(char character) {
    return character == ' ' || character == '\t' || character == '\n' || character == '\r' || character == '\v' || character == '\f';
}

/// @brief Whether text holds a substring.
static bool contains(const char *text, size_t length, const char *part) {
    size_t part_length = strlen(part);
    for (size_t index = 0; index + part_length <= length; index++) {
        if (memcmp(text + index, part, part_length) == 0) {
            return true;
        }
    }
    return false;
}

/// @brief Reads one comparator set: comparators separated by spaces, or
/// a hyphen range.
/// @param text The set, trimmed
/// @param length Its length
/// @param set Set to the set
/// @return false if it doesn't read, or out of memory
static bool parse_set(const char *text, size_t length, comparator_set_t *set) {
    memset(set, 0, sizeof(*set));
    if (length == 0 || (length == 1 && (text[0] == '*' || text[0] == 'x')) || (length == 6 && memcmp(text, "latest", 6) == 0)) {
        return true;
    }
    // A hyphen range: exactly one " - "
    size_t hyphens = 0;
    size_t hyphen = 0;
    for (size_t index = 0; index + 3 <= length; index++) {
        if (memcmp(text + index, " - ", 3) == 0) {
            if (hyphens == 0) {
                hyphen = index;
            }
            hyphens++;
        }
    }
    if (hyphens == 1) {
        const char *low_start = text;
        const char *low_end = text + hyphen;
        const char *high_start = text + hyphen + 3;
        const char *high_end = text + length;
        while (low_start < low_end && is_blank(*low_start)) {
            low_start++;
        }
        while (low_end > low_start && is_blank(low_end[-1])) {
            low_end--;
        }
        while (high_start < high_end && is_blank(*high_start)) {
            high_start++;
        }
        while (high_end > high_start && is_blank(high_end[-1])) {
            high_end--;
        }
        partial_t low;
        partial_t high;
        if (!parse_partial(low_start, (size_t)(low_end - low_start), &low) || !parse_partial(high_start, (size_t)(high_end - high_start), &high)) {
            return false;
        }
        set->lower.version = partial_floor(&low);
        set->lower.inclusive = true;
        if (set->lower.version == NULL) {
            return false;
        }
        if (high.count >= 3) {
            set->upper.version = partial_floor(&high);
            set->upper.inclusive = true;
            if (set->upper.version == NULL) {
                return false;
            }
        } else if (high.count > 0) {
            set->upper.version = partial_ceiling(high.numbers, high.count);
            set->upper.inclusive = false;
            if (set->upper.version == NULL) {
                return false;
            }
        }
        return true;
    }
    // Join an operator to the version after it ("> = 1" isn't npm's)
    char *joined = malloc(length + 1);
    if (joined == NULL) {
        return false;
    }
    size_t joined_length = 0;
    for (size_t index = 0; index < length; index++) {
        char character = text[index];
        joined[joined_length++] = character;
        if (strchr("><=^~", character) != NULL && character != '\0') {
            while (index + 1 < length && is_space(text[index + 1])) {
                index++;
            }
        }
    }
    joined[joined_length] = '\0';
    bool parsed = true;
    size_t start = 0;
    while (parsed && start < joined_length) {
        while (start < joined_length && joined[start] == ' ') {
            start++;
        }
        size_t end = start;
        while (end < joined_length && joined[end] != ' ') {
            end++;
        }
        if (end > start) {
            parsed = apply_comparator(joined + start, end - start, set);
        }
        start = end;
    }
    free(joined);
    return parsed;
}

node_range_t *node_range_parse(const char *text) {
    if (text == NULL) {
        return NULL;
    }
    node_range_t *range = calloc(1, sizeof(*range));
    if (range == NULL) {
        return NULL;
    }
    size_t length = strlen(text);
    const char *part = text;
    while (true) {
        const char *bars = strstr(part, "||");
        const char *part_end = bars != NULL ? bars : text + length;
        const char *start = part;
        const char *end = part_end;
        while (start < end && is_blank(*start)) {
            start++;
        }
        while (end > start && is_blank(end[-1])) {
            end--;
        }
        comparator_set_t *sets = realloc(range->sets, (range->count + 1) * sizeof(comparator_set_t));
        if (sets == NULL) {
            node_range_free(range);
            return NULL;
        }
        range->sets = sets;
        if (!parse_set(start, (size_t)(end - start), &range->sets[range->count])) {
            set_free(&range->sets[range->count]);
            node_range_free(range);
            return NULL;
        }
        range->count++;
        if (bars == NULL) {
            break;
        }
        part = bars + 2;
    }
    range->mentions_prerelease = strchr(text, '-') != NULL && !contains(text, length, " - ");
    return range;
}

bool node_range_allows(const node_range_t *range, const char *version) {
    if (range == NULL || !node_version_is_version(version)) {
        return false;
    }
    if (!node_version_is_release(version) && !range->mentions_prerelease) {
        return false;
    }
    for (size_t index = 0; index < range->count; index++) {
        const comparator_set_t *set = &range->sets[index];
        if (set->exact != NULL) {
            if (!node_version_is_older(version, set->exact) && !node_version_is_older(set->exact, version)) {
                return true;
            }
            continue;
        }
        if (set->lower.version != NULL) {
            if (node_version_is_older(version, set->lower.version)) {
                continue;
            }
            if (!set->lower.inclusive && !node_version_is_older(set->lower.version, version)) {
                continue;
            }
        }
        if (set->upper.version != NULL) {
            if (node_version_is_older(set->upper.version, version)) {
                continue;
            }
            if (!set->upper.inclusive && !node_version_is_older(version, set->upper.version)) {
                continue;
            }
        }
        return true;
    }
    return false;
}

void node_range_free(node_range_t *range) {
    if (range == NULL) {
        return;
    }
    for (size_t index = 0; index < range->count; index++) {
        set_free(&range->sets[index]);
    }
    free(range->sets);
    free(range);
}

bool node_range_is_valid(const char *text) {
    node_range_t *range = node_range_parse(text);
    node_range_free(range);
    return range != NULL;
}

// MARK: - Rules

/// @brief Whether a version is at or above a lower bound and below an
/// upper one.
static bool is_within(const char *version, const char *lower, const char *upper) {
    return !node_version_is_older(version, lower) && node_version_is_older(version, upper);
}

int node_rule_allows(const aember_json_t *rule, const char *version) {
    const char *type = aember_json_get_string(rule, "type");
    const char *value = aember_json_get_string(rule, "value");
    if (type == NULL || value == NULL || version == NULL) {
        return -1;
    }
    if (strcmp(type, "upToNextMajor") == 0 || strcmp(type, "upToNextMinor") == 0) {
        if (!node_version_is_version(value)) {
            return -1;
        }
        long long major = node_version_number(value, 0);
        long long minor = node_version_number_count(value) > 1 ? node_version_number(value, 1) : 0;
        char *upper = strcmp(type, "upToNextMajor") == 0 ? aember_format("%lld.0.0", major + 1) : aember_format("%lld.%lld.0", major, minor + 1);
        if (upper == NULL) {
            return -1;
        }
        bool allowed = is_within(version, value, upper);
        free(upper);
        return allowed;
    }
    if (strcmp(type, "exact") == 0) {
        return !node_version_is_older(version, value) && !node_version_is_older(value, version);
    }
    if (strcmp(type, "range") == 0) {
        const char *upper = aember_json_get_string(rule, "upper");
        return upper != NULL ? is_within(version, value, upper) : -1;
    }
    if (strcmp(type, "requirement") == 0) {
        node_range_t *range = node_range_parse(value);
        if (range == NULL) {
            return -1;
        }
        bool allowed = node_range_allows(range, version);
        node_range_free(range);
        return allowed;
    }
    return -1;
}

bool node_update_from(const char *current, const aember_strings_t *versions, const char *latest, const aember_json_t *rule, node_update_t *update) {
    update->compatible = NULL;
    update->latest = NULL;
    bool takes_prereleases = !node_version_is_release(current) && node_version_is_version(current);
    aember_strings_t newer;
    aember_strings_init(&newer);
    for (size_t index = 0; index < versions->count; index++) {
        const char *version = versions->items[index];
        if ((takes_prereleases || node_version_is_release(version)) && node_version_is_older(current, version)) {
            aember_strings_add(&newer, version);
        }
    }
    if (newer.failed || !node_version_newest_first(&newer)) {
        aember_strings_free(&newer);
        return false;
    }
    const char *newest = NULL;
    if (latest != NULL) {
        newest = node_version_is_older(current, latest) ? latest : NULL;
    } else if (newer.count > 0) {
        newest = newer.items[0];
    }
    // The rule is used only when it can say of the current version
    bool uses_rule = rule != NULL && node_rule_allows(rule, current) >= 0;
    const char *compatible = NULL;
    for (size_t index = 0; uses_rule && index < newer.count && compatible == NULL; index++) {
        if (node_rule_allows(rule, newer.items[index]) == 1) {
            compatible = newer.items[index];
        }
    }
    bool found = newest != NULL || compatible != NULL;
    if (found) {
        update->latest = newest != NULL ? aember_copy(newest, strlen(newest)) : NULL;
        update->compatible = compatible != NULL ? aember_copy(compatible, strlen(compatible)) : NULL;
        if ((newest != NULL && update->latest == NULL) || (compatible != NULL && update->compatible == NULL)) {
            free(update->latest);
            free(update->compatible);
            update->latest = NULL;
            update->compatible = NULL;
            found = false;
        }
    }
    aember_strings_free(&newer);
    return found;
}
