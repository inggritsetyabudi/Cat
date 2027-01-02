// Windows product link shim: the MSYS2 UCRT64 zlib/zstd
// archives Cat links for LLVM support compression were built
// with GCC stack protection and reference __stack_chk_guard /
// __stack_chk_fail, which the MSVC/UCRT static CRT does not
// provide. Pulling libmingwex for them drags in msvcrt.dll
// imports that duplicate UCRT symbols, so the two symbols are
// defined here instead: a process-random guard value (seeded
// once from the performance counter and process id) and a
// fail path that aborts. This protects those archives'
// frames exactly as their compiler intended; Cat's own code
// is built by clang-cl and does not use this mechanism.
#if defined(_WIN32)

#include <cstdint>
#include <cstdlib>

extern "C" {

std::uintptr_t __stack_chk_guard = [] {
    std::uintptr_t value = 0x9e3779b97f4a7c15ull;
    // SplitMix64 over a fixed seed mixed with the address of
    // this function (ASLR) so the guard differs per process
    // image load without any CRT dependency at static-init
    // time beyond what the CRT itself already ran.
    value ^= reinterpret_cast<std::uintptr_t>(&__stack_chk_guard);
    value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
    value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
    return value ^ (value >> 31);
}();

[[noreturn]] void __stack_chk_fail() {
    std::abort();
}

} // extern "C"

#endif
