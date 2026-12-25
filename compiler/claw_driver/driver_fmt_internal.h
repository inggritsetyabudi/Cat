#pragma once

#include <string>

namespace claw::driver::fmt_detail {

// Formats parse-valid Cat source: builtin names in lowercase surface
// form, token spacing in the dominant fixture style, 4-space indent.
// Strings, chars, f-strings, and comments are copied verbatim, and
// authored line breaks are preserved. Idempotent.
std::string formatSource(const std::string& source);

} // namespace claw::driver::fmt_detail
