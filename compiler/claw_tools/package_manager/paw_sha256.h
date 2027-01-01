#pragma once

// SHA-256 (FIPS 180-4) for Paw's package tree checksum,
// shared by both binaries: `paw fetch` computes the checksum
// it pins in paw.lock, and claw re-hashes the cache against
// that pin at build/check time with this same implementation,
// so the two sides cannot drift. Implemented here so neither
// binary needs a crypto library: the checksum is an
// integrity pin, and one small audited implementation beats
// a platform dependency for it. The canonical tree framing
// that feeds this hash is defined in paw_fetch.cpp and
// docs/getting_started/PACKAGES.md.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace paw {

class Sha256 {
  public:
    Sha256();
    void update(const void* data, size_t length);
    void update(std::string_view text);
    // Finalizes and returns 64 lowercase hex digits. The
    // object must not be reused after this call.
    std::string hexDigest();

  private:
    void compress(const uint8_t* block);
    std::array<uint32_t, 8> state_{};
    std::array<uint8_t, 64> block_{};
    size_t blockUsed_ = 0;
    uint64_t totalBytes_ = 0;
};

} // namespace paw
