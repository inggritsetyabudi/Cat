#pragma once

#include "claw_semantic/type_checking/types.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace claw::frontend::builtin_methods {

struct BuiltinMethodSpec {
    std::string receiverName;
    std::string methodName;
    std::string receiverViewKind;
    std::vector<ResolvedType> paramTypes;
    ResolvedType returnType;
    std::optional<size_t> viewReturnSourceArg;
    bool viewReturnFromReceiver = false;
    // Registered so sema can name the boundary, but the semantics are
    // not ratified yet: calls are rejected in sema with a tutor
    // diagnostic rather than passing check and failing in a backend.
    bool unratified = false;
};

const std::vector<BuiltinMethodSpec>& builtinMethodSpecs();

// Tutor diagnostic for an unratified builtin method call: names the
// boundary and points at the supported way to do the same job today.
std::string unratifiedBuiltinMethodMessage(
    const std::string& receiverName,
    const std::string& methodName);

// Near-miss hint for an unknown method that exists one step away
// (a `Str` search method called on a `String`, a sub-view
// method on an owning collection): appended to the generic unknown-method
// diagnostic. Empty when the method is not a known near miss.
// Staged-boundary hint for Set/Map/Queue used as a value (method,
// member, index, scan, membership): names why no such value can be
// used yet. Empty for every other receiver.
std::string stagedCollectionHint(const std::string& receiverName);

std::string nearMissMethodHint(
    const std::string& receiverName,
    const std::string& methodName);

} // namespace claw::frontend::builtin_methods
