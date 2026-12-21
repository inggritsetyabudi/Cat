#pragma once

// Helper internal parser, dipakai bersama file parser/*.cpp.
#include "claw_frontend/parser/parser.h"

#include <string>
#include <vector>

namespace claw::frontend {

namespace parser_detail {

void collectPickPatternBindings(const PickPattern* pattern, std::vector<std::string>& bindings);

} // namespace parser_detail

} // namespace claw::frontend
