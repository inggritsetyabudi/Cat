#include "claw_driver/workspace/workspace.h"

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
    // A guessed linking section (`[link]` and friends): diagnosed
    // once by name, its entries swallowed so the one staged
    // boundary is the error, not a cascade of generic ones.
    LinkStaged,
};

// `claw.toml` keeps linking options only (PRD section 22.6), but
// the linking keys themselves are not pinned yet: only the default
// libc resolves, so non-libc libraries (libm included) cannot be
// linked. A guessed linking key/section is therefore rejected by
// name with that boundary instead of a generic unknown-key error;
// no link syntax is invented here.
bool isLinkingKey(std::string_view key) {
    return key == "link" || key == "linking" || key == "libraries" ||
        key == "library" || key == "link_libraries" ||
        key == "search_paths" || key == "link_search_paths" ||
        key == "native_libraries";
}

std::string linkingKeysStagedMessage(const std::string& spelled) {
    return "Linking option '" + spelled +
        "' is not supported yet: claw.toml keeps linking options "
        "only (foreign signatures belong in code, in "
        "`foreign c { ... }`), but the linking keys are not pinned "
        "yet, so only the default libc resolves and non-libc "
        "libraries (libm included) cannot be linked today. Hint: "
        "remove the linking option and call only default-libc "
        "symbols through `foreign c` until the linking keys are "
        "decided.";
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

bool isQuotedString(std::string_view value) {
    return value.size() >= 2 && value.front() == '"' && value.back() == '"';
}

std::string unquoteString(std::string_view value) {
    return std::string(value.substr(1, value.size() - 2));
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

bool isEditionLiteralValid(const std::string& edition) {
    return edition.size() == 4 &&
        std::all_of(edition.begin(), edition.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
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

// A dependency inline table carries configuration only (today:
// `version`). Foreign signatures are not config: they live only
// in code, in `foreign c { ... }` blocks (PRD section 22.6), so
// any other key is a generic unknown-key error tutoring that
// form -- there is no special case for a signature-shaped entry.
bool parseTomlDependencyInlineSpec(
    const std::filesystem::path& path,
    size_t lineNumber,
    size_t valueColumn,
    const std::string& dependencyName,
    std::string_view value,
    std::vector<Diagnostic>* diagnostics,
    std::string* version) {
    if (!version || value.size() < 2 || value.front() != '{' || value.back() != '}') {
        pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Dependency inline tables must use '{ ... }'. Hint: write foo = { version = \"0.1.0\" }.");
        return false;
    }

    std::string parsedVersion;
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

        if (key == "version") {
            std::string stringError;
            if (!parseTomlString(entryValue, &parsedVersion, &stringError)) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Dependency inline table key 'version' " + stringError + ". Hint: write version = \"0.1.0\".");
                return false;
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
                "configuration only (for example `version`); foreign "
                "signatures belong in code, in a "
                "`foreign c { fn name(...) -> Type }` block, called "
                "inside `raw { }` behind a safe wrapper.");
        return false;
    }

    *version = std::move(parsedVersion);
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
    std::unordered_set<std::string> seenProjectKeys;
    std::unordered_set<std::string> seenDependencies;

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
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Invalid TOML section header. Hint: write [project] or [dependencies] on its own line.");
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
            } else if (isLinkingKey(sectionName)) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), linkingKeysStagedMessage("[" + sectionName + "]"));
                currentSection = ConfigSection::LinkStaged;
            } else {
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Unsupported config section '[" + sectionName + "]'. Hint: claw.toml has [project] and [dependencies] sections only; remove this section or move its entries there.");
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
            pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Config entries must be placed inside [project] or [dependencies]. Hint: move this line under the [project] or [dependencies] header it belongs to.");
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
            else if (key == "version") config.version = parsedValue;
            else if (key == "edition") config.edition = parsedValue;
            else if (key == "license") config.license = parsedValue;
            else if (key == "entry") {
                config.entry = parsedValue;
                if (parsedValue != "main.cat") pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Project entry must be \"main.cat\" in the project root; fn main lives only in root main.cat. Hint: move the entry file to main.cat in the root and set entry = \"main.cat\".");
            }
            continue;
        }

        if (!isIdentifier(key)) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, 1, std::max<size_t>(1, equalPos), "Dependency names must be valid identifiers so they can be imported as module roots. Hint: rename the dependency to a plain identifier such as my_lib.");
            continue;
        }
        if (!seenDependencies.insert(key).second) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, 1, std::max<size_t>(1, equalPos), "Duplicate dependency declaration: '" + key + "'. Hint: keep one declaration of '" + key + "' and remove the other.");
            continue;
        }
        if (value.empty()) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, 1, "Dependency values must be a quoted version string or an inline table. Hint: write foo = \"0.1.0\" or foo = { version = \"0.1.0\" }.");
            continue;
        }

        std::string dependencyVersion;
        std::string stringError;
        if (!value.empty() && (value.front() == '"' || value.front() == '\'')) {
            if (!parseTomlString(value, &dependencyVersion, &stringError)) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Dependency '" + key + "' " + stringError + ". Hint: write " + key + " = \"0.1.0\".");
                continue;
            }
        } else if (value.front() == '{' && value.back() == '}') {
            if (!parseTomlDependencyInlineSpec(path, lineNumber, valueColumn, key, value, diagnostics, &dependencyVersion)) {
                continue;
            }
        } else {
            pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Dependency values must be a quoted version string or an inline table. Hint: write foo = \"0.1.0\" or foo = { version = \"0.1.0\" }.");
            continue;
        }

        config.dependencies[key] = dependencyVersion;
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
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Project config must define a non-empty project.version. Hint: write version = \"0.1.0\" under [project].");
    }
    if (config.edition.empty()) {
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Project config must define project.edition. Hint: write edition = \"2025\" under [project].");
    } else if (!isEditionLiteralValid(config.edition)) {
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Project edition must be a quoted year like \"2025\". Hint: set edition = \"2025\".");
    }

    return config;
}

ProjectConfig parseYamlConfig(
    const std::filesystem::path& path,
    const std::string& source,
    std::vector<Diagnostic>* diagnostics) {
    ProjectConfig config;
    config.path = path;

    ConfigSection currentSection = ConfigSection::None;
    bool sawProjectSection = false;
    bool sawDependenciesSection = false;
    std::unordered_set<std::string> seenProjectKeys;
    std::unordered_set<std::string> seenDependencies;

    std::istringstream lines(source);
    std::string rawLine;
    size_t lineNumber = 0;
    while (std::getline(lines, rawLine)) {
        ++lineNumber;
        const std::string line = removeConfigComment(rawLine);
        if (line.empty()) {
            continue;
        }

        size_t indent = 0;
        while (indent < line.size() && line[indent] == ' ') {
            ++indent;
        }

        if (indent == 0) {
            if (line.back() != ':') {
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Expected a top-level YAML section ending with ':'.");
                currentSection = ConfigSection::None;
                continue;
            }

            const std::string sectionName = trim(std::string_view(line).substr(0, line.size() - 1));
            if (sectionName == "project") {
                if (sawProjectSection) {
                    pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Duplicate project: section. Hint: merge both project: sections into one.");
                }
                sawProjectSection = true;
                currentSection = ConfigSection::Project;
            } else if (sectionName == "dependencies") {
                if (sawDependenciesSection) {
                    pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Duplicate dependencies: section. Hint: merge both dependencies: sections into one.");
                }
                sawDependenciesSection = true;
                currentSection = ConfigSection::Dependencies;
            } else if (isLinkingKey(sectionName)) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), linkingKeysStagedMessage(sectionName + ":"));
                currentSection = ConfigSection::LinkStaged;
            } else {
                pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Unsupported YAML section '" + sectionName + "'. Hint: the config has project: and dependencies: sections only.");
                currentSection = ConfigSection::None;
            }
            continue;
        }

        if (currentSection == ConfigSection::LinkStaged) {
            continue;
        }
        if (currentSection == ConfigSection::None) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Config entries must be placed inside project: or dependencies:.");
            continue;
        }
        if (indent < 2) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "YAML config entries must be indented under their section.");
            continue;
        }

        const std::string entry = trim(std::string_view(line).substr(indent));
        const size_t colonPos = findUnquotedChar(entry, ':');
        if (colonPos == std::string::npos) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, indent + 1, entry.size(), "Expected 'key: value' in YAML config.");
            continue;
        }

        const std::string key = trim(std::string_view(entry).substr(0, colonPos));
        const std::string value = trim(std::string_view(entry).substr(colonPos + 1));
        const size_t valueColumn = indent + colonPos + 2;

        if (currentSection == ConfigSection::Project) {
            if (!isIdentifier(key)) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, indent + 1, std::max<size_t>(1, colonPos), "Invalid project key: '" + key + "'.");
                continue;
            }
            if (key != "name" && key != "version" && key != "edition" && key != "license" && key != "entry") {
                if (isLinkingKey(key)) {
                    pushConfigDiagnostic(diagnostics, path, lineNumber, indent + 1, std::max<size_t>(1, colonPos), linkingKeysStagedMessage(key));
                } else {
                    pushConfigDiagnostic(diagnostics, path, lineNumber, indent + 1, std::max<size_t>(1, colonPos), "Unknown project config key: '" + key + "'. Hint: project keys are name, version, edition, license, and entry; remove or rename this key.");
                }
                continue;
            }
            if (!seenProjectKeys.insert(key).second) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, indent + 1, std::max<size_t>(1, colonPos), "Duplicate project config key: '" + key + "'. Hint: keep one '" + key + "' line and remove the other.");
                continue;
            }
            if (!isQuotedString(value)) {
                pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Project config values must use quoted strings.");
                continue;
            }

            const std::string parsedValue = unquoteString(value);
            if (key == "name") config.name = parsedValue;
            else if (key == "version") config.version = parsedValue;
            else if (key == "edition") config.edition = parsedValue;
            else if (key == "license") config.license = parsedValue;
            else if (key == "entry") {
                config.entry = parsedValue;
                if (parsedValue != "main.cat") pushConfigDiagnostic(diagnostics, path, lineNumber, 1, line.size(), "Project entry must be \"main.cat\" in the project root; fn main lives only in root main.cat. Hint: move the entry file to main.cat in the root and set entry = \"main.cat\".");
            }
            continue;
        }

        if (!isIdentifier(key)) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, indent + 1, std::max<size_t>(1, colonPos), "Dependency names must be valid identifiers so they can be imported as module roots. Hint: rename the dependency to a plain identifier such as my_lib.");
            continue;
        }
        if (!seenDependencies.insert(key).second) {
            pushConfigDiagnostic(diagnostics, path, lineNumber, indent + 1, std::max<size_t>(1, colonPos), "Duplicate dependency declaration: '" + key + "'. Hint: keep one declaration of '" + key + "' and remove the other.");
            continue;
        }
        if (value.empty()) {
            config.dependencies[key] = "";
            continue;
        }
        if (isQuotedString(value) || value == "{}") {
            config.dependencies[key] =
                value == "{}" ? std::string{} : unquoteString(value);
            continue;
        }

        pushConfigDiagnostic(diagnostics, path, lineNumber, valueColumn, std::max<size_t>(1, value.size()), "Dependency values must be a quoted version string or {}.");
    }

    if (!sawProjectSection) {
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Workspace config must contain a project: section.");
    }
    if (!sawDependenciesSection) {
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Workspace config must contain a dependencies: section.");
    }
    if (config.name.empty()) {
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Project config must define a non-empty project.name. Hint: write name = \"my_project\" under [project].");
    }
    if (config.version.empty()) {
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Project config must define a non-empty project.version. Hint: write version = \"0.1.0\" under [project].");
    }
    if (config.edition.empty()) {
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Project config must define project.edition. Hint: write edition = \"2025\" under [project].");
    } else if (!isEditionLiteralValid(config.edition)) {
        pushConfigDiagnostic(diagnostics, path, 1, 1, 1, "Project edition must be a quoted year like \"2025\". Hint: set edition = \"2025\".");
    }

    return config;
}

} // namespace

ProjectConfig ProjectLoader::loadProjectConfig(const std::filesystem::path& path) const {
    const auto normalized = normalizePath(path);
    const std::string source = readFileText(normalized);
    std::vector<Diagnostic> diagnostics;

    ProjectConfig config;
    const auto extension = normalized.extension().string();
    if (extension == ".toml") {
        config = parseTomlConfig(normalized, source, &diagnostics);
    } else if (extension == ".yaml" || extension == ".yml") {
        config = parseYamlConfig(normalized, source, &diagnostics);
    } else {
        throwDiagnostic(normalized, "config", "Unsupported workspace config file type.");
    }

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
