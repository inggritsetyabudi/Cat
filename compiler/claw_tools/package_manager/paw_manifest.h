#pragma once

// Paw's reader for the one manifest, claw.toml (ratified
// 2026-12-31: Paw is the separate package manager, there is no
// paw.toml). Paw parses only what fetching needs -- project
// identity and [dependencies] -- with the same one-source
// dependency rules claw enforces (path / registry version /
// git pinned by tag or rev; a branch is never a pin). claw
// remains the authority on the full manifest at build time;
// this parser rejects by name anything fetch cannot honor
// honestly instead of guessing.

#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>

namespace paw {

// One named, tutored failure. The message is the whole
// diagnostic (what is wrong plus the Hint: form); main prints
// it behind "error: " and exits nonzero.
struct PawError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct DependencySpec {
    // Exactly one source (ratified): a local `path`, a
    // registry `version`, or a `git` URL pinned by exactly
    // one of `tag` / `rev`. `version` may accompany `path`
    // as an assertion only.
    std::string version;
    std::string path;
    std::string git;
    std::string tag;
    std::string rev;
};

struct Manifest {
    std::filesystem::path path;
    std::string name;
    std::string version;
    // Language edition the package targets; empty when the
    // manifest omits it (claw defaults to the current one).
    std::string edition;
    std::string entry;
    // Sorted by name: fetch order and diagnostics are
    // deterministic.
    std::map<std::string, DependencySpec> dependencies;
};

// Parse claw.toml at `path`. Throws PawError naming the file
// and line on any malformed or unhonorable declaration.
Manifest loadManifest(const std::filesystem::path& path);

// Exact SemVer core "MAJOR.MINOR.PATCH" (lock format version 1
// has no pre-release/build suffix), same rule as claw.
bool isExactVersion(const std::string& text);

// A lowercase import-root dependency name, same rule as claw.
bool isDependencyName(const std::string& name);

// A full 40-hex lowercase git revision: the only rev pin.
bool isFullRevision(const std::string& text);

} // namespace paw
