#pragma once

// Compatibility editions and API dating (ratified design
// decision, 2027-01-01; user contract in
// docs/language/compatibility.md). One header owns the policy
// numbers so the parser (annotation validation), semantic
// analysis (use-site gating), the workspace loader (claw.toml
// edition), and `claw doc` can never disagree:
//
// - A project targets a language edition in claw.toml. While Cat
//   is 0.x an edition is named by the language version it
//   targets (`"0.4"` is current); annual edition names start at
//   1.0. An absent edition defaults to the current one so older
//   projects keep working, and an unknown edition is an error,
//   never a guess.
// - Breaking changes land only in a major release; while Cat is
//   0.x the minor number is the breaking number.
// - An API is deprecated for exactly one release before removal.
// - There is no ABI promise across releases.

#include <optional>
#include <string>
#include <string_view>

namespace claw::frontend::compat {

// A Semantic Version, exactly MAJOR.MINOR.PATCH with no leading
// zeros (the annotation and manifest spelling; pre-release and
// build metadata are not part of the compatibility surface).
struct Version {
    unsigned major = 0;
    unsigned minor = 0;
    unsigned patch = 0;

    friend bool operator==(const Version&, const Version&) = default;
    friend bool operator<(const Version& a, const Version& b) {
        if (a.major != b.major) return a.major < b.major;
        if (a.minor != b.minor) return a.minor < b.minor;
        return a.patch < b.patch;
    }
    friend bool operator<=(const Version& a, const Version& b) {
        return a < b || a == b;
    }
    friend bool operator>(const Version& a, const Version& b) {
        return b < a;
    }
    friend bool operator>=(const Version& a, const Version& b) {
        return b <= a;
    }

    std::string str() const {
        return std::to_string(major) + "." + std::to_string(minor) +
               "." + std::to_string(patch);
    }
};

inline std::optional<Version> parseVersion(std::string_view text) {
    unsigned parts[3] = {0, 0, 0};
    size_t part = 0;
    size_t begin = 0;
    for (size_t i = 0; i <= text.size(); ++i) {
        if (i != text.size() && text[i] != '.') {
            continue;
        }
        if (part >= 3) {
            return std::nullopt;
        }
        const std::string_view piece = text.substr(begin, i - begin);
        if (piece.empty() || piece.size() > 9 ||
            (piece.size() > 1 && piece.front() == '0')) {
            return std::nullopt;
        }
        unsigned value = 0;
        for (const char c : piece) {
            if (c < '0' || c > '9') {
                return std::nullopt;
            }
            value = value * 10 + static_cast<unsigned>(c - '0');
        }
        parts[part++] = value;
        begin = i + 1;
    }
    if (part != 3) {
        return std::nullopt;
    }
    return Version{parts[0], parts[1], parts[2]};
}

// The known editions and the language version each targets.
// Adding an edition is a language decision: extend this table
// (and the docs) in the same slice that ratifies it.
struct EditionInfo {
    const char* edition;
    Version languageVersion;
};

inline constexpr EditionInfo kKnownEditions[] = {
    {"0.3", Version{0, 3, 0}},
    {"0.4", Version{0, 4, 0}},
};

inline const char* currentEdition() {
    return kKnownEditions[sizeof(kKnownEditions) /
                           sizeof(kKnownEditions[0]) - 1]
        .edition;
}

inline std::optional<Version> editionLanguageVersion(
    std::string_view edition) {
    for (const auto& info : kKnownEditions) {
        if (edition == info.edition) {
            return info.languageVersion;
        }
    }
    return std::nullopt;
}

inline bool isKnownEdition(std::string_view edition) {
    return editionLanguageVersion(edition).has_value();
}

// `"0.3", "0.4"` for tutor diagnostics.
inline std::string knownEditionsList() {
    std::string list;
    for (const auto& info : kKnownEditions) {
        if (!list.empty()) {
            list += ", ";
        }
        list += '"';
        list += info.edition;
        list += '"';
    }
    return list;
}

// The next breaking release after `version`: while Cat is 0.x
// the minor number breaks, from 1.0.0 the major number does.
// Deprecation lasts exactly this one release.
inline Version nextBreakingRelease(const Version& version) {
    if (version.major == 0) {
        return Version{0, version.minor + 1, 0};
    }
    return Version{version.major + 1, 0, 0};
}

// The dating metadata one declaration carries, extracted from
// its `@since` / `@deprecated` annotations by the parser-validated
// AST (Decl::compatMetadata). Travels with the declaration
// through semantic signatures and `share` exports so a use site
// in another module or package gates on the same facts, and
// `claw doc` renders them.
struct CompatMetadata {
    // `@since(version = ..., edition = ..., description = ...)`.
    std::optional<Version> sinceVersion;
    std::string sinceEdition;
    std::string sinceDescription;
    // `@deprecated(since = ..., removed_in = ...,
    // replacement = ..., description = ...)`; the bare form sets
    // only `deprecated`.
    bool deprecated = false;
    std::optional<Version> deprecatedSince;
    std::optional<Version> removedIn;
    std::string replacement;
    std::string deprecatedDescription;

    bool empty() const {
        return !sinceVersion.has_value() && sinceEdition.empty() &&
               !deprecated;
    }
};

} // namespace claw::frontend::compat
