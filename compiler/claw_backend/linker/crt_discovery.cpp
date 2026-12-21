#include "claw_backend/linker/crt_discovery.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace claw::native::link {
namespace {

bool isFile(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error);
}

bool isDir(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::is_directory(path, error);
}

std::filesystem::path firstExisting(const std::vector<std::filesystem::path>& candidates,
                                    const char* what,
                                    std::string& missing) {
    for (const auto& candidate : candidates) {
        if (isFile(candidate)) {
            return candidate;
        }
    }
    if (!missing.empty()) {
        missing += "; ";
    }
    missing += what;
    missing += " (searched:";
    for (const auto& candidate : candidates) {
        missing += " " + candidate.string();
    }
    missing += ")";
    return {};
}

std::vector<std::filesystem::path> inDirs(const std::vector<std::filesystem::path>& dirs,
                                          const char* name) {
    std::vector<std::filesystem::path> candidates;
    for (const auto& dir : dirs) {
        candidates.push_back(dir / name);
    }
    return candidates;
}

// Highest complete GCC installation across the known distro layouts.
// Complete means the PIE CRT pair, libgcc.a and a resolvable libgcc_s
// (linker script in the GCC dir, or the shared object in a glibc dir):
// a partial highest version must not shadow a complete lower one and
// die inside LLD with a raw -lgcc_s error.
std::filesystem::path discoverGccDir(const std::vector<std::filesystem::path>& glibcDirs,
                                     std::string& missing) {
    const bool libgccSInGlibc = [&]() {
        for (const auto& dir : glibcDirs) {
            if (isFile(dir / "libgcc_s.so") || isFile(dir / "libgcc_s.so.1")) {
                return true;
            }
        }
        return false;
    }();
    std::vector<std::pair<std::vector<long>, std::filesystem::path>> versions;
    for (const auto& root : detail::gccRootCandidates()) {
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(root, error)) {
            if (!entry.is_directory(error)) {
                continue;
            }
            const auto version =
                detail::parseGccVersion(entry.path().filename().string());
            if (!version.has_value()) {
                continue;
            }
            const std::filesystem::path dir = entry.path();
            if (isFile(dir / "crtbeginS.o") && isFile(dir / "crtendS.o") &&
                isFile(dir / "libgcc.a") &&
                (isFile(dir / "libgcc_s.so") || libgccSInGlibc)) {
                versions.emplace_back(*version, dir);
            }
        }
    }
    if (versions.empty()) {
        if (!missing.empty()) {
            missing += "; ";
        }
        missing += "GCC CRT objects crtbeginS.o/crtendS.o/libgcc.a/libgcc_s "
                   "(searched:";
        for (const auto& root : detail::gccRootCandidates()) {
            missing += " " + root.string() + "/<version>";
        }
        missing += ")";
        return {};
    }
    std::sort(versions.begin(), versions.end(),
              [](const auto& left, const auto& right) {
                  return left.first < right.first;
              });
    return versions.back().second;
}

} // namespace

namespace detail {

std::vector<std::filesystem::path> glibcDirCandidates() {
    // Debian/Ubuntu multiarch first (proven), then Fedora/RHEL lib64
    // and Arch lib layouts (implemented, not yet proven on those
    // distros in this environment).
    return {
        "/usr/lib/x86_64-linux-gnu",
        "/lib/x86_64-linux-gnu",
        "/usr/lib64",
        "/lib64",
        "/usr/lib",
        "/lib",
    };
}

std::vector<std::filesystem::path> gccRootCandidates() {
    return {
        "/usr/lib/gcc/x86_64-linux-gnu",      // Debian/Ubuntu
        "/usr/lib/gcc/x86_64-redhat-linux",   // Fedora/RHEL
        "/usr/lib/gcc/x86_64-pc-linux-gnu",   // Arch
        "/usr/lib64/gcc/x86_64-redhat-linux", // Fedora/RHEL lib64 variant
        "/usr/lib64/gcc/x86_64-linux-gnu",
    };
}

std::optional<std::vector<long>> parseGccVersion(std::string_view name) {
    // "13" (Debian), "14.2.1" (Arch/Fedora dotted). Anything else --
    // suffixes, empty components -- is not a version directory.
    if (name.empty()) {
        return std::nullopt;
    }
    std::vector<long> parts;
    std::size_t start = 0;
    while (start <= name.size()) {
        const std::size_t dot = name.find('.', start);
        const std::string_view part = name.substr(
            start, dot == std::string_view::npos ? std::string_view::npos
                                                 : dot - start);
        if (part.empty() || part.size() > 6) {
            return std::nullopt;
        }
        long value = 0;
        for (const char c : part) {
            if (c < '0' || c > '9') {
                return std::nullopt;
            }
            value = value * 10 + (c - '0');
        }
        parts.push_back(value);
        if (dot == std::string_view::npos) {
            break;
        }
        start = dot + 1;
    }
    return parts;
}

} // namespace detail

ElfCrtLayout discoverElfCrtLayout() {
    const std::vector<std::filesystem::path> glibcDirs = detail::glibcDirCandidates();
    std::string missing;
    ElfCrtLayout layout;
    layout.scrt1 = firstExisting(inDirs(glibcDirs, "Scrt1.o"), "Scrt1.o", missing);
    layout.crti = firstExisting(inDirs(glibcDirs, "crti.o"), "crti.o", missing);
    layout.crtn = firstExisting(inDirs(glibcDirs, "crtn.o"), "crtn.o", missing);
    layout.dynamicLinker = firstExisting(
        {"/lib64/ld-linux-x86-64.so.2",
         "/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2",
         "/usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2",
         "/usr/lib64/ld-linux-x86-64.so.2",
         "/usr/lib/ld-linux-x86-64.so.2",
         "/lib/ld-linux-x86-64.so.2"},
        "dynamic linker ld-linux-x86-64.so.2", missing);
    const std::filesystem::path gccDir = discoverGccDir(glibcDirs, missing);
    if (!gccDir.empty()) {
        layout.crtbeginS = gccDir / "crtbeginS.o";
        layout.crtendS = gccDir / "crtendS.o";
        layout.libraryDirs.push_back(gccDir);
    }
    for (const auto& dir : glibcDirs) {
        if (isDir(dir)) {
            layout.libraryDirs.push_back(dir);
        }
    }
    if (!missing.empty()) {
        throw std::runtime_error(
            "Cat LLD link cannot find the glibc/GCC startup files it must "
            "discover itself: " +
            missing +
            ". Install the glibc development files and GCC runtime objects "
            "for x86_64 (the same files the clang driver used). "
            "No fallback was attempted.");
    }
    return layout;
}

} // namespace claw::native::link
