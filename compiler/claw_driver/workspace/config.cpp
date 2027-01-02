#include "claw_driver/workspace/workspace.h"

#include "claw_backend/linker/link_library_name.h"
#include "claw_frontend/compat/compat.h"
#include "claw_frontend/diagnostics/diagnostics.h"

#include <algorithm>
#include <cctype>
#include <iostream>
#include <sstream>
#include <string_view>
#include <unordered_set>

namespace claw::workspace {

using namespace claw::frontend;

namespace {

enum class ConfigSection {
    None,
    Project,
    Dependencies,
    // `[link]` (ratified design decision, 2026-12-26): the one pinned linking
    // section, holding exactly `libraries = [...]`.
    Link,
    // A guessed linking section (`[linking]` and friends):
    // diagnosed once by name, its entries swallowed so the one
    // boundary is the error, not a cascade of generic ones.
    LinkStaged,
};

// `claw.toml` keeps linking options only (PRD section 22.6):
// foreign signatures live in code, and the one pinned linking
// form is `[link] libraries = [...]` with bare library names
// (ratified design decision, 2026-12-26). Guessed spellings and the still-undecided
// search-path keys are rejected by name with that boundary
// instead of a generic unknown-key error.
bool isLinkingKey(std::string_view key) {
    return key == "link" || key == "linking" || key == "libraries" ||
        key == "library" || key == "link_libraries" ||
        key == "search_paths" || key == "link_search_paths" ||
        key == "native_libraries";
}

bool isSearchPathKey(std::string_view key) {
    return key == "search_paths" || key == "link_search_paths";
}

std::string linkingKeysStagedMessage(const std::string& spelled) {
    if (isSearchPathKey(spelled)) {
        return "Linking option '" + spelled +
            "' is not supported yet: library search paths are "
            "not decided, so libraries resolve only from the "
            "system library directories. Hint: name the library "
            "in `[link] libraries = [...]` and remove the "
            "search-path option.";
    }
    return "Linking option '" + spelled +
        "' is not the pinned linking form: claw.toml keeps "
        "linking options only (foreign signatures belong in "
        "code, in `foreign c { ... }`), and the one form is "
        "`[link] libraries = [\"m\"]` with bare library names. "
        "Hint: move the library names there.";
}

std::string trim(std::string_view text) {
    size_t start = 0;
    while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start])) != 0) {
        ++start;
    }

    size_t end = text.size();
    while (end > start && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }

    return std::string(text.substr(start, end - start));
}

bool isIdentifierStart(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_';
}

bool isIdentifierContinue(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

bool isIdentifier(std::string_view text) {
    if (text.empty() || !isIdentifierStart(text.front())) {
        return false;
    }
    for (size_t i = 1; i < text.size(); ++i) {
        if (!isIdentifierContinue(text[i])) {
            return false;
        }
    }
    return true;
}

// Quote state while scanning one config line: TOML basic strings
// ("...") escape with a backslash, literal strings ('...') do
// not, and a '#' or '=' inside either is content, not syntax.
enum class QuoteState { None, Basic, Literal };

QuoteState advanceQuoteState(QuoteState state, char c, bool* escaped) {
    if (state == QuoteState::Basic) {
        if (*escaped) {
            *escaped = false;
        } else if (c == '\\') {
            *escaped = true;
        } else if (c == '"') {
            return QuoteState::None;
        }
        return state;
    }
    if (state == QuoteState::Literal) {
        return c == '\'' ? QuoteState::None : state;
    }
    if (c == '"') {
        return QuoteState::Basic;
    }
    if (c == '\'') {
        return QuoteState::Literal;
    }
    return state;
}

std::string removeConfigComment(std::string_view line) {
    QuoteState state = QuoteState::None;
    bool escaped = false;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '#' && state == QuoteState::None) {
            return trim(line.substr(0, i));
        }
        state = advanceQuoteState(state, line[i], &escaped);
    }
    return trim(line);
}

size_t findUnquotedChar(std::string_view text, char needle) {
    QuoteState state = QuoteState::None;
    bool escaped = false;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == needle && state == QuoteState::None) {
            return i;
        }
        state = advanceQuoteState(state, text[i], &escaped);
    }
    return std::string_view::npos;
}

void appendUtf8(std::string* out, char32_t value) {
    if (value < 0x80) {
        *out += static_cast<char>(value);
    } else if (value < 0x800) {
        *out += static_cast<char>(0xC0 | (value >> 6));
        *out += static_cast<char>(0x80 | (value & 0x3F));
    } else if (value < 0x10000) {
        *out += static_cast<char>(0xE0 | (value >> 12));
        *out += static_cast<char>(0x80 | ((value >> 6) & 0x3F));
        *out += static_cast<char>(0x80 | (value & 0x3F));
    } else {
        *out += static_cast<char>(0xF0 | (value >> 18));
        *out += static_cast<char>(0x80 | ((value >> 12) & 0x3F));
        *out += static_cast<char>(0x80 | ((value >> 6) & 0x3F));
        *out += static_cast<char>(0x80 | (value & 0x3F));
    }
}

// Parse one single-line TOML string (basic "..." with escapes, or
// literal '...' without) and decode it. The whole value must be
// exactly that string: a value like "bad"name", "bad\qname", an
// unterminated quote, trailing text after the closing quote, or a
// raw control character is invalid TOML and is rejected here with
// the reason, never silently accepted as a mangled value.
// Multiline strings are valid TOML but outside the claw.toml
// subset, so they are refused by name with the single-line form.
bool parseTomlString(std::string_view value, std::string* decoded,
                     std::string* error) {
    const auto fail = [error](const std::string& reason) {
        *error = reason;
        return false;
    };
    if (value.empty() || (value.front() != '"' && value.front() != '\'')) {
        return fail("must use a quoted string");
    }
    const char quote = value.front();
    if (value.size() >= 3 && value[1] == quote && value[2] == quote) {
        return fail("uses a multiline string, which claw.toml does not "
                    "support; use a single-line quoted string");
    }
    std::string out;
    size_t i = 1;
    while (i < value.size()) {
        const char c = value[i];
        if (c == quote) {
            if (i + 1 != value.size()) {
                return fail("has text after the closing quote; the whole "
                            "value must be one quoted string (escape an "
                            "inner quote as \\\")");
            }
            *decoded = std::move(out);
            return true;
        }
        const auto byte = static_cast<unsigned char>(c);
        if ((byte < 0x20 && c != '\t') || byte == 0x7F) {
            return fail("contains a raw control character; write it as "
                        "an escape such as \\n or \\u0000");
        }
        if (quote == '\'' || c != '\\') {
            out += c;
            ++i;
            continue;
        }
        if (i + 1 >= value.size()) {
            return fail("ends inside an escape; close the string after "
                        "the escaped character");
        }
        const char escape = value[i + 1];
        size_t advance = 2;
        switch (escape) {
        case 'b': out += '\b'; break;
        case 't': out += '\t'; break;
        case 'n': out += '\n'; break;
        case 'f': out += '\f'; break;
        case 'r': out += '\r'; break;
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case 'u':
        case 'U': {
            const size_t digits = escape == 'u' ? 4 : 8;
            if (i + 2 + digits > value.size()) {
                return fail("has a truncated unicode escape; write \\u "
                            "with 4 hex digits or \\U with 8");
            }
            char32_t codePoint = 0;
            for (size_t j = 0; j < digits; ++j) {
                const char hex = value[i + 2 + j];
                codePoint <<= 4;
                if (hex >= '0' && hex <= '9') {
                    codePoint |= static_cast<char32_t>(hex - '0');
                } else if (hex >= 'a' && hex <= 'f') {
                    codePoint |= static_cast<char32_t>(hex - 'a' + 10);
                } else if (hex >= 'A' && hex <= 'F') {
                    codePoint |= static_cast<char32_t>(hex - 'A' + 10);
                } else {
                    return fail("has a non-hex digit in a unicode escape; "
                                "write \\u with 4 hex digits or \\U with 8");
                }
            }
            if (codePoint > 0x10FFFF ||
                (codePoint >= 0xD800 && codePoint <= 0xDFFF)) {
                return fail("escapes a code point that is not a Unicode "
                            "scalar value");
            }
            appendUtf8(&out, codePoint);
            advance = 2 + digits;
            break;
        }
        default:
            return fail(std::string("uses the invalid escape '\\") + escape +
                        "'; TOML escapes are \\\\ \\\" \\b \\t \\n \\f "
                        "\\r \\uXXXX and \\UXXXXXXXX");
        }
        i += advance;
    }
    return fail("is not terminated; close the quoted string on the same line");
}

// A TOML document is UTF-8. Report the first invalid byte by
// line/column instead of letting it flow into a project name or
// path as mojibake. Returns false and fills line/column on error.
bool validateUtf8Document(const std::string& source, size_t* errorLine,
                          size_t* errorColumn) {
    size_t line = 1;
    size_t column = 1;
    size_t i = 0;
    while (i < source.size()) {
        const auto lead = static_cast<unsigned char>(source[i]);
        if (lead < 0x80) {
            if (lead == '\n') {
                ++line;
                column = 1;
            } else {
                ++column;
            }
            ++i;
            continue;
        }
        size_t length = 0;
        char32_t value = 0;
        char32_t minimum = 0;
        if ((lead & 0xE0) == 0xC0) {
            length = 2; value = lead & 0x1F; minimum = 0x80;
        } else if ((lead & 0xF0) == 0xE0) {
            length = 3; value = lead & 0x0F; minimum = 0x800;
        } else if ((lead & 0xF8) == 0xF0) {
            length = 4; value = lead & 0x07; minimum = 0x10000;
        }
        bool valid = length != 0 && i + length <= source.size();
        if (valid) {
            for (size_t j = 1; j < length; ++j) {
                const auto continuation =
                    static_cast<unsigned char>(source[i + j]);
                if ((continuation & 0xC0) != 0x80) {
                    valid = false;
                    break;
                }
                value = static_cast<char32_t>((value << 6) |
                                              (continuation & 0x3F));
            }
            valid = valid && value >= minimum && value <= 0x10FFFF &&
                    !(value >= 0xD800 && value <= 0xDFFF);
        }
        if (!valid) {
            *errorLine = line;
            *errorColumn = column;
            return false;
        }
        i += length;
        ++column;
    }
    return true;
}

void pushConfigDiagnostic(
    std::vector<Diagnostic>* diagnostics,
    const std::filesystem::path& path,
    size_t line,
    size_t column,
    size_t length,
    const std::string& message) {
    diagnostics->push_back(Diagnostic{
        "config",
        message,
        {line, column, std::max<size_t>(1, length)},
        path.string()});
}

std::vector<std::string> splitInlineTableEntries(std::string_view text) {
    std::vector<std::string> entries;
    QuoteState state = QuoteState::None;
    bool escaped = false;
    int braceDepth = 0;
    size_t start = 0;

    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (state == QuoteState::None) {
            if (c == '{') {
                ++braceDepth;
            } else if (c == '}' && braceDepth > 0) {
                --braceDepth;
            } else if (c == ',' && braceDepth == 0) {
                entries.push_back(trim(text.substr(start, i - start)));
                start = i + 1;
            }
        }
        state = advanceQuoteState(state, c, &escaped);
    }

    if (start <= text.size()) {
        entries.push_back(trim(text.substr(start)));
    }
    return entries;
}

// Git dependency source validation, mirroring Paw's manifest
// reader (claw_tools/package_manager/paw_manifest.cpp): the
// same one-source, pinned-exactly rules on both sides, so a
// declaration Paw fetches is a declaration claw resolves.
bool isFullRevision(const std::string& text) {
    if (text.size() != 40) return false;
    for (const char ch : text) {
        const bool ok = (ch >= '0' && ch <= '9') ||
                        (ch >= 'a' && ch <= 'f');
        if (!ok) return false;
    }
    return true;
}

bool isValidGitTag(const std::string& tag) {
    if (tag.empty() || tag.front() == '-' || tag.front() == '/' ||
        tag.back() == '/' || tag.back() == '.') {
        return false;
    }
    if (tag.find("..") != std::string::npos ||
        tag.find("//") != std::string::npos ||
        tag.find("@{") != std::string::npos) {
        return false;
    }
    for (const char ch : tag) {
        const bool ok = (ch >= 'a' && ch <= 'z') ||
                        (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9') || ch == '.' ||
                        ch == '_' || ch == '-' || ch == '/' ||
                        ch == '+';
        if (!ok) return false;
    }
    return true;
}

// A git URL Paw hands to `git clone` as one argv entry and
// records in paw.lock as git+<url>#<revision>: no option shape
// (leading '-'), no ext:: transport (it runs a command), no
// unknown scheme, nothing the lock source form cannot carry.
bool isValidGitUrl(const std::string& url, std::string* why) {
    const auto fail = [why](const std::string& reason) {
        *why = reason;
        return false;
    };
    if (url.empty()) return fail("is empty");
    if (url.front() == '-') {
        return fail("starts with '-', which git would read as an option");
    }
    for (const char ch : url) {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte <= 0x20 || byte == 0x7F || ch == '"' || ch == '\'' ||
            ch == '\\' || ch == '#') {
            return fail("contains a character the paw.lock source "
                        "form git+<url>#<revision> cannot carry");
        }
    }
    const size_t schemeEnd = url.find("://");
    if (schemeEnd != std::string::npos) {
        const std::string scheme = url.substr(0, schemeEnd);
        if (scheme != "https" && scheme != "http" &&
            scheme != "git" && scheme != "ssh" && scheme != "file") {
            return fail("uses scheme '" + scheme +
                        "', which Paw does not fetch (https, http, "
                        "git, ssh and file are the fetched forms; "
                        "the ext:: transport runs a command and is "
                        "never accepted)");
        }
        if (schemeEnd + 3 >= url.size()) {
            return fail("has nothing after '" + scheme + "://'");
        }
        if (url[schemeEnd + 3] == '-') {
            // ssh reads an authority starting with '-' as an
            // option (the -oProxyCommand shape); git refuses
            // it today, claw refuses it by name first.
            return fail("has an authority starting with '-', "
                        "which ssh would read as an option");
        }
        return true;
    }
    if (url.find("::") != std::string::npos) {
        return fail("uses a '::' transport, which Paw does not "
                    "fetch (the ext:: transport runs a command)");
    }
    return true;
}

// A dependency inline table carries exactly one source
// (ratified 2026-12-31): `path`, a registry `version`, or
// `git` pinned by exactly one of `tag` / `rev`; a `branch`
// moves and is rejected by name. Foreign signatures are not
// config: they live only in code, in `foreign c { ... }`
// blocks (PRD section 22.6), so any other key is a generic
// unknown-key error tutoring that form.
bool parseTomlDependencyInlineSpec(
    const std::filesystem::path& path,
    size_t lineNumber,
    size_t valueColumn,
    const std::string& dependencyName,
    std::string_view value,
    std::vector<Diagnostic>* diagnostics,
    DependencySpec* spec) {
    if (!spec || value.size() < 2 || value.front() != '{' || value.back() != '}') {
        pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Dependency inline tables must use '{ ... }'. Hint: write foo = { version = \"0.1.0\" }.");
        return false;
    }
    const auto fail = [&](const std::string& message) {
        pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), message);
        return false;
    };

    DependencySpec parsed;
    const auto entries = splitInlineTableEntries(trim(value.substr(1, value.size() - 2)));
    std::unordered_set<std::string> seenKeys;
    for (const auto& entry : entries) {
        if (entry.empty()) {
            // Only a wholly empty inline table ({}) may produce
            // an empty entry; a leading, trailing, or doubled
            // comma is invalid TOML, not a skipped entry.
            if (entries.size() == 1) {
                continue;
            }
            pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Dependency inline table entries must be separated by single commas with no trailing comma. Hint: write { version = \"0.1.0\" }.");
            return false;
        }

        const size_t equalPos = findUnquotedChar(entry, '=');
        if (equalPos == std::string::npos) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Dependency inline table entries must use 'key = value'. Hint: write { version = \"0.1.0\" }.");
            return false;
        }

        const std::string key = trim(std::string_view(entry).substr(0, equalPos));
        const std::string entryValue = trim(std::string_view(entry).substr(equalPos + 1));
        if (!seenKeys.insert(key).second) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Duplicate key '" + key + "' in dependency inline table for '" + dependencyName + "'. Hint: keep one '" + key + "' entry and remove the other.");
            return false;
        }

        if (key == "branch") {
            return fail("Dependency '" + dependencyName +
                "' pins a branch, which moves; a dependency "
                "source is pinned exactly. Hint: pin a tag "
                "instead: " + dependencyName +
                " = { git = \"...\", tag = \"v0.1.0\" }, or a "
                "full revision: " + dependencyName +
                " = { git = \"...\", rev = \"<40-hex "
                "revision>\" }.");
        }
        std::string* slot = nullptr;
        const char* slotHint = nullptr;
        if (key == "path") { slot = &parsed.path; slotHint = "../mylib"; }
        if (key == "version") { slot = &parsed.version; slotHint = "0.1.0"; }
        if (key == "git") { slot = &parsed.git; slotHint = "https://example.invalid/mylib.git"; }
        if (key == "tag") { slot = &parsed.tag; slotHint = "v0.1.0"; }
        if (key == "rev") { slot = &parsed.rev; slotHint = "<40-hex revision>"; }
        if (slot != nullptr) {
            std::string stringError;
            if (!parseTomlString(entryValue, slot, &stringError)) {
                return fail("Dependency inline table key '" + key +
                    "' " + stringError + ". Hint: write " + key +
                    " = \"" + slotHint + "\".");
            }
            continue;
        }

        if (isLinkingKey(key)) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), linkingKeysStagedMessage(key));
            return false;
        }
        pushConfigDiagnostic(
            diagnostics, path, lineNumber, valueColumn,
            std::max<size_t>(1, value.size()),
            "Unknown dependency config key: '" + key +
                "'. Hint: a dependency entry in claw.toml holds "
                "exactly one source (`path = \"../mylib\"`, a "
                "registry `version`, or `git = \"...\"` pinned "
                "by `tag` or `rev`); foreign "
                "signatures belong in code, in a "
                "`foreign c { fn name(...) -> Type }` block, called "
                "inside `raw { }` behind a safe wrapper.");
        return false;
    }

    // A manifest is portable text: the Windows spelling of
    // a path dependency (..\lib) or a local git source
    // (D:\repos\lib) names the same folder as the POSIX
    // spelling, so both canonicalize to '/' here -- the
    // form paw.lock records and every OS resolves. A
    // backslash is never a filename character in a package
    // path (Paw's extraction rule), so nothing else can be
    // meant. Paw's manifest reader applies the same rule.
    for (char& ch : parsed.path) {
        if (ch == '\\') ch = '/';
    }
    for (char& ch : parsed.git) {
        if (ch == '\\') ch = '/';
    }
    if (parsed.version.empty() && parsed.path.empty() &&
        parsed.git.empty()) {
        return fail("Dependency '" + dependencyName +
            "' declares no source. Hint: write " + dependencyName +
            " = { path = \"../" + dependencyName +
            "\" } for a local library package, " + dependencyName +
            " = \"0.1.0\" for a registry version dependency, or " +
            dependencyName +
            " = { git = \"...\", tag = \"v0.1.0\" } for a "
            "pinned git dependency (Paw resolves locked forms "
            "into paw.lock; claw build stays offline).");
    }
    if (!parsed.git.empty() && !parsed.path.empty()) {
        return fail("Dependency '" + dependencyName +
            "' declares two sources (path and git); a "
            "dependency has exactly one source. Hint: keep the "
            "one that should resolve.");
    }
    if (!parsed.git.empty() && !parsed.version.empty()) {
        return fail("Dependency '" + dependencyName +
            "' declares two sources (git and version); a "
            "dependency has exactly one source, and a git pin's "
            "version is whatever the pinned revision declares, "
            "recorded in paw.lock. Hint: drop version, or use "
            "the registry form " + dependencyName + " = \"" +
            parsed.version + "\".");
    }
    if (parsed.git.empty() &&
        (!parsed.tag.empty() || !parsed.rev.empty())) {
        const std::string pinKey = !parsed.tag.empty() ? "tag" : "rev";
        return fail("Dependency '" + dependencyName + "' pins a " +
            pinKey + " without a git source. Hint: write " +
            dependencyName + " = { git = \"...\", " + pinKey +
            " = \"...\" }.");
    }
    if (!parsed.git.empty()) {
        std::string why;
        if (!isValidGitUrl(parsed.git, &why)) {
            return fail("Dependency '" + dependencyName +
                "' git URL " + why + ". Hint: write git = "
                "\"https://example.invalid/" + dependencyName +
                ".git\".");
        }
        if (parsed.tag.empty() == parsed.rev.empty()) {
            return fail("Dependency '" + dependencyName +
                "' git source must be pinned by exactly one of "
                "tag or rev; an unpinned git dependency would "
                "drift. Hint: write " + dependencyName +
                " = { git = \"" + parsed.git +
                "\", tag = \"v0.1.0\" }.");
        }
        if (!parsed.tag.empty() && !isValidGitTag(parsed.tag)) {
            return fail("Dependency '" + dependencyName + "' tag '" +
                parsed.tag +
                "' is not a plain tag name. Hint: pin a tag "
                "like \"v0.1.0\".");
        }
        if (!parsed.rev.empty() && !isFullRevision(parsed.rev)) {
            return fail("Dependency '" + dependencyName + "' rev '" +
                parsed.rev +
                "' is not a full 40-hex revision; a short or "
                "symbolic rev is not a pin. Hint: use the full "
                "revision from `git rev-parse HEAD`, or pin a "
                "tag.");
        }
    }
    *spec = std::move(parsed);
    return true;
}

// `[link] libraries = ["m", "pthread"]`: a single-line TOML
// array of quoted bare library names. Every name passes the
// shared link-name validator (no flags, paths or
// metacharacters); duplicates are removed keeping the first
// occurrence, so the link order is exactly the written order
// of first appearance. An empty array is legal and links only
// the default libc.
bool parseLinkLibraries(
    const std::filesystem::path& path,
    size_t lineNumber,
    size_t valueColumn,
    std::string_view value,
    std::vector<Diagnostic>* diagnostics,
    std::vector<std::string>* libraries) {
    const auto fail = [&](const std::string& message) {
        pushConfigDiagnostic(
            diagnostics, path, lineNumber, valueColumn,
            std::max<size_t>(1, value.size()), message);
        return false;
    };
    if (value.size() < 2 || value.front() != '[' || value.back() != ']') {
        return fail(
            "`[link] libraries` must be an array of quoted bare "
            "library names. Hint: write libraries = [\"m\"] "
            "under [link].");
    }
    const std::string inner = trim(value.substr(1, value.size() - 2));
    std::vector<std::string> parsed;
    if (!inner.empty()) {
        const auto entries = splitInlineTableEntries(inner);
        for (size_t i = 0; i < entries.size(); ++i) {
            const std::string& entry = entries[i];
            if (entry.empty()) {
                // One trailing comma is valid TOML array syntax;
                // a leading or doubled comma is not.
                if (i + 1 == entries.size() && entries.size() > 1) {
                    continue;
                }
                return fail(
                    "`[link] libraries` entries must be separated "
                    "by single commas. Hint: write libraries = "
                    "[\"m\", \"pthread\"].");
            }
            std::string name;
            std::string stringError;
            if (!parseTomlString(entry, &name, &stringError)) {
                return fail(
                    "`[link] libraries` entry " + stringError +
                    ". Hint: every entry is one quoted bare "
                    "library name, for example libraries = "
                    "[\"m\"].");
            }
            if (!claw::native::link::isValidLinkLibraryName(name)) {
                return fail(
                    "Invalid library name '" + name +
                    "' in `[link] libraries`: a library entry is "
                    "a bare name like \"m\" or \"pthread\" "
                    "(letters, digits, '_', '+', '-' and single "
                    "'.' separators), never a flag (-l/-L/--...), "
                    "a path, an empty name, or a name with "
                    "metacharacters. Hint: remove the flag or "
                    "path and keep the bare library name.");
            }
            if (std::find(parsed.begin(), parsed.end(), name) ==
                parsed.end()) {
                parsed.push_back(name);
            }
        }
    }
    *libraries = std::move(parsed);
    return true;
}

ProjectConfig parseTomlConfig(
    const std::filesystem::path& path,
    const std::string& source,
    std::vector<Diagnostic>* diagnostics) {
    ProjectConfig config;
    config.path = path;

    // TOML documents are UTF-8 (a leading byte-order mark is
    // tolerated and skipped); invalid bytes are one named error,
    // not a cascade of mangled keys and values.
    std::string_view document(source);
    if (document.size() >= 3 &&
        static_cast<unsigned char>(document[0]) == 0xEF &&
        static_cast<unsigned char>(document[1]) == 0xBB &&
        static_cast<unsigned char>(document[2]) == 0xBF) {
        document.remove_prefix(3);
    }
    size_t utf8Line = 1;
    size_t utf8Column = 1;
    if (!validateUtf8Document(std::string(document), &utf8Line, &utf8Column)) {
        pushConfigDiagnostic(diagnostics, path, utf8Line, utf8Column, 1, "claw.toml is not valid UTF-8. Hint: save the file as UTF-8; TOML documents are UTF-8 text.");
        return config;
    }

    ConfigSection currentSection = ConfigSection::None;
    bool sawProjectSection = false;
    bool sawDependenciesSection = false;
    bool sawLinkSection = false;
    bool sawLinkLibraries = false;
    std::unordered_set<std::string> seenProjectKeys;
    std::unordered_set<std::string> seenDependencies;
    size_t versionLine = 1;
    size_t versionColumn = 1;
    size_t versionLength = 1;
    size_t editionLine = 1;
    size_t editionColumn = 1;
    size_t editionLength = 1;

    std::istringstream lines{std::string(document)};
    std::string rawLine;
    size_t lineNumber = 0;
    while (std::getline(lines, rawLine)) {
        ++lineNumber;
        const std::string line = removeConfigComment(rawLine);
        if (line.empty()) {
            continue;
        }

        if (line.front() == '[') {
            if (line.back() != ']') {
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Invalid TOML section header. Hint: write [project], [link] or [dependencies] on its own line.");
                continue;
            }

            const std::string sectionName = trim(std::string_view(line).substr(1, line.size() - 2));
            if (sectionName == "project") {
                if (sawProjectSection) {
                    pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Duplicate [project] section. Hint: merge both [project] sections into one.");
                }
                sawProjectSection = true;
                currentSection = ConfigSection::Project;
            } else if (sectionName == "dependencies") {
                if (sawDependenciesSection) {
                    pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Duplicate [dependencies] section. Hint: merge both [dependencies] sections into one.");
                }
                sawDependenciesSection = true;
                currentSection = ConfigSection::Dependencies;
            } else if (sectionName == "link") {
                if (sawLinkSection) {
                    pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Duplicate [link] section. Hint: merge both [link] sections into one libraries list.");
                }
                sawLinkSection = true;
                currentSection = ConfigSection::Link;
            } else if (isLinkingKey(sectionName)) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), linkingKeysStagedMessage("[" + sectionName + "]"));
                currentSection = ConfigSection::LinkStaged;
            } else {
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Unsupported config section '[" + sectionName + "]'. Hint: claw.toml has [project], [link] and [dependencies] sections only; remove this section or move its entries there.");
                currentSection = ConfigSection::None;
            }
            continue;
        }

        const size_t equalPos = findUnquotedChar(line, '=');
        if (equalPos == std::string::npos) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Expected 'key = value' in TOML config. Hint: write name = \"my_project\" under [project].");
            continue;
        }

        const std::string key = trim(std::string_view(line).substr(0, equalPos));
        const std::string value = trim(std::string_view(line).substr(equalPos + 1));
        const size_t valueColumn = equalPos + 2;

        if (currentSection == ConfigSection::LinkStaged) {
            continue;
        }
        if (currentSection == ConfigSection::None) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Config entries must be placed inside [project], [link] or [dependencies]. Hint: move this line under the section header it belongs to.");
            continue;
        }

        if (currentSection == ConfigSection::Link) {
            if (key == "libraries") {
                if (sawLinkLibraries) {
                    pushConfigDiagnostic(diagnostics, path, lineNumber, 1, std::max<size_t>(1, equalPos), "Duplicate [link] key: 'libraries'. Hint: keep one libraries list and remove the other.");
                    continue;
                }
                sawLinkLibraries = true;
                parseLinkLibraries(
                    path, lineNumber, valueColumn, value,
                    diagnostics, &config.linkLibraries);
                continue;
            }
            if (isLinkingKey(key)) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, std::max<size_t>(1, equalPos), linkingKeysStagedMessage(key));
            } else {
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, std::max<size_t>(1, equalPos), "Unknown [link] config key: '" + key + "'. Hint: [link] holds exactly libraries = [\"m\"]; foreign signatures belong in code, in a `foreign c { ... }` block.");
            }
            continue;
        }

        if (currentSection == ConfigSection::Project) {
            if (!isIdentifier(key)) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, std::max<size_t>(1, equalPos), "Invalid project key: '" + key + "'. Hint: claw.toml keys are bare names under [project], for example name = \"my_project\".");
                continue;
            }
            if (key != "name" && key != "version" && key != "edition" && key != "license" && key != "entry") {
                if (isLinkingKey(key)) {
                    pushConfigDiagnostic(diagnostics, path, lineNumber, 1, std::max<size_t>(1, equalPos), linkingKeysStagedMessage(key));
                } else {
                    pushConfigDiagnostic(diagnostics, path, lineNumber, 1, std::max<size_t>(1, equalPos), "Unknown project config key: '" + key + "'. Hint: project keys are name, version, edition, license, and entry; remove or rename this key.");
                }
                continue;
            }
            if (!seenProjectKeys.insert(key).second) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, std::max<size_t>(1, equalPos), "Duplicate project config key: '" + key + "'. Hint: keep one '" + key + "' line and remove the other.");
                continue;
            }
            std::string parsedValue;
            std::string stringError;
            if (!parseTomlString(value, &parsedValue, &stringError)) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Project config key '" + key + "' " + stringError + ". Hint: write " + key + " = \"...\" with a single-line quoted string.");
                continue;
            }
            if (key == "name") config.name = parsedValue;
            else if (key == "version") {
                config.version = parsedValue;
                versionLine = lineNumber;
                versionColumn = valueColumn;
                versionLength = std::max<size_t>(1, value.size());
            } else if (key == "edition") {
                config.edition = parsedValue;
                editionLine = lineNumber;
                editionColumn = valueColumn;
                editionLength = std::max<size_t>(1, value.size());
            }
            else if (key == "license") config.license = parsedValue;
            else if (key == "entry") {
                config.entry = parsedValue;
                if (parsedValue != "main.cat" && parsedValue != "lib.cat") pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Project entry must be \"main.cat\" (an application; fn main lives only in root main.cat) or \"lib.cat\" (a library package whose root lib.cat is its public API gate). Hint: set entry = \"main.cat\" or entry = \"lib.cat\" and keep that file in the project root.");
            }
            continue;
        }

        if (!isIdentifier(key) || key.empty() ||
            !(key.front() >= 'a' && key.front() <= 'z') ||
            key == "work" || key == "std" || key == "core" ||
            key == "sys" || key == "main" || key == "lib" ||
            key == "super") {
            pushConfigDiagnostic(diagnostics, path, lineNumber, 1, std::max<size_t>(1, equalPos), "Dependency names are lowercase import roots and must not shadow a reserved root (work, std, core, sys, main, lib, super). Hint: rename the dependency to a plain lowercase identifier such as my_lib, matching its project name.");
            continue;
        }
        if (!seenDependencies.insert(key).second) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, 1, std::max<size_t>(1, equalPos), "Duplicate dependency declaration: '" + key + "'. Hint: keep one declaration of '" + key + "' and remove the other.");
            continue;
        }
        if (value.empty()) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, 1, "Dependency values must be a quoted version string or an inline table. Hint: write foo = { path = \"../foo\" } or foo = \"0.1.0\".");
            continue;
        }

        DependencySpec dependencySpec;
        std::string stringError;
        if (!value.empty() && (value.front() == '"' || value.front() == '\'')) {
            if (!parseTomlString(value, &dependencySpec.version, &stringError)) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Dependency '" + key + "' " + stringError + ". Hint: write " + key + " = \"0.1.0\".");
                continue;
            }
        } else if (value.front() == '{' && value.back() == '}') {
            if (!parseTomlDependencyInlineSpec(path, lineNumber, valueColumn, key, value, diagnostics, &dependencySpec)) {
                continue;
            }
        } else {
            pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Dependency values must be a quoted version string or an inline table. Hint: write foo = { path = \"../foo\" }, foo = \"0.1.0\", or foo = { git = \"...\", tag = \"v0.1.0\" }.");
            continue;
        }

        config.dependencies[key] = std::move(dependencySpec);
    }

    if (!sawProjectSection) {
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Workspace config must contain a [project] section. Hint: add [project] with name, version, and edition, or run `claw init` in an empty folder.");
    }
    if (!sawDependenciesSection) {
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Workspace config must contain a [dependencies] section. Hint: add an empty [dependencies] section if the project has no dependencies.");
    }
    if (config.name.empty()) {
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Project config must define a non-empty project.name. Hint: write name = \"my_project\" under [project].");
    }
    if (config.version.empty()) {
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Project config must define a non-empty project.version. Hint: write version = \"0.1.0\" under [project]; the version is this package's own Semantic Version, while edition selects the language target.");
    } else if (!compat::parseVersion(config.version).has_value()) {
        pushConfigDiagnostic(
            diagnostics, path, versionLine, versionColumn, versionLength,
            "Project version '" + config.version +
                "' is not a Semantic Version. Hint: write version = \"0.1.0\" under [project] as exactly MAJOR.MINOR.PATCH with no leading zeros; this is the package's own version, while edition selects the language target.");
    }
    if (config.edition.empty()) {
        // Compatibility editions (2027-01-01): an absent edition
        // defaults to the current edition so projects written
        // before the field existed keep building.
        config.edition = compat::currentEdition();
    } else if (!compat::isKnownEdition(config.edition)) {
        pushConfigDiagnostic(
            diagnostics, path, editionLine, editionColumn, editionLength,
            "Unknown project edition '" + config.edition +
                "'. Hint: known editions are " +
                compat::knownEditionsList() +
                "; write edition = \"" + compat::currentEdition() +
                "\" under [project] for the current language target, or remove the edition line to use the current edition by default.");
    }

    return config;
}


} // namespace

ProjectConfig ProjectLoader::loadProjectConfig(const std::filesystem::path& path) const {
    const auto normalized = normalizePath(path);
    const std::string source = readFileText(normalized);
    std::vector<Diagnostic> diagnostics;

    // The manifest is claw.toml only; the loader never routes
    // a claw.yaml/project.toml here (those archive-design
    // spellings are rejected by name in workspace_load.cpp),
    // so this parser has exactly one input form.
    ProjectConfig config = parseTomlConfig(normalized, source, &diagnostics);

    std::vector<Diagnostic> errors;
    for (const auto& diagnostic : diagnostics) {
        if (diagnostic.severity == DiagnosticSeverity::Warning) {
            std::cerr << formatDiagnostic(diagnostic, normalized.string(), source) << "\n";
        } else {
            errors.push_back(diagnostic);
        }
    }
    if (!errors.empty()) {
        throwDiagnostics(std::move(errors));
    }

    return config;
}

} // namespace claw::workspace
