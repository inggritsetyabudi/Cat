#include "backend/codegen/native_object.h"
#include "backend/linker/crt_discovery.h"
#include "backend/linker/elf_linker.h"
#include "native/src/runtime_object.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::string read(const std::filesystem::path& path) {
    if (!std::filesystem::is_regular_file(path)) return {};
    std::ifstream stream(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream), {});
}
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
void rejects(const std::string& ir, const std::filesystem::path& output,
             const std::string& diagnostic) {
    const auto previous = read(output);
    bool rejected = false;
    try {
        claw::codegen::emitNativeObject(ir, output, false);
    } catch (const std::exception& error) {
        rejected = true;
        require(std::string(error.what()).find(diagnostic) != std::string::npos,
                "wrong diagnostic: " + std::string(error.what()));
    }
    require(rejected, "invalid native module was accepted");
    require(read(output) == previous, "failed emission changed the prior object");
}

void put16(std::string& bytes, std::size_t offset, std::uint16_t value) {
    std::memcpy(&bytes[offset], &value, sizeof(value));
}
void put32(std::string& bytes, std::size_t offset, std::uint32_t value) {
    std::memcpy(&bytes[offset], &value, sizeof(value));
}
void put64(std::string& bytes, std::size_t offset, std::uint64_t value) {
    std::memcpy(&bytes[offset], &value, sizeof(value));
}
// Minimal AArch64 ELF relocatable: header, .text (ret), .shstrtab.
std::string aarch64Object() {
    std::string bytes(277, '\0');
    bytes[0] = '\177'; bytes[1] = 'E'; bytes[2] = 'L'; bytes[3] = 'F';
    bytes[4] = 2; bytes[5] = 1; bytes[6] = 1;
    put16(bytes, 16, 1);    // ET_REL
    put16(bytes, 18, 183);  // EM_AARCH64
    put32(bytes, 20, 1);
    put64(bytes, 40, 64);   // section header offset
    put16(bytes, 52, 64);   // ELF header size
    put16(bytes, 58, 64);   // section header size
    put16(bytes, 60, 3);    // section count
    put16(bytes, 62, 2);    // shstrtab index
    const std::size_t text = 64 + 64;
    put32(bytes, text, 1); put32(bytes, text + 4, 1);       // name, PROGBITS
    put64(bytes, text + 8, 6);                              // ALLOC|EXEC
    put64(bytes, text + 24, 256); put64(bytes, text + 32, 4);
    put64(bytes, text + 48, 4);                             // alignment
    const std::size_t shstr = 64 + 128;
    put32(bytes, shstr, 7); put32(bytes, shstr + 4, 3);     // name, STRTAB
    put64(bytes, shstr + 24, 260); put64(bytes, shstr + 32, 17);
    put64(bytes, shstr + 48, 1);
    std::memcpy(&bytes[256], "\xc0\x03\x5f\xd6", 4);      // ret
    std::memcpy(&bytes[260], "\0.text\0.shstrtab\0", 17);
    return bytes;
}
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc == 2, "usage: native-object-tests <artifact-directory>");
        const std::filesystem::path directory(argv[1]);
        std::filesystem::create_directories(directory);
        const auto output = directory / "verified.cat.o";
        const std::string target = "target triple = \"x86_64-unknown-linux-gnu\"\n";
        const std::string valid = target + "define i32 @main() { ret i32 7 }\n"
            "define i8 @byte_value() { ret i8 255 }\n";
        for (bool optimize : {false, true}) {
            const auto ir = claw::codegen::emitNativeObject(valid, output, optimize);
            const auto bytes = read(output);
            require(bytes.size() > 4 && bytes.substr(0, 4) == std::string("\177ELF", 4), "not an ELF object");
            require(ir.find("target datalayout") != std::string::npos, "missing target DataLayout");
            require(ir.find("ret i8 255") != std::string::npos, "Cat unsigned IR spelling changed");
            require(ir.find("target triple = \"x86_64-unknown-linux-gnu\"") != std::string::npos,
                    "wrong native target");
        }
        rejects("not LLVM IR", output, "Cannot parse Cat native LLVM IR");
        rejects("target triple = \"aarch64-unknown-linux-gnu\"\ndefine i32 @main() { ret i32 0 }\n",
                output, "target must match");
        rejects("define i32 @main() { ret i32 0 }\n", output, "target must match");
        rejects(target + "target datalayout = \"e-p:32:32\"\ndefine i32 @main() { ret i32 0 }\n",
                output, "DataLayout is incompatible");
        rejects(target + "define i32 @main(i1 %flag) {\nentry:\n br i1 %flag, label %a, label %b\n"
                "a:\n %value = add i32 1, 2\n br label %b\nb:\n ret i32 %value\n}\n",
                output, "verification failed");
        // Existing directory cannot be replaced by an object; staging must clean up.
        const auto blocked = directory / "blocked.cat.o";
        std::filesystem::create_directories(blocked);
        rejects(valid, blocked, "Cannot publish Cat native object");
        require(std::filesystem::is_directory(blocked), "failed publication replaced a directory");
        rejects(valid, directory / "absent-parent" / "module.o", "Cannot stage Cat native object");
        for (const auto& entry : std::filesystem::directory_iterator(directory)) {
            require(entry.path().filename().string().find(".tmp-") == std::string::npos,
                    "failed native emission leaked a temporary object");
        }

        // Runtime IR object: emitted by Claw, defines the runtime symbols,
        // and a non-X86 object is rejected by LLD cleanly (no crash, the
        // staging output is not produced).
        const auto runtimeObject = directory / "runtime-ir.o";
        claw::native::runtime::emitRuntimeObject(
            runtimeObject, "x86_64-unknown-linux-gnu", false);
        const auto runtimeBytes = read(runtimeObject);
        require(runtimeBytes.size() > 4 &&
                    runtimeBytes.substr(0, 4) == std::string("\177ELF", 4),
                "runtime IR object is not ELF");
        for (const char* symbol : {"claw.runtime.print.i128",
                                   "claw.runtime.println.u128",
                                   "claw.runtime.string.alloc",
                                   "claw.runtime.arena.alloc",
                                   "claw.runtime.str.contains",
                                   "claw.runtime.defect.division_by_zero"}) {
            require(runtimeBytes.find(symbol) != std::string::npos,
                    std::string("runtime IR object missing symbol ") + symbol);
        }
        // Runtime IR text: same module, verified, for the default-matrix
        // target-sanitizer relink (program IR + runtime IR instrumented).
        const auto runtimeIrText =
            claw::native::runtime::emitRuntimeIrText(
                "x86_64-unknown-linux-gnu");
        // Printed definitions carry linkage/visibility words between
        // `define` and the name (e.g. `define dso_local void @...`),
        // so check the name occurs on a `define` line, not a declare.
        for (const char* symbol :
             {"claw.runtime.println.i128", "claw.runtime.string.alloc",
              "claw.runtime.arena.alloc"}) {
            // LLVM prints dotted names unquoted: @claw.runtime...(
            const std::string needle = std::string("@") + symbol + "(";
            const std::string quotedNeedle =
                std::string("@\"") + symbol + "\"(";
            bool defined = false;
            size_t at = 0;
            while (!defined) {
                const size_t plainAt = runtimeIrText.find(needle, at);
                const size_t quotedAt = runtimeIrText.find(quotedNeedle, at);
                at = plainAt < quotedAt ? plainAt : quotedAt;
                if (at == std::string::npos) {
                    break;
                }
                const size_t lineStart = runtimeIrText.rfind('\n', at);
                const std::string line = runtimeIrText.substr(
                    lineStart == std::string::npos ? 0 : lineStart + 1,
                    at - (lineStart == std::string::npos ? 0 : lineStart + 1));
                if (line.rfind("define ", 0) == 0) {
                    defined = true;
                    break;
                }
                at += needle.size();
            }
            require(defined,
                    std::string("runtime IR text missing definition ") + symbol);
        }
        {
            std::ofstream stream(directory / "runtime-ir.ll",
                                 std::ios::binary);
            stream << runtimeIrText;
            require(stream.good(), "cannot write runtime-ir.ll artifact");
        }
        bool mismatchRejected = false;
        try {
            claw::native::runtime::emitRuntimeObject(
                runtimeObject, "aarch64-unknown-linux-gnu", false);
        } catch (const std::exception& error) {
            mismatchRejected =
                std::string(error.what()).find("does not match") != std::string::npos;
        }
        require(mismatchRejected, "runtime target mismatch was not rejected");
        require(read(runtimeObject) == runtimeBytes,
                "runtime mismatch changed the prior object");
        const auto foreignObject = directory / "aarch64.o";
        {
            std::ofstream stream(foreignObject, std::ios::binary);
            stream << aarch64Object();
        }
        const auto staging = directory / "aarch64-staging.exe";
        bool linkRejected = false;
        try {
            claw::native::link::linkElfExecutable(foreignObject, runtimeObject, staging);
        } catch (const std::exception& error) {
            linkRejected = std::string(error.what()).size() > 0;
            std::cout << "[native-object-api] non-X86 link diagnostic: "
                      << error.what() << '\n';
        }
        require(linkRejected, "AArch64 object was accepted by the ELF linker");
        require(!std::filesystem::exists(staging),
                "rejected non-X86 link produced a staging executable");
        // CRT discovery path logic: dotted GCC versions (Arch/Fedora)
        // parse and order above plain ones; non-version dirs reject.
        using claw::native::link::detail::parseGccVersion;
        require(parseGccVersion("13") == std::vector<long>{13},
                "plain GCC version did not parse");
        require(parseGccVersion("14.2.1") == std::vector<long>({14, 2, 1}),
                "dotted GCC version did not parse");
        require(parseGccVersion("14.2.1") > parseGccVersion("13"),
                "dotted GCC version did not order above plain");
        require(!parseGccVersion("13-foo").has_value() &&
                    !parseGccVersion("").has_value() &&
                    !parseGccVersion("14..1").has_value() &&
                    !parseGccVersion(".14").has_value(),
                "non-version directory name was accepted as GCC version");
        const auto gccRoots = claw::native::link::detail::gccRootCandidates();
        const auto hasRoot = [&](const char* root) {
            for (const auto& candidate : gccRoots) {
                if (candidate == root) return true;
            }
            return false;
        };
        require(hasRoot("/usr/lib/gcc/x86_64-linux-gnu") &&
                    hasRoot("/usr/lib/gcc/x86_64-redhat-linux") &&
                    hasRoot("/usr/lib/gcc/x86_64-pc-linux-gnu"),
                "GCC root candidates miss a distro layout");
        const auto glibcDirs = claw::native::link::detail::glibcDirCandidates();
        require(!glibcDirs.empty() &&
                    glibcDirs.front() == "/usr/lib/x86_64-linux-gnu",
                "glibc candidates must keep Debian multiarch first");
        std::cout << "[native-object-api/pass] O0/O2 ELF, target/layout, parser/verifier, prior-object preservation and staging cleanup\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[native-object-api/fail] " << error.what() << '\n';
        return 1;
    }
}
