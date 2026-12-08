/**
    @file swift_call_shape_test.c
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Tests for swift_call_shape.c's signatures and binding.
    @details
    The cases of the Swift pack's SwiftCallShapeTests: reading a
    signature's parameters (labels, defaults, variadics, closures) and
    refusing ones without a readable list, then whether a call's shape
    binds to a signature, with exact labels, skipped defaults, variadics
    and trailing closures, plain and labeled. A key's labels are joined
    by the reader, so the keys are checked in swift_call_shape_reader_test.c.
*/

#define _POSIX_C_SOURCE 200809L

#include "swift_call_shape.h"
#include "test_support.h"

/// @brief An expected parameter.
typedef struct expected {
    const char *label;
    bool has_default;
    bool is_variadic;
    bool is_closure;
} expected_t;

/// @brief Whether a signature reads as the expected parameters.
static bool reads_as(const char *signature, const expected_t *expected, size_t count) {
    swift_parameters_t parameters;
    if (!swift_parameters(signature, &parameters)) {
        return false;
    }
    bool equal = parameters.count == count;
    for (size_t i = 0; equal && i < count; i++) {
        const swift_parameter_t *parameter = &parameters.items[i];
        equal = same(parameter->label, expected[i].label) && parameter->has_default == expected[i].has_default && parameter->is_variadic == expected[i].is_variadic && parameter->is_closure == expected[i].is_closure;
    }
    swift_parameters_free(&parameters);
    return equal;
}

/// @brief Whether a signature reads at all.
static bool reads(const char *signature) {
    swift_parameters_t parameters;
    if (!swift_parameters(signature, &parameters)) {
        return false;
    }
    swift_parameters_free(&parameters);
    return true;
}

/// @brief Whether a call shape binds to a signature, which must read.
static bool accepts(const char *key, const char *signature) {
    swift_parameters_t parameters;
    CHECK(swift_parameters(signature, &parameters));
    bool accepted = swift_shape_accepts(key, &parameters);
    swift_parameters_free(&parameters);
    return accepted;
}

/// @brief Labels, defaults, variadics, and closures.
static void test_reads_parameters(void) {
    CHECK(reads_as("()", NULL, 0));
    CHECK(reads_as("() -> Int", NULL, 0));
    CHECK(reads_as("(_ a: Int, with b: String = \"x, y\", c: Int...) -> Bool", (const expected_t[]){{"_", false, false, false}, {"with", true, false, false}, {"c", false, true, false}}, 3));
    CHECK(reads_as("(completion: @escaping (Result<Int, Error>) -> Void)", (const expected_t[]){{"completion", false, false, true}}, 1));
    CHECK(reads_as("(map: [String: (Int, Int)] = [:], `in` x: Int)", (const expected_t[]){{"map", true, false, false}, {"in", false, false, false}}, 2));
}

/// @brief Signatures without a readable list are nil.
static void test_unreadable_signatures(void) {
    CHECK(!reads(""));
    CHECK(!reads(": Int"));
    CHECK(!reads("(a: Int"));
    CHECK(!reads("(Int, String)"));
    // A signature that can't be read accepts every call
    CHECK(swift_signature_accepts("_,_,_", "(Int, String)"));
    CHECK(!swift_signature_accepts("_", "()"));
}

/// @brief Labels must match in order.
static void test_exact_labels(void) {
    CHECK(accepts("at,in", "(at a: Int, in b: Int)"));
    CHECK(!accepts("at", "(named n: String)"));
    CHECK(!accepts("in,at", "(at a: Int, in b: Int)"));
    CHECK(accepts("", "()"));
    CHECK(!accepts("_", "()"));
    CHECK(!accepts("", "(_ x: Int)"));
    CHECK(!accepts("_,_", "(_ x: Int)"));
}

/// @brief Defaulted parameters may be left out anywhere.
static void test_defaults_may_be_skipped(void) {
    const char *signature = "(_ a: Int, b: Int = 0, c: Int = 1)";
    CHECK(accepts("_", signature));
    CHECK(accepts("_,c", signature));
    CHECK(accepts("_,b,c", signature));
    CHECK(!accepts("_,c,b", signature));
    CHECK(!accepts("b", signature));
}

/// @brief Variadics take any number of arguments.
static void test_variadics(void) {
    const char *signature = "(_ items: Int..., separator: String = \" \")";
    CHECK(accepts("", signature));
    CHECK(accepts("_", signature));
    CHECK(accepts("_,_,_,separator", signature));
    CHECK(!accepts("separator,_", signature));
}

/// @brief A trailing closure binds to the next closure parameter it can
/// reach, or else the next parameter.
static void test_trailing_closures(void) {
    const char *signature = "(_ x: Int, animated: Bool = true, completion: @escaping () -> Void)";
    CHECK(accepts("_,{}", signature));
    CHECK(accepts("_,animated,{}", signature));
    CHECK(accepts("_,completion", signature));
    CHECK(!accepts("{}", signature));
    // No closure parameter: bind to the next one
    CHECK(accepts("_,{}", "(_ x: Int, body: Any)"));
    CHECK(!accepts("_,{}", "(_ x: Int)"));
}

/// @brief Labeled trailing closures bind by label.
static void test_labeled_trailing_closures(void) {
    const char *signature = "(content: () -> Void, other: () -> Void, footer: (() -> Void)? = nil)";
    CHECK(accepts("{},other{}", signature));
    CHECK(accepts("{},other{},footer{}", signature));
    CHECK(!accepts("{},footer{}", signature));
}

int main(int argc, char **argv) {
    use_arguments(argc, argv);
    test_reads_parameters();
    test_unreadable_signatures();
    test_exact_labels();
    test_defaults_may_be_skipped();
    test_variadics();
    test_trailing_closures();
    test_labeled_trailing_closures();
    return finish("swift_call_shape_test");
}
