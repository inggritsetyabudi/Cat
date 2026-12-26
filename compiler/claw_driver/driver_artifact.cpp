#include "claw_driver/driver_artifact.h"

#include <cerrno>
#include <cstring>
#include <fstream>
#include <functional>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace claw::driver::artifact_detail {
namespace {

bool lexistsPath(const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    return !error && std::filesystem::exists(status);
}

} // namespace

bool sameFilePath(const std::filesystem::path& a,
                  const std::filesystem::path& b) {
    std::error_code error;
    if (std::filesystem::equivalent(a, b, error) && !error) return true;
    error.clear();
    return std::filesystem::weakly_canonical(
               std::filesystem::absolute(a, error)) ==
           std::filesystem::weakly_canonical(
               std::filesystem::absolute(b, error));
}

// ---------------------------------------------------------------------------
// Prior-artifact proof for implicit destinations.
//
// Setya's rule (26 Dec 2026): an explicitly named output may
// replace the regular file the user pointed at, never a
// source/input; an implicit destination (the .cat.o always,
// the executable when its path is the default, build-info and
// friends) must never silently clobber a user file. A forged
// ELF header is not proof: integrasi30's audit planted a
// 64-byte ET_REL header plus sentinel text at the .cat.o path
// and the old header-only check overwrote it. Proof is now
// one of:
//   * the `.claw.artifact` marker section every object Claw
//     emits carries (exact magic; see addArtifactMarker in
//     native_object.cpp), carried into the linked executable;
//   * for pre-marker artifacts, a bounds-checked ELF parse
//     whose .symtab holds a FILE symbol named `claw` (the
//     program module) or `claw.runtime.ir` plus a defined
//     `main` -- what genuine older Claw artifacts contain.
// A header alone, a truncated file, inconsistent section
// tables, or a generic ELF from another tool prove nothing
// and are refused with the sentinel byte-identical. This is
// an accidental-clobber guard, not a signature: someone who
// can write the artifact path can also delete the file, and
// a deliberately crafted ELF mimicking the legacy symtab
// evidence is out of scope -- the marker is the going-forward
// evidence and old artifacts age out as they are rebuilt.
// ---------------------------------------------------------------------------

constexpr std::string_view kArtifactMarkerMagic = "claw-artifact-v1\n";

struct ElfReader {
    std::uint64_t size = 0;
    // Read exactly `count` bytes at `offset`; false on EOF/error.
    std::function<bool(std::uint64_t, unsigned char*, size_t)> readAt;
};

std::uint16_t elf16(const unsigned char* p) {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}
std::uint32_t elf32(const unsigned char* p) {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}
std::uint64_t elf64(const unsigned char* p) {
    std::uint64_t value = 0;
    for (int i = 7; i >= 0; --i) {
        value = (value << 8) | p[i];
    }
    return value;
}

bool elfRangeOk(const ElfReader& reader, std::uint64_t offset,
                std::uint64_t count) {
    return offset <= reader.size && count <= reader.size - offset;
}

bool readElfBytes(const ElfReader& reader, std::uint64_t offset,
                  std::uint64_t count, std::vector<unsigned char>& out) {
    if (!elfRangeOk(reader, offset, count) || count > (64ull << 20)) {
        return false;
    }
    out.assign(static_cast<size_t>(count), 0);
    return count == 0 || reader.readAt(offset, out.data(), out.size());
}

std::string elfString(const std::vector<unsigned char>& table,
                      std::uint32_t offset) {
    if (offset >= table.size()) {
        return {};
    }
    const char* begin = reinterpret_cast<const char*>(table.data()) + offset;
    const size_t room = table.size() - offset;
    const void* nul = std::memchr(begin, '\0', room);
    if (nul == nullptr) {
        return {};
    }
    return std::string(begin, static_cast<const char*>(nul));
}

bool looksLikePriorArtifact(const ElfReader& reader,
                            bool relocatableObject) {
    std::vector<unsigned char> header;
    if (!readElfBytes(reader, 0, 64, header)) {
        return false;
    }
    if (header[0] != 0x7f || header[1] != 'E' || header[2] != 'L' ||
        header[3] != 'F' || header[4] != 2 /* ELFCLASS64 */ ||
        header[5] != 1 /* ELFDATA2LSB */ || header[6] != 1 /* EV_CURRENT */) {
        return false;
    }
    const unsigned type = elf16(header.data() + 16);
    const unsigned machine = elf16(header.data() + 18);
    if (machine != 62 /* EM_X86_64 */) {
        return false;
    }
    if (relocatableObject ? type != 1 /* ET_REL */
                          : (type != 2 /* ET_EXEC */ && type != 3 /* ET_DYN */)) {
        return false;
    }
    const std::uint64_t sectionOffset = elf64(header.data() + 40);
    const unsigned sectionEntrySize = elf16(header.data() + 58);
    std::uint64_t sectionCount = elf16(header.data() + 60);
    std::uint64_t sectionNameIndex = elf16(header.data() + 62);
    if (sectionOffset == 0 || sectionEntrySize != 64) {
        return false;
    }
    struct Section {
        std::uint32_t name = 0;
        std::uint32_t type = 0;
        std::uint64_t offset = 0;
        std::uint64_t size = 0;
        std::uint32_t link = 0;
        std::uint64_t entrySize = 0;
    };
    const auto readSection = [&](std::uint64_t index,
                                 Section& section) -> bool {
        std::vector<unsigned char> raw;
        if (!readElfBytes(reader, sectionOffset + index * 64, 64, raw)) {
            return false;
        }
        section.name = elf32(raw.data());
        section.type = elf32(raw.data() + 4);
        section.offset = elf64(raw.data() + 24);
        section.size = elf64(raw.data() + 32);
        section.link = elf32(raw.data() + 40);
        section.entrySize = elf64(raw.data() + 56);
        return true;
    };
    Section first;
    if (!readSection(0, first)) {
        return false;
    }
    if (sectionCount == 0) {
        sectionCount = first.size;
    }
    if (sectionNameIndex == 0xffff /* SHN_XINDEX */) {
        sectionNameIndex = first.link;
    }
    if (sectionCount == 0 || sectionCount > 4096 ||
        sectionNameIndex >= sectionCount ||
        !elfRangeOk(reader, sectionOffset, sectionCount * 64)) {
        return false;
    }
    std::vector<Section> sections(static_cast<size_t>(sectionCount));
    for (std::uint64_t i = 0; i < sectionCount; ++i) {
        if (!readSection(i, sections[static_cast<size_t>(i)])) {
            return false;
        }
    }
    std::vector<unsigned char> sectionNames;
    const Section& nameSection = sections[static_cast<size_t>(sectionNameIndex)];
    if (nameSection.type != 3 /* SHT_STRTAB */ ||
        !readElfBytes(reader, nameSection.offset, nameSection.size,
                      sectionNames)) {
        return false;
    }
    bool markerProof = false;
    bool legacyFileSymbol = false;
    bool legacyMainDefined = false;
    for (const Section& section : sections) {
        const std::string name = elfString(sectionNames, section.name);
        if (name == ".claw.artifact" ||
            name.starts_with(".claw.artifact.")) {
            std::vector<unsigned char> content;
            if (section.size >= kArtifactMarkerMagic.size() &&
                section.size <= 4096 &&
                readElfBytes(reader, section.offset,
                             kArtifactMarkerMagic.size(), content) &&
                std::string_view(reinterpret_cast<const char*>(content.data()),
                                 content.size()) == kArtifactMarkerMagic) {
                markerProof = true;
            }
        }
        if (section.type == 2 /* SHT_SYMTAB */ &&
            section.entrySize == 24 && section.link < sectionCount) {
            const Section& strings = sections[section.link];
            std::vector<unsigned char> stringTable;
            if (strings.type != 3 ||
                !readElfBytes(reader, strings.offset, strings.size,
                              stringTable)) {
                continue;
            }
            const std::uint64_t count = section.size / 24;
            if (count > (1ull << 20) ||
                !elfRangeOk(reader, section.offset, section.size)) {
                continue;
            }
            for (std::uint64_t i = 0; i < count; ++i) {
                std::vector<unsigned char> symbol;
                if (!readElfBytes(reader, section.offset + i * 24, 24,
                                  symbol)) {
                    break;
                }
                const std::string symbolName =
                    elfString(stringTable, elf32(symbol.data()));
                const unsigned symbolType = symbol[4] & 0xf;
                const unsigned symbolSection = elf16(symbol.data() + 6);
                if (symbolType == 4 /* STT_FILE */ &&
                    (symbolName == "claw" ||
                     symbolName == "claw.runtime.ir")) {
                    legacyFileSymbol = true;
                }
                if (symbolName == "main" && symbolSection != 0) {
                    legacyMainDefined = true;
                }
            }
        }
    }
    return markerProof || (legacyFileSymbol && legacyMainDefined);
}

bool looksLikePriorArtifactPath(const std::filesystem::path& path,
                                bool relocatableObject) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return false;
    }
    const std::streamoff end = in.tellg();
    if (end < 0) {
        return false;
    }
    ElfReader reader;
    reader.size = static_cast<std::uint64_t>(end);
    reader.readAt = [&in](std::uint64_t offset, unsigned char* buffer,
                          size_t count) {
        in.clear();
        in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        return static_cast<bool>(in.read(
            reinterpret_cast<char*>(buffer),
            static_cast<std::streamsize>(count)));
    };
    return looksLikePriorArtifact(reader, relocatableObject);
}


#if defined(__unix__) || defined(__APPLE__)
bool looksLikePriorArtifactFd(int fd, std::uint64_t size,
                              bool relocatableObject) {
    ElfReader reader;
    reader.size = size;
    reader.readAt = [fd](std::uint64_t offset, unsigned char* buffer,
                         size_t count) {
        size_t done = 0;
        while (done < count) {
            const ssize_t got = ::pread(fd, buffer + done, count - done,
                                        static_cast<off_t>(offset + done));
            if (got < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return false;
            }
            if (got == 0) {
                return false;
            }
            done += static_cast<size_t>(got);
        }
        return true;
    };
    return looksLikePriorArtifact(reader, relocatableObject);
}
#else
bool looksLikePriorArtifactFd(int, std::uint64_t, bool) { return false; }
#endif

[[noreturn]] void refuseDestination(const std::string& message) {
    throw std::runtime_error(message);
}

void guardProtected(const Destination& destination,
                    const std::vector<ProtectedPath>& protectedPaths) {
    for (const auto& entry : protectedPaths) {
        if (entry.path.empty()) {
            continue;
        }
        if (sameFilePath(destination.display, entry.path) ||
            sameFilePath(destination.publish, entry.path)) {
            refuseDestination(
                destination.role + " path '" +
                destination.display.string() +
                "' is the same file as " + entry.label + " '" +
                entry.path.string() +
                "'; refusing to overwrite it with a build artifact. "
                "Choose a different output path.");
        }
    }
}

// Preflight guard, before anything is written. The publish
// step re-validates the old file inside the pinned directory
// (see publishStagingAt), so a destination swapped after this
// check is judged again at the moment of replacement.
void guardDestination(const Destination& destination,
                      const std::vector<ProtectedPath>& protectedPaths) {
    guardProtected(destination, protectedPaths);
    std::error_code error;
    const auto status =
        std::filesystem::symlink_status(destination.publish, error);
    if (error || status.type() == std::filesystem::file_type::not_found) {
        return;
    }
    if (status.type() == std::filesystem::file_type::symlink) {
        // Only an implicit destination (or a dangling explicit
        // target that is itself a symlink chain the resolver
        // could not settle) reaches here as a symlink: explicit
        // output symlinks were resolved to their target.
        refuseDestination(
            destination.role + " path '" + destination.display.string() +
            "' is a symlink; refusing to replace it with a build "
            "artifact. Remove the symlink or choose a different "
            "output path.");
    }
    if (status.type() != std::filesystem::file_type::regular) {
        refuseDestination(
            destination.role + " path '" + destination.display.string() +
            "' exists and is not a regular file; refusing to "
            "overwrite it. Choose a different output path.");
    }
    if (destination.implicit &&
        !looksLikePriorArtifactPath(destination.publish,
                                    destination.relocatableObject)) {
        refuseDestination(
            "refusing to overwrite '" + destination.display.string() +
            "': the " + destination.role +
            " path is implicit (you did not name it) and the existing "
            "file is not a prior Claw build artifact. Move or remove "
            "that file, or choose a different output path.");
    }
}

// Resolve the executable destination. An explicitly named
// output is the user's instruction (Setya, 26 Dec 2026): a
// regular file there is replaced whatever it contains, and a
// symlink there is followed to its regular-file target, which
// is replaced with the link preserved -- the same contract
// as naming the target directly. A dangling explicit symlink
// creates its target. Never a source/input/manifest, through
// any spelling: symlink, hardlink, or symlinked directory all
// resolve through sameFilePath/equivalent and the publish-time
// inode check. An implicit (default) output symlink is
// refused: the user never named it.
Destination resolveOutputDestination(
    const std::filesystem::path& absoluteOutput, bool explicitOutput,
    const std::vector<ProtectedPath>& protectedPaths) {
    Destination destination;
    destination.display = absoluteOutput;
    destination.publish = absoluteOutput;
    destination.role = "output";
    destination.implicit = !explicitOutput;
    destination.relocatableObject = false;
    std::error_code error;
    const auto status = std::filesystem::symlink_status(absoluteOutput, error);
    if (!error && status.type() == std::filesystem::file_type::symlink) {
        if (!explicitOutput) {
            refuseDestination(
                "output path '" + absoluteOutput.string() +
                "' is a symlink; refusing to replace it with a build "
                "artifact. Remove the symlink or choose a different "
                "output path.");
        }
        const auto target = std::filesystem::canonical(absoluteOutput, error);
        if (!error) {
            if (!std::filesystem::is_regular_file(target, error)) {
                refuseDestination(
                    "output path '" + absoluteOutput.string() +
                    "' is a symlink to '" + target.string() +
                    "', which is not a regular file; refusing to "
                    "overwrite it. Choose a different output path.");
            }
            destination.publish = target;
        } else {
            // Dangling symlink: the target it names is created.
            error.clear();
            const auto linkTarget =
                std::filesystem::read_symlink(absoluteOutput, error);
            if (error) {
                refuseDestination(
                    "output path '" + absoluteOutput.string() +
                    "' is a symlink that cannot be resolved (" +
                    error.message() +
                    "); refusing to replace it. Choose a different "
                    "output path.");
            }
            destination.publish =
                linkTarget.is_absolute()
                    ? linkTarget.lexically_normal()
                    : (absoluteOutput.parent_path() / linkTarget)
                          .lexically_normal();
            if (lexistsPath(destination.publish) &&
                !std::filesystem::is_regular_file(destination.publish,
                                                  error)) {
                refuseDestination(
                    "output path '" + absoluteOutput.string() +
                    "' is a symlink to '" +
                    destination.publish.string() +
                    "', which is not a regular file; refusing to "
                    "overwrite it. Choose a different output path.");
            }
        }
    }
    guardDestination(destination, protectedPaths);
    return destination;
}

// ---------------------------------------------------------------------------
// Implicit auxiliary paths of a structured build: the folders
// and build-info files written beside the executable and under
// target/build/. The user never named them, so an existing
// symlink, non-folder, or user file there is refused before
// anything is written, exactly like the .cat.o. A prior
// build-info file is recognized by its exact shape.
// ---------------------------------------------------------------------------

bool looksLikePriorBuildInfoContent(const std::string& content,
                                    const std::string& name) {
    if (content.size() > (1u << 20)) {
        return false;
    }
    if (name == "build.json") {
        return content.starts_with("{\"name\":\"") &&
               (content.find(",\"profile\":\"debug\"") != std::string::npos ||
                content.find(",\"profile\":\"release\"") !=
                    std::string::npos) &&
               content.find(",\"entry\":\"") != std::string::npos;
    }
    if (name == "compiler-version") {
        // Exactly the version line writeStructuredAuxiliary emits.
        size_t i = 0;
        int parts = 0;
        while (i < content.size() && content[i] != '\n') {
            if (content[i] == '.') {
                ++parts;
            } else if (content[i] < '0' || content[i] > '9') {
                return false;
            }
            ++i;
        }
        return parts == 2 && i > 0 &&
               (i == content.size() ||
                (i + 1 == content.size() && content[i] == '\n'));
    }
    if (name == "dependency-info") {
        size_t start = 0;
        while (start < content.size()) {
            const size_t newline = content.find('\n', start);
            const std::string line = content.substr(
                start, newline == std::string::npos
                           ? std::string::npos
                           : newline - start);
            if (!line.empty()) {
                const size_t space = line.find(' ');
                if (space == std::string::npos || space == 0 ||
                    space + 1 >= line.size() ||
                    line.find(' ', space + 1) != std::string::npos ||
                    line.find('\t') != std::string::npos) {
                    return false;
                }
            }
            if (newline == std::string::npos) {
                break;
            }
            start = newline + 1;
        }
        return true;
    }
    return false;
}

bool looksLikePriorBuildInfo(const std::filesystem::path& path,
                             const std::string& name) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    const std::string content((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
    return looksLikePriorBuildInfoContent(content, name);
}

void guardAuxiliaryDirectory(const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error || status.type() == std::filesystem::file_type::not_found) {
        return;
    }
    if (status.type() != std::filesystem::file_type::directory) {
        refuseDestination(
            "refusing to write build artifacts through '" +
            path.string() +
            "': it exists and is not a real folder (a symlink or "
            "regular file there is never followed or replaced by an "
            "implicit build path). Move or remove it, or choose a "
            "different output path.");
    }
}

void guardAuxiliaryFile(const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error || status.type() == std::filesystem::file_type::not_found) {
        return;
    }
    if (status.type() != std::filesystem::file_type::regular ||
        !looksLikePriorBuildInfo(path, path.filename().string())) {
        refuseDestination(
            "refusing to overwrite '" + path.string() +
            "': it is an implicit build-info path (you did not name "
            "it) and the existing file is not a prior Claw build-info "
            "file. Move or remove that file, or choose a different "
            "output path.");
    }
}

std::vector<std::filesystem::path> auxiliaryDirectories(
    const claw::workspace::LoadedProject& project,
    const std::filesystem::path& outputParent, bool release) {
    std::vector<std::filesystem::path> dirs = {
        outputParent / "deps",
        outputParent / "examples",
        outputParent / "build-info",
    };
    if (!release) {
        dirs.push_back(outputParent / "symbols");
    }
    for (const char* sub :
         {"target", "target/build", "target/build/cache",
          "target/build/cache/source", "target/build/cache/dependency",
          "target/build/cache/metadata", "target/build/intermediate",
          "target/build/intermediate/ast",
          "target/build/intermediate/hir",
          "target/build/intermediate/mir",
          "target/build/intermediate/lir", "target/build/objects",
          "target/build/diagnostics", "target/build/fingerprints",
          "target/build/incremental"}) {
        dirs.push_back(project.packageRoot / sub);
    }
    return dirs;
}

void guardStructuredAuxiliary(
    const claw::workspace::LoadedProject& project,
    const std::filesystem::path& outputParent, bool release) {
    if (!project.structuredPackage) {
        return;
    }
    for (const auto& dir :
         auxiliaryDirectories(project, outputParent, release)) {
        guardAuxiliaryDirectory(dir);
    }
    const auto infoDir = outputParent / "build-info";
    for (const char* name :
         {"build.json", "compiler-version", "dependency-info"}) {
        guardAuxiliaryFile(infoDir / name);
    }
}

// The default output's parent components below the package
// root (build/, target/, target/debug|release/) are implicit:
// a symlink planted there would redirect the whole build
// outside the project, so it is refused. The package root
// itself may be a symlink the user named as input.
void guardImplicitOutputParent(
    const claw::workspace::LoadedProject& project, bool explicitOutput,
    bool release) {
    if (explicitOutput) {
        return;
    }
    if (project.structuredPackage) {
        guardAuxiliaryDirectory(project.packageRoot / "target");
        guardAuxiliaryDirectory(project.packageRoot / "target" /
                                (release ? "release" : "debug"));
    } else {
        guardAuxiliaryDirectory(project.packageRoot / "build");
    }
}


} // namespace claw::driver::artifact_detail
