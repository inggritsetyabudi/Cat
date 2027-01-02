#include "claw_tools/package_manager/paw_manifest.h"

// The compatibility edition table is header-only policy
// shared with claw, so Paw rejects an unknown edition with
// the same known list instead of fetching a package claw
// would refuse to load.
#include "claw_frontend/compat/compat.h"

#include <cctype>
#include <fstream>
#include <set>
#include <sstream>
#include <string_view>

namespace paw {

namespace {

// A path as UTF-8 text (path::string() is the ANSI
// codepage on Windows; diagnostics name the real folder).
std::string pathText(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(utf8.begin(), utf8.end());
}

std::string trim(std::string_view text) {
    size_t start = 0;
    while (start < text.size() &&
           std::isspace(static_cast<unsigned char>(text[start])) != 0) {
        ++start;
    }
    size_t end = text.size();
    while (end > start &&
           std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }
    return std::string(text.substr(start, end - start));
}

// Quote-aware scanning, mirroring claw's config reader: a '#'
// or '=' inside a basic ("...") or literal ('...') string is
// content, not syntax.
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
    if (c == '"') return QuoteState::Basic;
    if (c == '\'') return QuoteState::Literal;
    return state;
}

std::string removeComment(std::string_view line) {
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
        if (text[i] == needle && state == QuoteState::None) return i;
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

// One single-line TOML string (basic with escapes, literal
// without), exactly the whole value. Same subset as claw.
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
        return fail("uses a multiline string, which claw.toml does "
                    "not support; use a single-line quoted string");
    }
    std::string out;
    size_t i = 1;
    while (i < value.size()) {
        const char c = value[i];
        if (c == quote) {
            if (i + 1 != value.size()) {
                return fail("has text after the closing quote; the "
                            "whole value must be one quoted string");
            }
            *decoded = std::move(out);
            return true;
        }
        const auto byte = static_cast<unsigned char>(c);
        if ((byte < 0x20 && c != '\t') || byte == 0x7F) {
            return fail("contains a raw control character");
        }
        if (quote == '\'' || c != '\\') {
            out += c;
            ++i;
            continue;
        }
        if (i + 1 >= value.size()) {
            return fail("ends inside an escape");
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
                return fail("has a truncated unicode escape");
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
                    return fail("has a non-hex digit in a unicode escape");
                }
            }
            if (codePoint > 0x10FFFF ||
                (codePoint >= 0xD800 && codePoint <= 0xDFFF)) {
                return fail("escapes a code point that is not a "
                            "Unicode scalar value");
            }
            appendUtf8(&out, codePoint);
            advance = 2 + digits;
            break;
        }
        default:
            return fail(std::string("uses the invalid escape '\\") +
                        escape + "'");
        }
        i += advance;
    }
    return fail("is not terminated; close the quoted string on the "
                "same line");
}

// A git URL Paw will hand to `git clone` as one argv entry.
// Rejected by name: option-shaped values (leading '-'), the
// ext:: transport (it runs a command), unknown schemes, and
// characters that would break the paw.lock source form
// git+<url>#<rev> (whitespace, quotes, backslash, '#').
bool isValidGitUrl(const std::string& url, std::string* why) {
    const auto fail = [why](const std::string& reason) {
        *why = reason;
        return false;
    };
    if (url.empty()) return fail("is empty");
    if (url.front() == '-') {
        return fail("starts with '-', which git would read as an "
                    "option");
    }
    for (const char ch : url) {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte <= 0x20 || byte == 0x7F || ch == '"' || ch == '\'' ||
            ch == '\\' || ch == '#') {
            return fail(std::string("contains '") +
                        (byte <= 0x20 ? std::string("a space/control")
                                      : std::string(1, ch)) +
                        "', which the paw.lock source form "
                        "git+<url>#<revision> cannot carry");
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
            // it today, Paw refuses it by name first.
            return fail("has an authority starting with '-', "
                        "which ssh would read as an option");
        }
        return true;
    }
    if (url.find("::") != std::string::npos) {
        return fail("uses a '::' transport, which Paw does not "
                    "fetch (the ext:: transport runs a command)");
    }
    // scp-like user@host:path and plain local paths are the
    // remaining git forms; both are one argv entry to clone.
    return true;
}

// A `[link] libraries` entry is a bare library name, never a
// flag, path or shell fragment -- the same fence claw's
// manifest parser and linker enforce. Paw validates it at
// fetch time so a package claw would refuse at build time is
// never cached or locked in the first place.
bool isValidLinkLibraryName(const std::string& name) {
    if (name.empty() || name.size() > 128) return false;
    const auto isAlnum = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9');
    };
    if (!isAlnum(name.front()) && name.front() != '_') return false;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (isAlnum(c) || c == '_' || c == '+' || c == '-') {
            continue;
        }
        if (c == '.' && i != 0 && i + 1 != name.size() &&
            name[i - 1] != '.') {
            continue;
        }
        return false;
    }
    return true;
}

// TOML documents are UTF-8 (claw rejects invalid bytes by
// name; a leading BOM is tolerated). Paw holds the same
// line so fetch never caches a manifest claw cannot read.
bool isValidUtf8(const std::string& text) {
    size_t i = 0;
    while (i < text.size()) {
        const auto byte = static_cast<unsigned char>(text[i]);
        if (byte < 0x80) {
            ++i;
            continue;
        }
        size_t length = 0;
        char32_t value = 0;
        char32_t minimum = 0;
        if ((byte & 0xE0) == 0xC0) {
            length = 2; value = byte & 0x1F; minimum = 0x80;
        } else if ((byte & 0xF0) == 0xE0) {
            length = 3; value = byte & 0x0F; minimum = 0x800;
        } else if ((byte & 0xF8) == 0xF0) {
            length = 4; value = byte & 0x07; minimum = 0x10000;
        } else {
            return false;
        }
        if (i + length > text.size()) return false;
        for (size_t j = 1; j < length; ++j) {
            const auto continuation =
                static_cast<unsigned char>(text[i + j]);
            if ((continuation & 0xC0) != 0x80) return false;
            value = static_cast<char32_t>((value << 6) |
                                          (continuation & 0x3F));
        }
        if (value < minimum || value > 0x10FFFF ||
            (value >= 0xD800 && value <= 0xDFFF)) {
            return false;
        }
        i += length;
    }
    return true;
}

// A tag name Paw will resolve: git ref rules narrowed to one
// safe form (no option shape, no traversal, no ref syntax).
bool isValidTag(const std::string& tag) {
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

} // namespace

bool isExactVersion(const std::string& text) {
    size_t start = 0;
    int components = 0;
    while (start <= text.size()) {
        const size_t dot = text.find('.', start);
        const std::string part = text.substr(
            start, dot == std::string::npos ? std::string::npos
                                            : dot - start);
        if (part.empty() || part.size() > 9) return false;
        if (part.size() > 1 && part.front() == '0') return false;
        for (const char ch : part) {
            if (ch < '0' || ch > '9') return false;
        }
        ++components;
        if (dot == std::string::npos) break;
        start = dot + 1;
    }
    return components == 3;
}

bool isDependencyName(const std::string& name) {
    if (name.empty() || name.front() < 'a' || name.front() > 'z') {
        return false;
    }
    for (const char ch : name) {
        const bool ok = (ch >= 'a' && ch <= 'z') ||
                        (ch >= '0' && ch <= '9') || ch == '_';
        if (!ok) return false;
    }
    return name != "work" && name != "std" && name != "core" &&
           name != "sys" && name != "main" && name != "lib" &&
           name != "super";
}

bool isFullRevision(const std::string& text) {
    if (text.size() != 40) return false;
    for (const char ch : text) {
        const bool ok = (ch >= '0' && ch <= '9') ||
                        (ch >= 'a' && ch <= 'f');
        if (!ok) return false;
    }
    return true;
}

Manifest loadManifest(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw PawError("cannot read manifest '" + pathText(path) +
                       "'. Hint: run `paw fetch` in a project "
                       "folder holding claw.toml, or pass the "
                       "project folder: paw fetch <folder>.");
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    std::string source = buffer.str();
    // A leading UTF-8 BOM is tolerated, as in claw.
    if (source.size() >= 3 &&
        static_cast<unsigned char>(source[0]) == 0xEF &&
        static_cast<unsigned char>(source[1]) == 0xBB &&
        static_cast<unsigned char>(source[2]) == 0xBF) {
        source.erase(0, 3);
    }

    Manifest manifest;
    manifest.path = path;
    const auto fail = [&path](size_t line, const std::string& message) {
        throw PawError(pathText(path) + ":" + std::to_string(line) +
                       ": " + message);
    };
    if (!isValidUtf8(source)) {
        fail(1, "claw.toml is not valid UTF-8. Hint: save the "
                "file as UTF-8; TOML documents are UTF-8 text.");
    }
    std::string edition;
    bool sawLinkLibraries = false;

    enum class Section { None, Project, Dependencies, Link };
    Section section = Section::None;
    bool sawProject = false;
    bool sawDependencies = false;
    std::set<std::string> seenProjectKeys;
    std::set<std::string> seenSections;

    std::istringstream lines(source);
    std::string rawLine;
    size_t lineNumber = 0;
    while (std::getline(lines, rawLine)) {
        ++lineNumber;
        const std::string line = removeComment(rawLine);
        if (line.empty()) continue;
        if (line.front() == '[') {
            if (line.back() != ']') {
                fail(lineNumber,
                     "invalid TOML section header. Hint: write "
                     "[project], [link] or [dependencies] on its "
                     "own line.");
            }
            const std::string name =
                trim(std::string_view(line).substr(1, line.size() - 2));
            if (!seenSections.insert(name).second) {
                fail(lineNumber, "duplicate [" + name +
                                     "] section. Hint: merge both "
                                     "sections into one.");
            }
            if (name == "project") {
                sawProject = true;
                section = Section::Project;
            } else if (name == "dependencies") {
                sawDependencies = true;
                section = Section::Dependencies;
            } else if (name == "link") {
                section = Section::Link;
            } else {
                fail(lineNumber,
                     "unsupported config section '[" + name +
                         "]'. Hint: claw.toml has [project], [link] "
                         "and [dependencies] sections only.");
            }
            continue;
        }
        const size_t equalPos = findUnquotedChar(line, '=');
        if (equalPos == std::string::npos) {
            fail(lineNumber,
                 "expected 'key = value' in TOML config. Hint: "
                 "write name = \"my_project\" under [project].");
        }
        const std::string key =
            trim(std::string_view(line).substr(0, equalPos));
        const std::string value =
            trim(std::string_view(line).substr(equalPos + 1));
        if (section == Section::None) {
            fail(lineNumber,
                 "config entries must be placed inside [project], "
                 "[link] or [dependencies]. Hint: move this line "
                 "under the section header it belongs to.");
        }
        if (section == Section::Link) {
            // [link] libraries is claw's linking contract; Paw
            // neither fetches nor rewrites it, but validates
            // it with claw's fence: a fetched package whose
            // libraries claw would refuse (a flag, a path, a
            // traversal) must fail fetch by name, never land
            // in the cache and lock first.
            if (key != "libraries") {
                fail(lineNumber,
                     "unknown [link] config key: '" + key +
                         "'. Hint: [link] holds exactly libraries "
                         "= [\"m\"].");
            }
            if (sawLinkLibraries) {
                fail(lineNumber,
                     "duplicate [link] key: 'libraries'. Hint: "
                     "keep one libraries list and remove the "
                     "other.");
            }
            sawLinkLibraries = true;
            if (value.size() < 2 || value.front() != '[' ||
                value.back() != ']') {
                fail(lineNumber,
                     "`[link] libraries` must be an array of "
                     "quoted bare library names. Hint: write "
                     "libraries = [\"m\"] under [link].");
            }
            const std::string inner =
                trim(std::string_view(value).substr(
                    1, value.size() - 2));
            size_t itemStart = 0;
            while (!inner.empty() && itemStart <= inner.size()) {
                size_t comma = std::string::npos;
                QuoteState state = QuoteState::None;
                bool escaped = false;
                for (size_t i = itemStart; i < inner.size(); ++i) {
                    if (inner[i] == ',' &&
                        state == QuoteState::None) {
                        comma = i;
                        break;
                    }
                    state = advanceQuoteState(state, inner[i],
                                              &escaped);
                }
                const std::string item =
                    trim(std::string_view(inner).substr(
                        itemStart,
                        comma == std::string::npos
                            ? std::string::npos
                            : comma - itemStart));
                if (item.empty()) {
                    // One trailing comma is valid TOML array
                    // syntax; a leading or doubled comma is
                    // not (same rule as claw).
                    if (comma == std::string::npos &&
                        itemStart != 0) {
                        break;
                    }
                    fail(lineNumber,
                         "`[link] libraries` entries must be "
                         "separated by single commas. Hint: "
                         "write libraries = [\"m\", "
                         "\"pthread\"].");
                }
                std::string name;
                std::string stringError;
                if (!parseTomlString(item, &name, &stringError)) {
                    fail(lineNumber,
                         "`[link] libraries` entry " + stringError +
                             ". Hint: every entry is one quoted "
                             "bare library name, for example "
                             "libraries = [\"m\"].");
                }
                if (!isValidLinkLibraryName(name)) {
                    fail(lineNumber,
                         "invalid library name '" + name +
                             "' in `[link] libraries`: a library "
                             "entry is a bare name like \"m\" or "
                             "\"pthread\" (letters, digits, '_', "
                             "'+', '-' and single '.' "
                             "separators), never a flag "
                             "(-l/-L/--...), a path, an empty "
                             "name, or a name with "
                             "metacharacters. Hint: remove the "
                             "flag or path and keep the bare "
                             "library name.");
                }
                if (comma == std::string::npos) break;
                itemStart = comma + 1;
            }
            continue;
        }
        if (section == Section::Project) {
            if (key != "name" && key != "version" &&
                key != "edition" && key != "license" &&
                key != "entry") {
                fail(lineNumber,
                     "unknown project config key: '" + key +
                         "'. Hint: project keys are name, version, "
                         "edition, license, and entry.");
            }
            if (!seenProjectKeys.insert(key).second) {
                fail(lineNumber, "duplicate project config key: '" +
                                     key + "'. Hint: keep one '" +
                                     key + "' line.");
            }
            std::string parsed;
            std::string stringError;
            if (!parseTomlString(value, &parsed, &stringError)) {
                fail(lineNumber, "project config key '" + key + "' " +
                                     stringError + ". Hint: write " +
                                     key + " = \"...\".");
            }
            if (key == "name") manifest.name = parsed;
            if (key == "version") manifest.version = parsed;
            if (key == "edition") {
                manifest.edition = parsed;
                edition = parsed;
                if (!claw::frontend::compat::isKnownEdition(parsed)) {
                    fail(lineNumber,
                         "unknown project edition '" + parsed +
                             "'. Hint: known editions are " +
                             claw::frontend::compat::
                                 knownEditionsList() +
                             "; write edition = \"" +
                             claw::frontend::compat::
                                 currentEdition() +
                             "\" under [project] for the current "
                             "language target.");
                }
            }
            if (key == "entry") {
                manifest.entry = parsed;
                if (parsed != "main.cat" && parsed != "lib.cat") {
                    fail(lineNumber,
                         "project entry must be \"main.cat\" "
                         "(an application; fn main lives only "
                         "in root main.cat) or \"lib.cat\" (a "
                         "library package whose root lib.cat "
                         "is its public API gate). Hint: set "
                         "entry = \"main.cat\" or entry = "
                         "\"lib.cat\" and keep that file in "
                         "the project root.");
                }
            }
            continue;
        }
        // [dependencies]
        if (!isDependencyName(key)) {
            fail(lineNumber,
                 "dependency names are lowercase import roots and "
                 "must not shadow a reserved root (work, std, "
                 "core, sys, main, lib, super). Hint: rename '" +
                     key + "' to a plain lowercase identifier "
                     "matching its project name.");
        }
        if (manifest.dependencies.count(key) != 0) {
            fail(lineNumber, "duplicate dependency declaration: '" +
                                 key + "'. Hint: keep one "
                                 "declaration of '" +
                                 key + "'.");
        }
        DependencySpec spec;
        if (!value.empty() &&
            (value.front() == '"' || value.front() == '\'')) {
            std::string stringError;
            if (!parseTomlString(value, &spec.version, &stringError)) {
                fail(lineNumber, "dependency '" + key + "' " +
                                     stringError + ". Hint: write " +
                                     key + " = \"0.1.0\".");
            }
        } else if (!value.empty() && value.front() == '{' &&
                   value.back() == '}') {
            const std::string inner =
                trim(std::string_view(value).substr(1, value.size() - 2));
            std::set<std::string> seenKeys;
            size_t start = 0;
            while (!inner.empty() && start <= inner.size()) {
                // Split on unquoted commas at brace depth zero.
                size_t comma = std::string::npos;
                QuoteState state = QuoteState::None;
                bool escaped = false;
                int depth = 0;
                for (size_t i = start; i < inner.size(); ++i) {
                    const char c = inner[i];
                    if (state == QuoteState::None) {
                        if (c == '{') ++depth;
                        if (c == '}' && depth > 0) --depth;
                        if (c == ',' && depth == 0) {
                            comma = i;
                            break;
                        }
                    }
                    state = advanceQuoteState(state, c, &escaped);
                }
                const std::string entry = trim(std::string_view(inner).substr(
                    start, comma == std::string::npos
                               ? std::string::npos
                               : comma - start));
                if (entry.empty()) {
                    fail(lineNumber,
                         "dependency inline table entries must be "
                         "separated by single commas with no "
                         "trailing comma. Hint: write { git = "
                         "\"...\", tag = \"v0.1.0\" }.");
                }
                const size_t entryEqual = findUnquotedChar(entry, '=');
                if (entryEqual == std::string::npos) {
                    fail(lineNumber,
                         "dependency inline table entries must use "
                         "'key = value'. Hint: write { git = "
                         "\"...\", tag = \"v0.1.0\" }.");
                }
                const std::string entryKey =
                    trim(std::string_view(entry).substr(0, entryEqual));
                const std::string entryValue =
                    trim(std::string_view(entry).substr(entryEqual + 1));
                if (!seenKeys.insert(entryKey).second) {
                    fail(lineNumber, "duplicate key '" + entryKey +
                                         "' in dependency '" + key +
                                         "'. Hint: keep one '" +
                                         entryKey + "' entry.");
                }
                if (entryKey == "branch") {
                    fail(lineNumber,
                         "dependency '" + key +
                             "' pins a branch, which moves; a "
                             "dependency source is pinned exactly. "
                             "Hint: pin a tag instead: " +
                             key + " = { git = \"...\", tag = "
                             "\"v0.1.0\" }, or a full revision: " +
                             key + " = { git = \"...\", rev = "
                             "\"<40-hex revision>\" }.");
                }
                std::string* slot = nullptr;
                if (entryKey == "version") slot = &spec.version;
                if (entryKey == "path") slot = &spec.path;
                if (entryKey == "git") slot = &spec.git;
                if (entryKey == "tag") slot = &spec.tag;
                if (entryKey == "rev") slot = &spec.rev;
                if (slot == nullptr) {
                    fail(lineNumber,
                         "unknown dependency config key: '" +
                             entryKey +
                             "'. Hint: a dependency holds exactly "
                             "one source: path = \"../" +
                             key + "\", a registry version, or git "
                             "= \"...\" pinned by tag or rev.");
                }
                std::string stringError;
                if (!parseTomlString(entryValue, slot, &stringError)) {
                    fail(lineNumber, "dependency '" + key + "' key '" +
                                         entryKey + "' " + stringError +
                                         ". Hint: write " + entryKey +
                                         " = \"...\".");
                }
                if (comma == std::string::npos) break;
                start = comma + 1;
            }
        } else {
            fail(lineNumber,
                 "dependency values must be a quoted version "
                 "string or an inline table. Hint: write " +
                     key + " = { path = \"../" + key + "\" }, " +
                     key + " = \"0.1.0\", or " + key +
                     " = { git = \"...\", tag = \"v0.1.0\" }.");
        }
        // A manifest is portable text: the Windows spelling
        // of a path dependency (..\lib) or a local git
        // source (D:\repos\lib) names the same folder as
        // the POSIX spelling, so both canonicalize to '/'
        // here -- the form paw.lock records and every OS
        // resolves. A backslash is never a filename
        // character in a package path (the extraction rule),
        // so nothing else can be meant. Claw's config reader
        // applies the same rule.
        for (char& ch : spec.path) {
            if (ch == '\\') ch = '/';
        }
        for (char& ch : spec.git) {
            if (ch == '\\') ch = '/';
        }
        // One source, pinned exactly.
        const int sources = (!spec.path.empty() ? 1 : 0) +
                            (!spec.git.empty() ? 1 : 0) +
                            (!spec.version.empty() &&
                                     spec.path.empty()
                                 ? 1
                                 : 0);
        if (sources == 0) {
            fail(lineNumber,
                 "dependency '" + key +
                     "' declares no source. Hint: write " + key +
                     " = { path = \"../" + key +
                     "\" } for a local library package, " + key +
                     " = \"0.1.0\" for a registry version, or " +
                     key + " = { git = \"...\", tag = \"v0.1.0\" } "
                     "for a pinned git dependency.");
        }
        if (!spec.git.empty() && !spec.path.empty()) {
            fail(lineNumber,
                 "dependency '" + key +
                     "' declares two sources (path and git); a "
                     "dependency has exactly one source. Hint: "
                     "keep the one that should resolve.");
        }
        if (!spec.git.empty() && !spec.version.empty()) {
            fail(lineNumber,
                 "dependency '" + key +
                     "' declares two sources (git and version); "
                     "a dependency has exactly one source, and a "
                     "git pin's version is whatever the pinned "
                     "revision declares, recorded in paw.lock. "
                     "Hint: drop version, or use the registry "
                     "form " +
                     key + " = \"" + spec.version + "\".");
        }
        if (spec.git.empty() &&
            (!spec.tag.empty() || !spec.rev.empty())) {
            fail(lineNumber,
                 "dependency '" + key + "' pins a " +
                     (!spec.tag.empty() ? std::string("tag")
                                        : std::string("rev")) +
                     " without a git source. Hint: write " + key +
                     " = { git = \"...\", " +
                     (!spec.tag.empty() ? "tag" : "rev") +
                     " = \"...\" }.");
        }
        if (!spec.git.empty()) {
            std::string why;
            if (!isValidGitUrl(spec.git, &why)) {
                fail(lineNumber, "dependency '" + key +
                                     "' git URL " + why +
                                     ". Hint: write git = "
                                     "\"https://example.invalid/" +
                                     key + ".git\".");
            }
            if (spec.tag.empty() == spec.rev.empty()) {
                fail(lineNumber,
                     "dependency '" + key +
                         "' git source must be pinned by exactly "
                         "one of tag or rev; an unpinned git "
                         "dependency would drift. Hint: write " +
                         key + " = { git = \"" + spec.git +
                         "\", tag = \"v0.1.0\" }.");
            }
            if (!spec.tag.empty() && !isValidTag(spec.tag)) {
                fail(lineNumber,
                     "dependency '" + key + "' tag '" + spec.tag +
                         "' is not a plain tag name. Hint: pin a "
                         "tag like \"v0.1.0\".");
            }
            if (!spec.rev.empty() && !isFullRevision(spec.rev)) {
                fail(lineNumber,
                     "dependency '" + key + "' rev '" + spec.rev +
                         "' is not a full 40-hex revision; a short "
                         "or symbolic rev is not a pin. Hint: use "
                         "the full revision from `git rev-parse "
                         "HEAD`, or pin a tag.");
            }
        }
        if (!spec.version.empty() && !isExactVersion(spec.version)) {
            fail(lineNumber,
                 "dependency '" + key + "' version '" +
                     spec.version +
                     "' is not an exact MAJOR.MINOR.PATCH "
                     "version. Hint: write " +
                     key + " = \"0.1.0\"; version ranges are not "
                     "resolved yet.");
        }
        manifest.dependencies[key] = std::move(spec);
    }
    if (!sawProject) {
        fail(1, "workspace config must contain a [project] "
                "section. Hint: add [project] with name, version, "
                "and edition.");
    }
    if (!sawDependencies) {
        fail(1, "workspace config must contain a [dependencies] "
                "section. Hint: add an empty [dependencies] "
                "section if the project has no dependencies.");
    }
    if (manifest.name.empty()) {
        fail(1, "project config must define a non-empty "
                "project.name. Hint: write name = \"my_project\" "
                "under [project].");
    }
    if (manifest.version.empty()) {
        fail(1, "project config must define a non-empty "
                "project.version. Hint: write version = \"0.1.0\" "
                "under [project].");
    }
    // Edition is required manifest identity for a fetched
    // package; a package without it must fail fetch, not the
    // consumer's first build after caching and locking. A
    // present edition was already checked against the known
    // edition table above (named by language version while
    // Cat is 0.x), so only absence remains to reject here.
    if (edition.empty()) {
        fail(1, std::string(
                    "project config must define "
                    "project.edition. Hint: write edition = \"") +
                    claw::frontend::compat::currentEdition() +
                    "\" under [project] for the current "
                    "language target.");
    }
    return manifest;
}

} // namespace paw
