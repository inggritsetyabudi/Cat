#pragma once

// Helper internal parser, dipakai bersama file parser/*.cpp.
#include "claw_frontend/ast/builtin_type_names.h"
#include "claw_frontend/parser/parser.h"

#include <string>
#include <vector>

namespace claw::frontend {

namespace parser_detail {

void collectPickPatternBindings(const PickPattern* pattern, std::vector<std::string>& bindings);

// A builtin type/contract spelling in any casing canonicalizes to
// its one PascalCase identity (ratified design decision, 2026-12-23); every other
// name passes through unchanged, so user types stay PascalCase.
inline std::string canonicalTypeSpelling(const std::string& name) {
    if (const auto canonical = canonicalBuiltinTypeName(name)) {
        return *canonical;
    }
    return name;
}

} // namespace parser_detail

} // namespace claw::frontend
