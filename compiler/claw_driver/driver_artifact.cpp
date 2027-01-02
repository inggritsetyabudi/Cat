#include "claw_driver/driver_artifact.h"

#include "claw_driver/driver_fingerprint.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#if defined(__unix__) || defined(__APPLE__)
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace claw::driver::artifact_detail {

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
// Ratified design rule (26 Dec 2026): an explicitly named output may
// replace the regular file the user pointed at, never a
// source/input; an implicit destination (the .cat.o always,
// the executable when its path is the default, build-info and
// friends) must never silently clobber a user file. A forged
// ELF header is not proof: batch integrasi 30's audit planted a
// 64-byte ET_REL header plus sentinel text at the .cat.o path
// and the old header-only check overwrote it. Proof is now
// one of:
//   * the `.claw.artifact` marker section every object Claw
//     emits carries (exact magic; see addArtifactMarker in
//     native_object.cpp), carried into the linked executable;
//   * for pre-marker artifacts, a bounds-checked ELF parse
//     with the structure genuine older Claw artifacts have:
//     in a `.symtab` section, a local FILE symbol named
//     `claw` (the program module) or `claw.runtime.ir`, a
//     global FUNC `main` with a nonzero size inside an
//     allocatable executable `.text` PROGBITS section (its
//     value inside that section), and runtime evidence a
//     foreign ELF does not carry by accident: a
//     `claw.runtime.*` symbol (the object always names
//     the stack-guard install, defined or undefined; a
//     debug executable defines the runtime), or, for a
//     release executable whose runtime internalized away,
//     an LLD `.comment`, an entry point that is the
//     defined `_start`, a PT_INTERP segment, and an
//     executable PT_LOAD covering the entry. A minimal
//     forged symtab naming those symbols without that
//     structure (the integration batch 32 audit shape), and a
//     foreign C artifact with its FILE symbol patched to
//     `claw` (integration batch 33 probe), prove nothing.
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

// Windows form of the same proof: a bounds-checked PE image
// (or COFF relocatable object) for x86_64 carrying the exact
// .claw.artifact marker magic inside a section's raw data.
// A forged MZ header or the magic in loose bytes proves
// nothing; section raw ranges must lie inside the file.
bool looksLikePriorCoffArtifact(const ElfReader& reader,
                                bool relocatableObject) {
    std::vector<unsigned char> header;
    if (!readElfBytes(reader, 0, 64, header)) {
        return false;
    }
    std::uint64_t sectionTable = 0;
    unsigned sectionCount = 0;
    if (relocatableObject) {
        if (elf16(header.data()) != 0x8664 /* IMAGE_FILE_MACHINE_AMD64 */) {
            return false;
        }
        sectionCount = elf16(header.data() + 2);
        sectionTable = 20; // COFF header, no optional header
        if (elf16(header.data() + 16) != 0) return false;
    } else {
        if (header[0] != 'M' || header[1] != 'Z') return false;
        const std::uint32_t peOffset = elf32(header.data() + 0x3c);
        std::vector<unsigned char> pe;
        if (!readElfBytes(reader, peOffset, 24, pe)) return false;
        if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) {
            return false;
        }
        if (elf16(pe.data() + 4) != 0x8664) return false;
        sectionCount = elf16(pe.data() + 6);
        const unsigned optionalSize = elf16(pe.data() + 20);
        sectionTable = static_cast<std::uint64_t>(peOffset) + 24 + optionalSize;
    }
    if (sectionCount == 0 || sectionCount > 96) return false;
    for (unsigned i = 0; i < sectionCount; ++i) {
        std::vector<unsigned char> section;
        if (!readElfBytes(reader, sectionTable + i * 40ull, 40, section)) {
            return false;
        }
        const std::uint32_t rawSize = elf32(section.data() + 16);
        const std::uint32_t rawOffset = elf32(section.data() + 20);
        if (rawSize == 0) continue;
        if (!elfRangeOk(reader, rawOffset, rawSize)) return false;
        std::vector<unsigned char> raw;
        if (!readElfBytes(reader, rawOffset, rawSize, raw)) return false;
        const std::string_view bytes(
            reinterpret_cast<const char*>(raw.data()), raw.size());
        if (bytes.find(kArtifactMarkerMagic) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

bool looksLikePriorArtifact(const ElfReader& reader,
                            bool relocatableObject) {
    if (looksLikePriorCoffArtifact(reader, relocatableObject)) {
        return true;
    }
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
    if (machine != 62 /* EM_X86_64 */ ||
        elf32(header.data() + 20) != 1 /* EV_CURRENT */ ||
        elf32(header.data() + 48) != 0 /* e_flags: none on x86_64 */ ||
        elf16(header.data() + 52) != 64 /* e_ehsize */) {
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
        std::uint64_t flags = 0;
        std::uint64_t addr = 0;
        std::uint64_t offset = 0;
        std::uint64_t size = 0;
        std::uint32_t link = 0;
        std::uint32_t info = 0;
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
        section.flags = elf64(raw.data() + 8);
        section.addr = elf64(raw.data() + 16);
        section.offset = elf64(raw.data() + 24);
        section.size = elf64(raw.data() + 32);
        section.link = elf32(raw.data() + 40);
        section.info = elf32(raw.data() + 44);
        section.entrySize = elf64(raw.data() + 56);
        return true;
    };
    Section first;
    if (!readSection(0, first) || first.type != 0 /* SHT_NULL */) {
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
    bool legacyRuntimeSymbol = false;
    bool legacyLldComment = false;
    std::uint64_t legacyStartValue = 0;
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
        if (name == ".comment" && section.type == 1 &&
            section.size <= 4096 &&
            elfRangeOk(reader, section.offset, section.size)) {
            std::vector<unsigned char> content;
            if (readElfBytes(reader, section.offset, section.size,
                             content)) {
                const std::string_view text(
                    reinterpret_cast<const char*>(content.data()),
                    content.size());
                legacyLldComment =
                    text.find("Linker: LLD ") !=
                    std::string_view::npos;
            }
        }
        if (name == ".symtab" &&
            section.type == 2 /* SHT_SYMTAB */ &&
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
            if (section.size % 24 != 0 || section.info > count) {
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
                const unsigned symbolBind = symbol[4] >> 4;
                const unsigned symbolType = symbol[4] & 0xf;
                const unsigned symbolSection = elf16(symbol.data() + 6);
                const std::uint64_t symbolValue = elf64(symbol.data() + 8);
                const std::uint64_t symbolSize = elf64(symbol.data() + 16);
                if (symbolType == 4 /* STT_FILE */ &&
                    symbolBind == 0 /* STB_LOCAL */ &&
                    i < section.info &&
                    symbolSection == 0xfff1 /* SHN_ABS */ &&
                    symbolValue == 0 && symbolSize == 0 &&
                    (symbolName == "claw" ||
                     symbolName == "claw.runtime.ir")) {
                    legacyFileSymbol = true;
                }
                if (symbolType != 4 /* STT_FILE */ &&
                    symbolName.starts_with("claw.runtime.")) {
                    legacyRuntimeSymbol = true;
                }
                if (symbolName == "_start" &&
                    symbolType == 2 /* STT_FUNC */ &&
                    symbolBind == 1 /* STB_GLOBAL */ &&
                    i >= section.info && symbolSize != 0 &&
                    symbolSection != 0 &&
                    symbolSection < sectionCount) {
                    legacyStartValue = symbolValue;
                }
                if (symbolName == "main" &&
                    symbolType == 2 /* STT_FUNC */ &&
                    (symbolBind == 1 /* STB_GLOBAL */ ||
                     symbolBind == 2 /* STB_WEAK */) &&
                    i >= section.info &&
                    (symbol[5] & 0x3) == 0 /* STV_DEFAULT */ &&
                    symbolSize != 0 &&
                    symbolSection != 0 &&
                    symbolSection < sectionCount) {
                    const Section& home =
                        sections[symbolSection];
                    const std::string homeName =
                        elfString(sectionNames, home.name);
                    // `main` must live in allocatable
                    // executable `.text` code, at the value
                    // the section layout says: a section
                    // offset in a relocatable object, a
                    // virtual address in a linked executable.
                    const bool homeIsCode =
                        (homeName == ".text" ||
                         homeName.starts_with(".text.")) &&
                        home.type == 1 /* SHT_PROGBITS */ &&
                        (home.flags & 0x2 /* SHF_ALLOC */) != 0 &&
                        (home.flags & 0x4 /* SHF_EXECINSTR */) != 0 &&
                        elfRangeOk(reader, home.offset, home.size);
                    const std::uint64_t base =
                        relocatableObject ? 0 : home.addr;
                    if (homeIsCode && symbolValue >= base &&
                        symbolValue - base <= home.size &&
                        symbolSize <=
                            home.size - (symbolValue - base)) {
                        legacyMainDefined = true;
                    }
                }
            }
        }
    }
    if (markerProof) {
        return true;
    }
    if (!legacyFileSymbol || !legacyMainDefined) {
        return false;
    }
    if (relocatableObject) {
        // The object always names a runtime symbol (the
        // stack-guard install, undefined in debug and
        // defined in the whole-program release object).
        return legacyRuntimeSymbol;
    }
    // A linked executable Claw produced has an entry
    // point and a program header table; a symtab-only
    // forgery has neither.
    const std::uint64_t entry = elf64(header.data() + 24);
    const std::uint64_t programOffset = elf64(header.data() + 32);
    const unsigned programEntrySize = elf16(header.data() + 54);
    const unsigned programCount = elf16(header.data() + 56);
    if (entry == 0 || programOffset == 0 ||
        programEntrySize != 56 || programCount == 0 ||
        programCount == 0xffff /* PN_XNUM: not a Claw link */ ||
        !elfRangeOk(reader, programOffset,
                    static_cast<std::uint64_t>(programCount) * 56)) {
        return false;
    }
    if (legacyRuntimeSymbol) {
        return true;
    }
    // Release whole-program internalization removes every
    // runtime symbol, so the remaining genuine structure
    // must all be present together: LLD linked it, the
    // entry is the defined `_start`, an interpreter
    // segment exists, and an executable load segment
    // covers the entry inside the file.
    if (!legacyLldComment || legacyStartValue != entry) {
        return false;
    }
    bool interpSegment = false;
    bool execLoadCoversEntry = false;
    for (unsigned i = 0; i < programCount; ++i) {
        std::vector<unsigned char> program;
        if (!readElfBytes(reader, programOffset + i * 56, 56,
                          program)) {
            return false;
        }
        const unsigned programType = elf32(program.data());
        const unsigned programFlags = elf32(program.data() + 4);
        const std::uint64_t offset = elf64(program.data() + 8);
        const std::uint64_t vaddr = elf64(program.data() + 16);
        const std::uint64_t filesz = elf64(program.data() + 32);
        if (programType == 3 /* PT_INTERP */ && filesz != 0 &&
            elfRangeOk(reader, offset, filesz)) {
            interpSegment = true;
        }
        if (programType == 1 /* PT_LOAD */ &&
            (programFlags & 0x1 /* PF_X */) != 0 &&
            entry >= vaddr && entry - vaddr < filesz &&
            elfRangeOk(reader, offset, filesz)) {
            execLoadCoversEntry = true;
        }
    }
    return interpSegment && execLoadCoversEntry;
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
void guardDestination(Destination& destination,
                      const std::vector<ProtectedPath>& protectedPaths) {
    guardProtected(destination, protectedPaths);
    std::error_code error;
    const auto status =
        std::filesystem::symlink_status(destination.publish, error);
    if (error || status.type() == std::filesystem::file_type::not_found) {
        destination.expectedPresent = false;
        destination.expectedDevice = 0;
        destination.expectedInode = 0;
        return;
    }
#if defined(__unix__) || defined(__APPLE__)
    {
        struct stat st {};
        if (::lstat(destination.publish.c_str(), &st) == 0) {
            destination.expectedPresent = true;
            destination.expectedDevice =
                static_cast<unsigned long long>(st.st_dev);
            destination.expectedInode =
                static_cast<unsigned long long>(st.st_ino);
        }
    }
#endif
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
// output is the user's instruction (ratified design decision, 26 Dec 2026): a
// regular file there is replaced whatever it contains, and a
// symlink there is followed to its regular-file target, which
// is replaced with the link preserved -- the same contract
// as naming the target directly. A dangling explicit symlink
// creates its target, through a whole chain of symlinks
// (out -> mid -> created): the final absent target is the
// publish path, created by the same pinned-directory
// NOREPLACE publish as any new destination, so a swap after
// this walk is re-judged at replacement time and never
// written through. A loop, or a chain ending at a folder,
// FIFO, device, or other non-regular file, is refused whole
// with every link intact. Never a source/input/manifest,
// through any spelling: symlink, hardlink, or symlinked
// directory all resolve through sameFilePath/equivalent and
// the publish-time inode check. An implicit (default) output
// symlink is refused: the user never named it.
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
        // Walk the chain hop by hop. weakly_canonical resolves
        // the existing components of each hop (a symlinked
        // parent folder counts as the kernel would resolve
        // it) while leaving the absent tail lexical, which is
        // exactly the dangling target to create.
        std::filesystem::path current = absoluteOutput;
        std::vector<std::filesystem::path> visited;
        for (int hop = 0;; ++hop) {
            const auto hopStatus =
                std::filesystem::symlink_status(current, error);
            if (error ||
                hopStatus.type() == std::filesystem::file_type::not_found) {
                // Final dangling target: created at publish.
                destination.publish = current;
                break;
            }
            if (hopStatus.type() != std::filesystem::file_type::symlink) {
                if (hopStatus.type() !=
                    std::filesystem::file_type::regular) {
                    refuseDestination(
                        "output path '" + absoluteOutput.string() +
                        "' is a symlink to '" + current.string() +
                        "', which is not a regular file; refusing to "
                        "overwrite it. Choose a different output path.");
                }
                destination.publish = current;
                break;
            }
            if (std::find(visited.begin(), visited.end(), current) !=
                visited.end()) {
                refuseDestination(
                    "output path '" + absoluteOutput.string() +
                    "' is a symlink loop (following it never reaches "
                    "a file); refusing to replace it. Remove the "
                    "loop or choose a different output path.");
            }
            if (hop >= 40) {
                refuseDestination(
                    "output path '" + absoluteOutput.string() +
                    "' is a symlink chain longer than 40 hops; "
                    "refusing to follow it further. Shorten the "
                    "chain or choose a different output path.");
            }
            visited.push_back(current);
            error.clear();
            const auto linkTarget =
                std::filesystem::read_symlink(current, error);
            if (error) {
                refuseDestination(
                    "output path '" + absoluteOutput.string() +
                    "' is a symlink that cannot be resolved (" +
                    error.message() +
                    "); refusing to replace it. Choose a different "
                    "output path.");
            }
            const std::filesystem::path next =
                linkTarget.is_absolute()
                    ? linkTarget
                    : current.parent_path() / linkTarget;
            error.clear();
            current = std::filesystem::weakly_canonical(next, error);
            if (error) {
                current = next.lexically_normal();
                error.clear();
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

// Prior build-info proof (batch integrasi 31 audit): a merely
// similar shape is not proof. A user file reading
// "hello world" at dependency-info, "1.2.3" at
// compiler-version, or {"name":"mine","profile":"debug",
// "entry":"x"} at build.json used to be silently replaced.
// Proof is now the exact byte format writeStructuredAuxiliary
// emits, marker included going forward:
//   build.json:       {"name":"<escaped>","profile":
//                     "debug"|"release","entry":"main.cat",
//                     "generator":"claw-artifact-v1"}\n
//   compiler-version: <x.y.z>\nclaw-artifact-v1\n
//   dependency-info:  # claw-artifact-v1\n then sorted
//                     "<identifier> <version>\n" lines
// Pre-marker files are accepted only in their exact legacy
// form -- build.json as above without the generator field
// (entry is always "main.cat" -- config rejects any other),
// compiler-version one exact x.y.z line, dependency-info
// empty or sorted identifier lines whose version token
// carries a digit or `*` -- and only as the complete set a
// structured build writes together: one lone legacy-shaped
// file (a user file that happens to read exactly
// "0.3.0\n", say) proves nothing and is refused, while the
// genuine pre-marker trio, or a trio an interrupted upgrade
// left part-marked, rebuilds. A marked file stands on its
// own marker. Anything else is a user file and is refused
// byte-identical. Like the ELF guard this is an
// accidental-clobber guard, not a signature: files
// deliberately forged into the exact marked format, or a
// whole forged legacy trio, are out of scope, the same
// documented boundary as a forged legacy symtab.
#ifndef CLAW_VERSION
#define CLAW_VERSION "unknown"
#endif

namespace {

bool isIdentifierText(std::string_view text) {
    if (text.empty()) {
        return false;
    }
    const auto start = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               c == '_';
    };
    if (!start(text.front())) {
        return false;
    }
    for (const char c : text.substr(1)) {
        if (!start(c) && (c < '0' || c > '9')) {
            return false;
        }
    }
    return true;
}

bool isVersionText(std::string_view text) {
    // Exactly x.y.z, decimal parts without leading zeros
    // (the CMake project version shape).
    size_t parts = 0;
    size_t begin = 0;
    while (begin <= text.size()) {
        const size_t dot = text.find('.', begin);
        const std::string_view part = text.substr(
            begin, dot == std::string_view::npos ? std::string_view::npos
                                                 : dot - begin);
        if (part.empty() ||
            (part.size() > 1 && part.front() == '0')) {
            return false;
        }
        for (const char c : part) {
            if (c < '0' || c > '9') {
                return false;
            }
        }
        ++parts;
        if (dot == std::string_view::npos) {
            break;
        }
        begin = dot + 1;
    }
    return parts == 3;
}

bool looksLikePriorBuildJson(const std::string& content) {
    constexpr std::string_view prefix = "{\"name\":\"";
    if (!content.starts_with(prefix)) {
        return false;
    }
    // The name exactly as jsonEscape writes it: `"` and `\`
    // backslash-escaped, control bytes already folded to
    // spaces, everything else raw. Non-empty once decoded.
    size_t i = prefix.size();
    size_t decoded = 0;
    for (;;) {
        if (i >= content.size()) {
            return false;
        }
        const char c = content[i];
        if (c == '"') {
            ++i;
            break;
        }
        if (c == '\\') {
            if (i + 1 >= content.size() ||
                (content[i + 1] != '"' && content[i + 1] != '\\')) {
                return false;
            }
            i += 2;
        } else if (static_cast<unsigned char>(c) < 0x20) {
            return false;
        } else {
            ++i;
        }
        ++decoded;
    }
    if (decoded == 0) {
        return false;
    }
    const std::string_view rest =
        std::string_view(content).substr(i);
    for (const std::string_view profile : {"debug", "release"}) {
        const std::string middle = ",\"profile\":\"" +
                                   std::string(profile) +
                                   "\",\"entry\":\"main.cat\"";
        if (!rest.starts_with(middle)) {
            continue;
        }
        const std::string_view tail = rest.substr(middle.size());
        return tail == "}\n" ||
               tail == ",\"generator\":\"claw-artifact-v1\"}\n";
    }
    return false;
}

bool looksLikePriorDependencyInfo(const std::string& content) {
    constexpr std::string_view marker = "# claw-artifact-v1\n";
    const bool marked = content.starts_with(marker);
    std::string_view body = content;
    if (marked) {
        body = body.substr(marker.size());
    } else if (body.empty()) {
        return true; // legacy: no dependencies
    }
    std::string_view previousName;
    while (!body.empty()) {
        const size_t newline = body.find('\n');
        if (newline == std::string_view::npos) {
            return false; // every emitted line ends in \n
        }
        const std::string_view line = body.substr(0, newline);
        body = body.substr(newline + 1);
        const size_t space = line.find(' ');
        if (space == std::string_view::npos) {
            return false;
        }
        const std::string_view depName = line.substr(0, space);
        const std::string_view version = line.substr(space + 1);
        if (!isIdentifierText(depName) || version.empty() ||
            version.front() == ' ' || version.back() == ' ' ||
            version.find('\t') != std::string_view::npos ||
            version.find('\r') != std::string_view::npos ||
            (!previousName.empty() && depName <= previousName)) {
            return false;
        }
        previousName = depName;
        if (!marked) {
            // Legacy lines carry no marker, so the version
            // must itself look like a version requirement
            // token, not a word: no spaces, and a digit or
            // `*` present ("hello world" proves nothing).
            bool versionLike = false;
            for (const char c : version) {
                if ((c >= '0' && c <= '9') || c == '*') {
                    versionLike = true;
                } else if (!((c >= 'a' && c <= 'z') ||
                             (c >= 'A' && c <= 'Z') || c == '.' ||
                             c == '-' || c == '_' || c == '+' ||
                             c == '~' || c == '^' || c == '<' ||
                             c == '>' || c == '=' || c == '!' ||
                             c == '|' || c == ',')) {
                    return false;
                }
            }
            if (!versionLike) {
                return false;
            }
        }
    }
    return true;
}

} // namespace

bool looksLikePriorBuildInfoContent(const std::string& content,
                                    const std::string& name) {
    if (content.size() > (1u << 20)) {
        return false;
    }
    if (name == "build.json") {
        return looksLikePriorBuildJson(content);
    }
    if (name == "compiler-version") {
        constexpr std::string_view marker = "\nclaw-artifact-v1\n";
        if (content.ends_with(marker)) {
            return isVersionText(std::string_view(content).substr(
                0, content.size() - marker.size()));
        }
        // Legacy: one exact x.y.z line. On its own that is
        // not proof (see the set rule below); the trio is.
        return content.ends_with("\n") &&
               isVersionText(std::string_view(content).substr(
                   0, content.size() - 1));
    }
    if (name == "dependency-info") {
        return looksLikePriorDependencyInfo(content);
    }
    return false;
}

namespace {

bool isMarkedBuildInfoContent(const std::string& content,
                              const std::string& name) {
    if (name == "build.json") {
        return content.ends_with(
            ",\"generator\":\"claw-artifact-v1\"}\n");
    }
    if (name == "compiler-version") {
        return content.ends_with("\nclaw-artifact-v1\n");
    }
    if (name == "dependency-info") {
        return content.starts_with("# claw-artifact-v1\n");
    }
    return false;
}

std::optional<std::string> readRegularFileContent(
    const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error ||
        status.type() != std::filesystem::file_type::regular) {
        return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string content((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
    if (content.size() > (1u << 20)) {
        return std::nullopt;
    }
    return content;
}

} // namespace

// Set-level proof for one build-info file whose content the
// caller already read (preflight by path, publish by fd):
// exact form, and either its own marker or the complete
// exact-form trio beside it.
bool looksLikePriorBuildInfoSet(const std::filesystem::path& infoDir,
                                const std::string& name,
                                const std::string& content) {
    if (!looksLikePriorBuildInfoContent(content, name)) {
        return false;
    }
    if (isMarkedBuildInfoContent(content, name)) {
        return true;
    }
    for (const char* sibling :
         {"build.json", "compiler-version", "dependency-info"}) {
        if (name == sibling) {
            continue;
        }
        const auto siblingContent =
            readRegularFileContent(infoDir / sibling);
        if (!siblingContent.has_value() ||
            !looksLikePriorBuildInfoContent(*siblingContent,
                                            sibling)) {
            return false;
        }
    }
    return true;
}

bool looksLikePriorBuildInfo(const std::filesystem::path& path,
                             const std::string& name) {
    const auto content = readRegularFileContent(path);
    return content.has_value() &&
           looksLikePriorBuildInfoSet(path.parent_path(), name,
                                      *content);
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

// Only directories this build actually fills are listed
// (integrasi62: no display folders). build-info/ receives
// its three files beside the executable;
// target/build/fingerprints/ receives the fingerprint
// record. The former deps/examples/symbols and
// target/build/{cache,intermediate,objects,diagnostics,
// incremental} folders were created empty and are no
// longer created or guarded; pre-existing ones are left
// exactly as they are (`claw clean` scopes still remove
// them). A future stage may add a directory here only
// together with the files it writes into it.
std::vector<std::filesystem::path> auxiliaryDirectories(
    const claw::workspace::LoadedProject& project,
    const std::filesystem::path& outputParent, bool release) {
    (void)release;
    return {
        outputParent / "build-info",
        project.packageRoot / "target",
        project.packageRoot / "target" / "build",
        project.packageRoot / "target" / "build" / "fingerprints",
    };
}

namespace {

// The fingerprint record is an implicit path like
// build-info: a symlink, non-regular file, or a regular
// file that is not a prior fingerprint record (exact
// generator prefix; a truncated/corrupted record keeps it
// and is replaced after the rebuild it forces) is refused
// byte-identical, never followed or truncated.
void guardFingerprintFile(const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error || status.type() == std::filesystem::file_type::not_found) {
        return;
    }
    bool prior = false;
    if (status.type() == std::filesystem::file_type::regular) {
        std::ifstream in(path, std::ios::binary);
        std::string head(64, '\0');
        if (in) {
            in.read(head.data(),
                    static_cast<std::streamsize>(head.size()));
            head.resize(static_cast<size_t>(in.gcount()));
            prior = claw::driver::fingerprint_detail::
                looksLikePriorFingerprintRecord(head);
        }
    }
    if (!prior) {
        refuseDestination(
            "refusing to overwrite '" + path.string() +
            "': it is an implicit build fingerprint path (you "
            "did not name it) and the existing file is not a "
            "prior Claw fingerprint record. Move or remove "
            "that file, or choose a different output path.");
    }
}

BuildInfoIdentity identityOf(const std::filesystem::path& path,
                             const std::string& name) {
    BuildInfoIdentity identity;
    identity.name = name;
#if defined(__unix__) || defined(__APPLE__)
    struct stat st {};
    if (::lstat(path.c_str(), &st) == 0) {
        identity.present = true;
        identity.device =
            static_cast<unsigned long long>(st.st_dev);
        identity.inode =
            static_cast<unsigned long long>(st.st_ino);
    }
#endif
    return identity;
}

} // namespace

StructuredAuxiliaryGuard guardStructuredAuxiliary(
    const claw::workspace::LoadedProject& project,
    const std::filesystem::path& outputParent, bool release) {
    StructuredAuxiliaryGuard guard;
    if (!project.structuredPackage) {
        return guard;
    }
    for (const auto& dir :
         auxiliaryDirectories(project, outputParent, release)) {
        guardAuxiliaryDirectory(dir);
    }
    const auto infoDir = outputParent / "build-info";
    for (const char* name :
         {"build.json", "compiler-version", "dependency-info"}) {
        guardAuxiliaryFile(infoDir / name);
        guard.buildInfo.push_back(identityOf(infoDir / name, name));
    }
    const auto recordPath = claw::driver::fingerprint_detail::
        fingerprintRecordPath(project, release);
    guardFingerprintFile(recordPath);
    guard.fingerprint =
        identityOf(recordPath, recordPath.filename().string());
    return guard;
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
