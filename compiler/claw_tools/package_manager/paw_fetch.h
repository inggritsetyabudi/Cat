#pragma once

// `paw fetch`, stage one (ratified 2026-12-31): Paw is the
// separate package manager; it owns ~/.paw (PAW_HOME
// overrides), writes paw.lock beside the one manifest
// claw.toml, and fills the immutable package cache so that
// `claw build` stays offline. This stage fetches git
// dependencies pinned by tag or full revision, plus their
// transitive git dependencies. Path dependencies are local
// and are walked (read-only) only so their git dependencies
// are locked too. Registry (version-only) dependencies are
// rejected by name: the registry does not exist yet, and Paw
// never pretends otherwise.

#include <filesystem>
#include <functional>
#include <string>

namespace paw {

struct FetchReport {
    size_t fetched = 0;  // newly cloned into the cache
    size_t cached = 0;   // already present, checksum verified
    size_t locked = 0;   // entries written to paw.lock
};

// Fetch every git dependency of the project at `projectRoot`
// into the Paw cache and write its paw.lock deterministically.
// `note` receives one plain-text progress line per event (the
// caller owns color). Throws PawError on any named failure;
// on failure paw.lock is left untouched.
FetchReport fetchProject(
    const std::filesystem::path& projectRoot,
    const std::function<void(const std::string&)>& note);

// $PAW_HOME, else ~/.paw (USERPROFILE on Windows): the same
// one rule claw reads by.
std::filesystem::path pawHomeDir();

} // namespace paw
