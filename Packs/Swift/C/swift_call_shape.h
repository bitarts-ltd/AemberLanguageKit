/**
    @file swift_call_shape.h
    @author Warren Mann
    @copyright
    Copyright © 2026 BitArts, Ltd (warren@bitarts.us). MIT License: see LICENSE.
    @brief Matches Swift call sites to function signatures by labels.
    @details
    The port of ../Sources/SwiftCallShape.swift. A Swift call names its
    function by base name and argument labels together: file(at: x)
    can't call func file(named:). The code graph records a call as a
    shape key (its labels and trailing closures, "_,at,{}"), and a
    function counts as called when some call's shape could bind to its
    parameters, allowing for defaulted and variadic parameters and
    trailing closures. Matching errs toward a match whenever a
    signature can't be read.

    swift_call_shape() is the code graph's call_shape: it reads a
    call_expression of tree-sitter-swift through the host's node
    functions into its called name and shape, and keeps its argument
    labels out of the name uses the code graph counts.
*/

#ifndef SWIFT_CALL_SHAPE_H
#define SWIFT_CALL_SHAPE_H

#include "aember_pack.h"

#include <stdbool.h>
#include <stddef.h>

/// @brief One parameter of a Swift function signature.
typedef struct swift_parameter {
    /// The argument label, or "_" when the argument is unlabeled
    char *label;
    /// Whether it has a default value
    bool has_default;
    /// Whether it is variadic (Type...)
    bool is_variadic;
    /// Whether its type is a function type
    bool is_closure;
} swift_parameter_t;

/// @brief A signature's parameters.
typedef struct swift_parameters {
    swift_parameter_t *items;
    size_t count;
} swift_parameters_t;

/// @brief Reads the parameters from a function signature: the first
/// parenthesized list in one like "(_ a: Int, with b: String = \"\") ->
/// Bool". A parameter's first name is its argument label.
/// @param signature The signature as the code graph keeps it
/// @param parameters Set to the parameters, which
/// swift_parameters_free() frees
/// @return false when the signature has no parameter list, or one that
/// can't be read
bool swift_parameters(const char *signature, swift_parameters_t *parameters);

/// @brief Frees parameters.
void swift_parameters_free(swift_parameters_t *parameters);

/// @brief Whether a call of a shape could call a function with these
/// parameters.
/// @details
/// Labeled and unlabeled arguments bind to parameters in order; a
/// parameter with a default, or a variadic one, may be skipped, and
/// unlabeled arguments after a variadic argument join it. The first
/// trailing closure binds to the next parameter of function type it can
/// reach by skipping defaulted parameters (or, failing that, the next
/// one), and labeled trailing closures bind by label. Parameters left
/// over must have defaults.
/// @param key The call's shape key: labels joined with commas
/// @param parameters The function's parameters
/// @return true when the call could bind to them
bool swift_shape_accepts(const char *key, const swift_parameters_t *parameters);

/// @brief Whether a call of a shape could call a function with a
/// signature; a signature that can't be read accepts every call.
bool swift_signature_accepts(const char *shape, const char *signature);

/// @brief The code graph's call_shape for Swift: reads a call_expression
/// by its argument labels.
/// @details
/// A compound name such as foo(_:in:) is a reference, not a call: its
/// base name stays a plain use, as do subscripted names (tree-sitter-
/// swift parses a[i] as a call). Calls whose callee isn't a name
/// (foo()(), ...) are left to the plain use count. In some contexts (let
/// x = f(a) { ... }) the grammar parses trailing closures as a call of
/// the call; their suffix is folded into the inner call's, which then
/// isn't read on its own.
/// @param call The call; its input is the file's text
/// @param node A call_expression
/// @return AEMBER_OK
aember_status_t swift_call_shape(aember_call_t *call, aember_node_t node);

/// @brief The code graph's accepts for Swift.
/// @param call {"shape", "signature"}
/// @return AEMBER_OK with a boolean, or AEMBER_FAILED for bad input
aember_status_t swift_call_accepts(aember_call_t *call);

#endif
