#pragma once

#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace claw::native::link {

// Startup/CRT pieces Cat must locate itself now that no clang driver
// discovers them. Linux x86_64 glibc only; anything else is rejected by
// the caller before discovery. The user machine still needs the glibc
// development files and GCC CRT objects installed (the same files the
// clang driver used); Cat states that dependency instead of hiding it.
struct ElfCrtLayout {
    std::filesystem::path scrt1;       // Scrt1.o (PIE startup, _start)
    std::filesystem::path crti;        // crti.o
    std::filesystem::path crtn;        // crtn.o
    std::filesystem::path crtbeginS;   // crtbeginS.o (GCC, shared/PIE)
    std::filesystem::path crtendS;     // crtendS.o (GCC, shared/PIE)
    std::filesystem::path dynamicLinker; // /lib64/ld-linux-x86-64.so.2
    std::vector<std::filesystem::path> libraryDirs; // -L search order
};

namespace detail {
// Path logic, exposed for unit tests. Debian/Ubuntu multiarch layouts
// are proven; Fedora/RHEL and Arch layouts are implemented from their
// documented install paths but not yet proven on those distros.
std::vector<std::filesystem::path> glibcDirCandidates();
std::vector<std::filesystem::path> gccRootCandidates();
// "13" or dotted "14.2.1"; nullopt for anything else.
std::optional<std::vector<long>> parseGccVersion(std::string_view name);
} // namespace detail

// Searches the documented glibc/GCC locations in order. Throws
// std::runtime_error naming every missing piece and the searched paths;
// there is no fallback to an external compiler driver.
ElfCrtLayout discoverElfCrtLayout();

} // namespace claw::native::link
