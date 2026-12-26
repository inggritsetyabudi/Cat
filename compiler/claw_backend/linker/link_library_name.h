#pragma once

#include <string_view>

namespace claw::native::link {

// A `[link] libraries = [...]` entry is a bare library name,
// never a flag, path or shell fragment (ratified design decision, 2026-12-26).
// The linker forms exactly one argv entry, "-l" + name, for
// LLD in-process; this validator is the shared fence used by
// the claw.toml parser and re-checked by the linker itself,
// so no name can smuggle a `-l`/`-L`/`--` flag, a path
// traversal, or a metacharacter into the link line.
//
// Accepted: 1-128 bytes, first byte alphanumeric or '_', the
// rest alphanumeric, '_', '+', '-' or single '.' separators
// (m, pthread, stdc++, gcc_s, X11, pcre2-8, glib-2.0, lua5.4).
// Rejected: empty, a leading '-' or '.', "..", '/', '\\',
// whitespace, control or non-ASCII bytes, and every shell or
// linker metacharacter.
inline bool isValidLinkLibraryName(std::string_view name) {
    if (name.empty() || name.size() > 128) {
        return false;
    }
    const auto isAlnum = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9');
    };
    if (!isAlnum(name.front()) && name.front() != '_') {
        return false;
    }
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (isAlnum(c) || c == '_' || c == '+' || c == '-') {
            continue;
        }
        if (c == '.') {
            // A dot separates version components; it may not
            // lead, trail, or repeat (".." is traversal).
            if (i == 0 || i + 1 == name.size() || name[i - 1] == '.') {
                return false;
            }
            continue;
        }
        return false;
    }
    return true;
}

} // namespace claw::native::link
