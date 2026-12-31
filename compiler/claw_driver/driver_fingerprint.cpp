#include "claw_driver/driver_fingerprint.h"

#include "claw_backend/codegen/llvm.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <stdexcept>
#include <utility>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifndef CLAW_VERSION
#define CLAW_VERSION "unknown"
#endif

namespace claw::driver::fingerprint_detail {
namespace {

// ---------------------------------------------------------------------------
// SHA-256 (FIPS 180-4), implemented here so the driver needs
// no crypto library for a content hash. Pinned against
// hashlib by the fingerprint test suite (record hashes of
// the executable, the object, and every input file).
// ---------------------------------------------------------------------------

class Sha256 {
public:
    Sha256() { reset(); }

    void update(const void* data, size_t size) {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        total_ += size;
        while (size > 0) {
            const size_t take =
                std::min(size, block_.size() - blockSize_);
            std::memcpy(block_.data() + blockSize_, bytes, take);
            blockSize_ += take;
            bytes += take;
            size -= take;
            if (blockSize_ == block_.size()) {
                compress(block_.data());
                blockSize_ = 0;
            }
        }
    }

    void update(std::string_view text) {
        update(text.data(), text.size());
    }

    std::array<std::uint8_t, 32> finish() {
        const std::uint64_t bits = total_ * 8;
        const std::uint8_t pad = 0x80;
        update(&pad, 1);
        const std::uint8_t zero = 0;
        while (blockSize_ != 56) {
            update(&zero, 1);
        }
        std::array<std::uint8_t, 8> length{};
        for (int i = 0; i < 8; ++i) {
            length[static_cast<size_t>(i)] = static_cast<std::uint8_t>(
                bits >> (56 - 8 * i));
        }
        // Feed the length without counting it in total_.
        for (const std::uint8_t byte : length) {
            block_[blockSize_++] = byte;
            if (blockSize_ == block_.size()) {
                compress(block_.data());
                blockSize_ = 0;
            }
        }
        std::array<std::uint8_t, 32> digest{};
        for (size_t i = 0; i < state_.size(); ++i) {
            for (int j = 0; j < 4; ++j) {
                digest[i * 4 + static_cast<size_t>(j)] =
                    static_cast<std::uint8_t>(
                        state_[i] >> (24 - 8 * j));
            }
        }
        return digest;
    }

private:
    void reset() {
        state_ = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u,
                  0xa54ff53au, 0x510e527fu, 0x9b05688cu,
                  0x1f83d9abu, 0x5be0cd19u};
        blockSize_ = 0;
        total_ = 0;
    }

    static std::uint32_t rotr(std::uint32_t x, int n) {
        return (x >> n) | (x << (32 - n));
    }

    void compress(const std::uint8_t* block) {
        static constexpr std::array<std::uint32_t, 64> k = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
            0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
            0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
            0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
            0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
            0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
            0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
            0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
            0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
        std::array<std::uint32_t, 64> w{};
        for (size_t i = 0; i < 16; ++i) {
            w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
                   (static_cast<std::uint32_t>(block[i * 4 + 1])
                    << 16) |
                   (static_cast<std::uint32_t>(block[i * 4 + 2])
                    << 8) |
                   static_cast<std::uint32_t>(block[i * 4 + 3]);
        }
        for (size_t i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^
                                     rotr(w[i - 15], 18) ^
                                     (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^
                                     rotr(w[i - 2], 19) ^
                                     (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        auto [a, b, c, d, e, f, g, h] = state_;
        for (size_t i = 0; i < 64; ++i) {
            const std::uint32_t s1 =
                rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ (~e & g);
            const std::uint32_t temp1 =
                h + s1 + ch + k[i] + w[i];
            const std::uint32_t s0 =
                rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj =
                (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = s0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        state_[0] += a;
        state_[1] += b;
        state_[2] += c;
        state_[3] += d;
        state_[4] += e;
        state_[5] += f;
        state_[6] += g;
        state_[7] += h;
    }

    std::array<std::uint32_t, 8> state_{};
    std::array<std::uint8_t, 64> block_{};
    size_t blockSize_ = 0;
    std::uint64_t total_ = 0;
};

std::string hexDigest(const std::array<std::uint8_t, 32>& digest) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (const std::uint8_t byte : digest) {
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 0x0f]);
    }
    return out;
}

// Length-prefixed field feeding, so field boundaries can
// never be forged by shifting bytes between fields.
void feedField(Sha256& hash, std::string_view label,
               std::string_view value) {
    hash.update(label);
    const std::uint64_t size = value.size();
    std::array<std::uint8_t, 8> length{};
    for (int i = 0; i < 8; ++i) {
        length[static_cast<size_t>(i)] =
            static_cast<std::uint8_t>(size >> (56 - 8 * i));
    }
    hash.update(length.data(), length.size());
    hash.update(value);
}

std::string sanitizeStem(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (const char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(c);
        } else if (out.empty() || out.back() != '_') {
            out.push_back('_');
        }
    }
    return out.empty() ? std::string("main") : out;
}

std::string packageNameOf(
    const claw::workspace::LoadedProject& project) {
    if (project.config.has_value() &&
        !project.config->name.empty()) {
        return project.config->name;
    }
    return project.units[project.entryIndex].path.stem().string();
}

// Hash one regular file's contents. When `followSymlink`
// is false the path itself must be a regular file, never a
// symlink (implicit artifacts); when true (an explicitly
// named output) a symlink to a regular file hashes its
// target, matching rebuild semantics. Returns nullopt on
// any mismatch or I/O failure; callers treat that as a
// cache miss, never as proof.
std::optional<std::string> hashFileContents(
    const std::filesystem::path& path, bool followSymlink) {
#if defined(__unix__) || defined(__APPLE__)
    const int flags = O_RDONLY | O_CLOEXEC |
                      (followSymlink ? 0 : O_NOFOLLOW);
    const int fd = ::open(path.c_str(), flags);
    if (fd < 0) {
        return std::nullopt;
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        return std::nullopt;
    }
    Sha256 hash;
    std::array<char, 64 * 1024> buffer{};
    for (;;) {
        const ssize_t got = ::read(fd, buffer.data(), buffer.size());
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            ::close(fd);
            return std::nullopt;
        }
        if (got == 0) {
            break;
        }
        hash.update(buffer.data(), static_cast<size_t>(got));
    }
    ::close(fd);
    return hexDigest(hash.finish());
#else
    std::error_code error;
    const auto status = followSymlink
                            ? std::filesystem::status(path, error)
                            : std::filesystem::symlink_status(path,
                                                              error);
    if (error ||
        status.type() != std::filesystem::file_type::regular) {
        return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    Sha256 hash;
    std::array<char, 64 * 1024> buffer{};
    while (in) {
        in.read(buffer.data(),
                static_cast<std::streamsize>(buffer.size()));
        hash.update(buffer.data(),
                    static_cast<size_t>(in.gcount()));
    }
    if (in.bad()) {
        return std::nullopt;
    }
    return hexDigest(hash.finish());
#endif
}

// The compiler's own GNU build-id, read from the ELF note
// of /proc/self/exe on Linux: a rebuilt compiler with the
// same version string still invalidates every fingerprint.
// Empty when unavailable (non-Linux, no note); the version
// string is always part of the fingerprint regardless.
std::string compilerBuildId() {
#if defined(__linux__)
    const int fd = ::open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return {};
    }
    const auto readAt = [fd](std::uint64_t offset, void* data,
                             size_t size) {
        auto* bytes = static_cast<std::uint8_t*>(data);
        size_t done = 0;
        while (done < size) {
            const ssize_t got = ::pread(
                fd, bytes + done, size - done,
                static_cast<off_t>(offset + done));
            if (got <= 0) {
                return false;
            }
            done += static_cast<size_t>(got);
        }
        return true;
    };
    const auto u16 = [](const std::uint8_t* p) {
        return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
    };
    const auto u32 = [](const std::uint8_t* p) {
        return static_cast<std::uint32_t>(p[0]) |
               (static_cast<std::uint32_t>(p[1]) << 8) |
               (static_cast<std::uint32_t>(p[2]) << 16) |
               (static_cast<std::uint32_t>(p[3]) << 24);
    };
    const auto u64 = [&u32](const std::uint8_t* p) {
        return static_cast<std::uint64_t>(u32(p)) |
               (static_cast<std::uint64_t>(u32(p + 4)) << 32);
    };
    std::array<std::uint8_t, 64> header{};
    std::string result;
    // ELF64 little-endian only; anything else keeps "".
    if (readAt(0, header.data(), header.size()) &&
        header[0] == 0x7f && header[1] == 'E' && header[2] == 'L' &&
        header[3] == 'F' && header[4] == 2 && header[5] == 1) {
        const std::uint64_t phoff = u64(header.data() + 32);
        const std::uint16_t phentsize = u16(header.data() + 54);
        const std::uint16_t phnum = u16(header.data() + 56);
        for (std::uint16_t i = 0; i < phnum && result.empty();
             ++i) {
            std::array<std::uint8_t, 56> phdr{};
            if (phentsize < phdr.size() ||
                !readAt(phoff + static_cast<std::uint64_t>(i) *
                                    phentsize,
                        phdr.data(), phdr.size())) {
                break;
            }
            if (u32(phdr.data()) != 4) { // PT_NOTE
                continue;
            }
            const std::uint64_t offset = u64(phdr.data() + 8);
            const std::uint64_t filesz = u64(phdr.data() + 32);
            if (filesz > (1u << 20)) {
                continue;
            }
            std::vector<std::uint8_t> notes(
                static_cast<size_t>(filesz));
            if (!notes.empty() &&
                !readAt(offset, notes.data(), notes.size())) {
                continue;
            }
            size_t at = 0;
            while (at + 12 <= notes.size()) {
                const std::uint32_t namesz = u32(&notes[at]);
                const std::uint32_t descsz = u32(&notes[at + 4]);
                const std::uint32_t type = u32(&notes[at + 8]);
                const size_t nameAt = at + 12;
                const size_t descAt =
                    nameAt + ((namesz + 3u) & ~3u);
                const size_t next =
                    descAt + ((descsz + 3u) & ~3u);
                if (next > notes.size() || next <= at) {
                    break;
                }
                if (type == 3 && namesz == 4 && descsz > 0 &&
                    descsz <= 64 &&
                    std::memcmp(&notes[nameAt], "GNU\0", 4) == 0) {
                    static constexpr char digits[] =
                        "0123456789abcdef";
                    for (std::uint32_t j = 0; j < descsz; ++j) {
                        const std::uint8_t byte = notes[descAt + j];
                        result.push_back(digits[byte >> 4]);
                        result.push_back(digits[byte & 0x0f]);
                    }
                    break;
                }
                at = next;
            }
        }
    }
    ::close(fd);
    return result;
#else
    return {};
#endif
}

std::string jsonEscape(const std::string& text) {
    std::string out;
    static constexpr char digits[] = "0123456789abcdef";
    for (const unsigned char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                out += "\\u00";
                out.push_back(digits[c >> 4]);
                out.push_back(digits[c & 0x0f]);
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    return out;
}

std::string jsonString(const std::string& text) {
    return "\"" + jsonEscape(text) + "\"";
}

// ---------------------------------------------------------------------------
// Minimal strict JSON reader for the record this module
// writes (objects, arrays, strings, numbers, literals).
// Any deviation -- truncation, duplicate keys, trailing
// bytes, bad escapes -- is a parse failure, i.e. a cache
// miss, never a crash and never a partial trust.
// ---------------------------------------------------------------------------

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    std::string text; // string value or number spelling
    std::vector<JsonValue> items;
    // Object fields as parallel vectors: vector<pair<string,
    // JsonValue>> would instantiate pair over the incomplete
    // JsonValue, which libstdc++ rejects.
    std::vector<std::string> fieldKeys;
    std::vector<JsonValue> fieldValues;

    const JsonValue* field(const std::string& name) const {
        if (type != Type::Object) {
            return nullptr;
        }
        for (size_t i = 0; i < fieldKeys.size(); ++i) {
            if (fieldKeys[i] == name) {
                return &fieldValues[i];
            }
        }
        return nullptr;
    }
    std::optional<std::string> stringField(
        const std::string& name) const {
        const JsonValue* value = field(name);
        if (value == nullptr || value->type != Type::String) {
            return std::nullopt;
        }
        return value->text;
    }
};

class JsonParser {
public:
    explicit JsonParser(std::string_view text) : text_(text) {}

    std::optional<JsonValue> parse() {
        auto value = parseValue(0);
        if (!value.has_value()) {
            return std::nullopt;
        }
        skipSpace();
        if (at_ != text_.size()) {
            return std::nullopt;
        }
        return value;
    }

private:
    void skipSpace() {
        while (at_ < text_.size() &&
               (text_[at_] == ' ' || text_[at_] == '\t' ||
                text_[at_] == '\n' || text_[at_] == '\r')) {
            ++at_;
        }
    }

    bool consume(char c) {
        skipSpace();
        if (at_ < text_.size() && text_[at_] == c) {
            ++at_;
            return true;
        }
        return false;
    }

    std::optional<JsonValue> parseValue(int depth) {
        if (depth > 32) {
            return std::nullopt;
        }
        skipSpace();
        if (at_ >= text_.size()) {
            return std::nullopt;
        }
        const char c = text_[at_];
        if (c == '{') {
            return parseObject(depth);
        }
        if (c == '[') {
            return parseArray(depth);
        }
        if (c == '"') {
            auto text = parseString();
            if (!text.has_value()) {
                return std::nullopt;
            }
            JsonValue value;
            value.type = JsonValue::Type::String;
            value.text = std::move(*text);
            return value;
        }
        for (const auto& [spelling, type] :
             {std::pair<std::string_view, JsonValue::Type>{
                  "null", JsonValue::Type::Null},
              {"true", JsonValue::Type::Bool},
              {"false", JsonValue::Type::Bool}}) {
            if (text_.substr(at_).starts_with(spelling)) {
                at_ += spelling.size();
                JsonValue value;
                value.type = type;
                value.text = std::string(spelling);
                return value;
            }
        }
        // Number: -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?
        const size_t begin = at_;
        if (at_ < text_.size() && text_[at_] == '-') {
            ++at_;
        }
        if (at_ >= text_.size() || text_[at_] < '0' ||
            text_[at_] > '9') {
            return std::nullopt;
        }
        if (text_[at_] == '0') {
            ++at_;
        } else {
            while (at_ < text_.size() && text_[at_] >= '0' &&
                   text_[at_] <= '9') {
                ++at_;
            }
        }
        if (at_ < text_.size() && text_[at_] == '.') {
            ++at_;
            if (at_ >= text_.size() || text_[at_] < '0' ||
                text_[at_] > '9') {
                return std::nullopt;
            }
            while (at_ < text_.size() && text_[at_] >= '0' &&
                   text_[at_] <= '9') {
                ++at_;
            }
        }
        if (at_ < text_.size() &&
            (text_[at_] == 'e' || text_[at_] == 'E')) {
            ++at_;
            if (at_ < text_.size() &&
                (text_[at_] == '+' || text_[at_] == '-')) {
                ++at_;
            }
            if (at_ >= text_.size() || text_[at_] < '0' ||
                text_[at_] > '9') {
                return std::nullopt;
            }
            while (at_ < text_.size() && text_[at_] >= '0' &&
                   text_[at_] <= '9') {
                ++at_;
            }
        }
        JsonValue value;
        value.type = JsonValue::Type::Number;
        value.text = std::string(text_.substr(begin, at_ - begin));
        return value;
    }

    std::optional<JsonValue> parseObject(int depth) {
        JsonValue value;
        value.type = JsonValue::Type::Object;
        ++at_; // '{'
        if (consume('}')) {
            return value;
        }
        for (;;) {
            skipSpace();
            auto key = parseString();
            if (!key.has_value() || !consume(':')) {
                return std::nullopt;
            }
            for (const std::string& existing : value.fieldKeys) {
                if (existing == *key) {
                    return std::nullopt; // duplicate key
                }
            }
            auto item = parseValue(depth + 1);
            if (!item.has_value()) {
                return std::nullopt;
            }
            value.fieldKeys.push_back(std::move(*key));
            value.fieldValues.push_back(std::move(*item));
            if (consume(',')) {
                continue;
            }
            if (consume('}')) {
                return value;
            }
            return std::nullopt;
        }
    }

    std::optional<JsonValue> parseArray(int depth) {
        JsonValue value;
        value.type = JsonValue::Type::Array;
        ++at_; // '['
        if (consume(']')) {
            return value;
        }
        for (;;) {
            auto item = parseValue(depth + 1);
            if (!item.has_value()) {
                return std::nullopt;
            }
            value.items.push_back(std::move(*item));
            if (consume(',')) {
                continue;
            }
            if (consume(']')) {
                return value;
            }
            return std::nullopt;
        }
    }

    static void appendUtf8(std::string& out,
                           std::uint32_t codepoint) {
        if (codepoint < 0x80) {
            out.push_back(static_cast<char>(codepoint));
        } else if (codepoint < 0x800) {
            out.push_back(
                static_cast<char>(0xc0 | (codepoint >> 6)));
            out.push_back(
                static_cast<char>(0x80 | (codepoint & 0x3f)));
        } else if (codepoint < 0x10000) {
            out.push_back(
                static_cast<char>(0xe0 | (codepoint >> 12)));
            out.push_back(static_cast<char>(
                0x80 | ((codepoint >> 6) & 0x3f)));
            out.push_back(
                static_cast<char>(0x80 | (codepoint & 0x3f)));
        } else {
            out.push_back(
                static_cast<char>(0xf0 | (codepoint >> 18)));
            out.push_back(static_cast<char>(
                0x80 | ((codepoint >> 12) & 0x3f)));
            out.push_back(static_cast<char>(
                0x80 | ((codepoint >> 6) & 0x3f)));
            out.push_back(
                static_cast<char>(0x80 | (codepoint & 0x3f)));
        }
    }

    std::optional<std::uint32_t> parseHex4() {
        if (at_ + 4 > text_.size()) {
            return std::nullopt;
        }
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[at_++];
            value <<= 4;
            if (c >= '0' && c <= '9') {
                value |= static_cast<std::uint32_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                value |= static_cast<std::uint32_t>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                value |= static_cast<std::uint32_t>(c - 'A' + 10);
            } else {
                return std::nullopt;
            }
        }
        return value;
    }

    std::optional<std::string> parseString() {
        skipSpace();
        if (at_ >= text_.size() || text_[at_] != '"') {
            return std::nullopt;
        }
        ++at_;
        std::string out;
        for (;;) {
            if (at_ >= text_.size()) {
                return std::nullopt;
            }
            const unsigned char c =
                static_cast<unsigned char>(text_[at_++]);
            if (c == '"') {
                return out;
            }
            if (c < 0x20) {
                return std::nullopt;
            }
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (at_ >= text_.size()) {
                return std::nullopt;
            }
            const char escape = text_[at_++];
            switch (escape) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                auto first = parseHex4();
                if (!first.has_value()) {
                    return std::nullopt;
                }
                std::uint32_t codepoint = *first;
                if (codepoint >= 0xd800 && codepoint <= 0xdbff) {
                    if (at_ + 2 > text_.size() ||
                        text_[at_] != '\\' ||
                        text_[at_ + 1] != 'u') {
                        return std::nullopt;
                    }
                    at_ += 2;
                    auto second = parseHex4();
                    if (!second.has_value() || *second < 0xdc00 ||
                        *second > 0xdfff) {
                        return std::nullopt;
                    }
                    codepoint = 0x10000 +
                                ((codepoint - 0xd800) << 10) +
                                (*second - 0xdc00);
                } else if (codepoint >= 0xdc00 &&
                           codepoint <= 0xdfff) {
                    return std::nullopt;
                }
                appendUtf8(out, codepoint);
                break;
            }
            default:
                return std::nullopt;
            }
        }
    }

    std::string_view text_;
    size_t at_ = 0;
};

bool isDirectoryNoFollow(const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    return !error &&
           status.type() == std::filesystem::file_type::directory;
}

// Read the record file only through real (non-symlink)
// directories and as a regular non-symlink file, bounded
// in size. Any deviation is a miss.
std::optional<std::string> readRecordContent(
    const ComputedFingerprint& computed) {
    const auto dir = computed.recordPath.parent_path();
    if (!isDirectoryNoFollow(dir) ||
        !isDirectoryNoFollow(dir.parent_path()) ||
        !isDirectoryNoFollow(dir.parent_path().parent_path())) {
        return std::nullopt;
    }
    std::error_code error;
    const auto status =
        std::filesystem::symlink_status(computed.recordPath, error);
    if (error ||
        status.type() != std::filesystem::file_type::regular ||
        std::filesystem::file_size(computed.recordPath, error) >
            (16u << 20) ||
        error) {
        return std::nullopt;
    }
#if defined(__unix__) || defined(__APPLE__)
    const int fd = ::open(computed.recordPath.c_str(),
                          O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return std::nullopt;
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size < 0 ||
        static_cast<std::uint64_t>(st.st_size) > (16u << 20)) {
        ::close(fd);
        return std::nullopt;
    }
    std::string content;
    content.reserve(static_cast<size_t>(st.st_size));
    std::array<char, 64 * 1024> buffer{};
    for (;;) {
        const ssize_t got = ::read(fd, buffer.data(), buffer.size());
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            ::close(fd);
            return std::nullopt;
        }
        if (got == 0) {
            break;
        }
        content.append(buffer.data(), static_cast<size_t>(got));
        if (content.size() > (16u << 20)) {
            ::close(fd);
            return std::nullopt;
        }
    }
    ::close(fd);
    return content;
#else
    std::ifstream in(computed.recordPath, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string content((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
    if (in.bad() || content.size() > (16u << 20)) {
        return std::nullopt;
    }
    return content;
#endif
}

// Read one regular non-symlink file's exact bytes, bounded.
// Any deviation (symlink, non-regular, oversize, I/O error)
// is std::nullopt: an unproven cache entry, never an error.
std::optional<std::string> readRegularFileBounded(
    const std::filesystem::path& path, std::uint64_t bound) {
#if defined(__unix__) || defined(__APPLE__)
    const int fd = ::open(path.c_str(),
                          O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        return std::nullopt;
    }
    struct stat st {};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size < 0 ||
        static_cast<std::uint64_t>(st.st_size) > bound) {
        ::close(fd);
        return std::nullopt;
    }
    std::string content;
    content.reserve(static_cast<size_t>(st.st_size));
    std::array<char, 64 * 1024> buffer{};
    for (;;) {
        const ssize_t got = ::read(fd, buffer.data(), buffer.size());
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            ::close(fd);
            return std::nullopt;
        }
        if (got == 0) {
            break;
        }
        content.append(buffer.data(), static_cast<size_t>(got));
        if (content.size() > bound) {
            ::close(fd);
            return std::nullopt;
        }
    }
    ::close(fd);
    return content;
#else
    std::error_code error;
    const auto status =
        std::filesystem::symlink_status(path, error);
    if (error ||
        status.type() != std::filesystem::file_type::regular ||
        std::filesystem::file_size(path, error) > bound || error) {
        return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string content((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
    if (in.bad() || content.size() > bound) {
        return std::nullopt;
    }
    return content;
#endif
}

} // namespace

std::string sha256Hex(std::string_view data) {
    Sha256 hash;
    hash.update(data);
    return hexDigest(hash.finish());
}

bool looksLikePriorFingerprintRecord(const std::string& content) {
    return content.starts_with(
        "{\"generator\":\"claw-fingerprint-v1\"");
}

bool looksLikePriorObjectCacheIndex(const std::string& content) {
    return content.starts_with(
        "{\"generator\":\"claw-object-cache-index-v1\"");
}

namespace {

bool isHex64(const std::string& text) {
    if (text.size() != 64) {
        return false;
    }
    for (const char c : text) {
        if (!((c >= '0' && c <= '9') ||
              (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

} // namespace

std::optional<std::vector<ObjectCacheIndexEntry>>
parseObjectCacheIndex(const std::string& content) {
    if (!looksLikePriorObjectCacheIndex(content)) {
        return std::nullopt;
    }
    const auto index = JsonParser(content).parse();
    if (!index.has_value()) {
        return std::nullopt;
    }
    const auto generator = index->stringField("generator");
    if (!generator.has_value() ||
        *generator != "claw-object-cache-index-v1") {
        return std::nullopt;
    }
    const JsonValue* entries = index->field("entries");
    if (entries == nullptr ||
        entries->type != JsonValue::Type::Array ||
        entries->items.size() > kObjectCacheIndexMaxEntries) {
        return std::nullopt;
    }
    std::vector<ObjectCacheIndexEntry> parsed;
    for (const JsonValue& item : entries->items) {
        const auto fingerprint =
            item.stringField("object_fingerprint");
        const auto sha = item.stringField("object_sha256");
        if (!fingerprint.has_value() || !isHex64(*fingerprint) ||
            !sha.has_value() || !isHex64(*sha)) {
            return std::nullopt;
        }
        for (const ObjectCacheIndexEntry& seen : parsed) {
            if (seen.objectFingerprint == *fingerprint) {
                return std::nullopt; // duplicate: unproven
            }
        }
        parsed.push_back(
            ObjectCacheIndexEntry{*fingerprint, *sha});
    }
    return parsed;
}

std::string renderObjectCacheIndex(
    const std::vector<ObjectCacheIndexEntry>& entries) {
    std::string out =
        "{\"generator\":\"claw-object-cache-index-v1\","
        "\"entries\":[";
    bool first = true;
    for (const ObjectCacheIndexEntry& entry : entries) {
        if (!first) {
            out += ",";
        }
        first = false;
        out += "{\"object_fingerprint\":" +
               jsonString(entry.objectFingerprint) +
               ",\"object_sha256\":" +
               jsonString(entry.objectSha256) + "}";
    }
    out += "]}\n";
    return out;
}

std::vector<std::string> recordReferencedObjectFingerprints(
    const ComputedFingerprint& computed) {
    std::vector<std::string> referenced;
    const auto dir = computed.recordPath.parent_path();
    if (!isDirectoryNoFollow(dir) ||
        !isDirectoryNoFollow(dir.parent_path()) ||
        !isDirectoryNoFollow(dir.parent_path().parent_path())) {
        return referenced;
    }
    std::error_code error;
    for (const auto& entry :
         std::filesystem::directory_iterator(dir, error)) {
        if (error) {
            break;
        }
        const std::string name =
            entry.path().filename().string();
        if (!name.ends_with(".json")) {
            continue;
        }
        const auto content =
            readRegularFileBounded(entry.path(), 16u << 20);
        if (!content.has_value() ||
            !looksLikePriorFingerprintRecord(*content)) {
            continue;
        }
        const auto record = JsonParser(*content).parse();
        if (!record.has_value()) {
            continue;
        }
        const auto fingerprint =
            record->stringField("object_fingerprint");
        if (!fingerprint.has_value() ||
            !isHex64(*fingerprint)) {
            continue;
        }
        bool seen = false;
        for (const std::string& kept : referenced) {
            seen = seen || kept == *fingerprint;
        }
        if (!seen) {
            referenced.push_back(*fingerprint);
        }
    }
    return referenced;
}

std::filesystem::path fingerprintRecordPath(
    const claw::workspace::LoadedProject& project, bool release) {
    return project.packageRoot / "target" / "build" /
           "fingerprints" /
           (sanitizeStem(packageNameOf(project)) +
            (release ? "-release.json" : "-debug.json"));
}

std::optional<ComputedFingerprint> computeFingerprint(
    const claw::workspace::LoadedProject& project, bool release,
    const std::filesystem::path& absoluteOutput,
    std::string_view entryModule) {
    if (!project.structuredPackage || !project.configPath.has_value()) {
        return std::nullopt;
    }
    ComputedFingerprint computed;
    computed.packageName = packageNameOf(project);
    computed.profile = release ? "release" : "debug";
    computed.compilerVersion = CLAW_VERSION;
    computed.compilerBuildId = compilerBuildId();
    computed.targetTriple =
        std::string(claw::codegen::nativeTargetTriple());
    if (project.config.has_value()) {
        computed.linkLibraries = project.linkLibraries.empty()
            ? project.config->linkLibraries : project.linkLibraries;
    }
    computed.recordPath = fingerprintRecordPath(project, release);
    computed.outputPath = absoluteOutput;
    computed.objectPath = absoluteOutput;
    computed.objectPath += ".cat.o";

    // Every loaded source, by the exact bytes the loader
    // read, plus claw.toml re-read from disk. Paths are
    // package-relative when possible so the fingerprint is
    // stable across checkout locations for the same tree;
    // the output path field below still pins where this
    // build's artifacts must be for a hit.
    std::map<std::string, std::string> inputsByPath;
    const auto relativeName =
        [&project](const std::filesystem::path& path) {
            std::error_code error;
            const auto relative = std::filesystem::relative(
                path, project.packageRoot, error);
            if (!error && !relative.empty() &&
                *relative.begin() != "..") {
                return relative.generic_string();
            }
            return path.generic_string();
        };
    for (const auto& unit : project.units) {
        inputsByPath[unit.logicalPath.empty()
                         ? relativeName(unit.path)
                         : unit.logicalPath] =
            sha256Hex(unit.source);
    }
    // Every loaded package's manifest (path dependencies
    // included): a dep claw.toml change invalidates.
    for (size_t i = 1; i < project.packages.size(); ++i) {
        const auto& package = project.packages[i];
        std::ifstream in(package.root / "claw.toml",
                         std::ios::binary);
        if (!in) return std::nullopt;
        const std::string text(
            (std::istreambuf_iterator<char>(in)),
            std::istreambuf_iterator<char>());
        if (in.bad()) return std::nullopt;
        inputsByPath[package.name + "/claw.toml"] =
            sha256Hex(text);
    }
    {
        std::ifstream in(*project.configPath, std::ios::binary);
        if (!in) {
            return std::nullopt;
        }
        const std::string configText(
            (std::istreambuf_iterator<char>(in)),
            std::istreambuf_iterator<char>());
        if (in.bad()) {
            return std::nullopt;
        }
        inputsByPath[relativeName(*project.configPath)] =
            sha256Hex(configText);
    }
    // paw.lock pins the version-dependency graph; a lock
    // change invalidates like a manifest change.
    if (project.pawLockPath.has_value()) {
        std::ifstream in(*project.pawLockPath, std::ios::binary);
        if (!in) return std::nullopt;
        const std::string text(
            (std::istreambuf_iterator<char>(in)),
            std::istreambuf_iterator<char>());
        if (in.bad()) return std::nullopt;
        inputsByPath["paw.lock"] = sha256Hex(text);
    }
    for (const auto& [path, digest] : inputsByPath) {
        computed.inputs.push_back(FingerprintInput{path, digest});
    }

    // Stage 3 object fingerprint: exactly the codegen
    // inputs, in load order. Link libraries, the output
    // path/name, the package name, and the remaining
    // claw.toml fields cannot change the emitted object
    // (entry/dependency resolution already decided which
    // sources loaded, and the entry module is fed here),
    // so excluding them is what lets a link-only change
    // reuse the cached whole-program object. Any source
    // change, added/removed module, profile, compiler, or
    // target change is a different object fingerprint.
    {
        Sha256 objectHash;
        feedField(objectHash, "format",
                  "claw-object-fingerprint-v1");
        feedField(objectHash, "profile", computed.profile);
        feedField(objectHash, "profile-flags",
                  release ? "optimized,whole-program-o2,"
                            "gc-sections,merge-functions,"
                            "full-relro,strip"
                          : "unoptimized,faithful-layout");
        feedField(objectHash, "compiler-version",
                  computed.compilerVersion);
        feedField(objectHash, "compiler-build-id",
                  computed.compilerBuildId);
        feedField(objectHash, "target-triple",
                  computed.targetTriple);
        feedField(objectHash, "target-spec",
                  project.target.name + "/" +
                      std::to_string(
                          project.target.pointerWidthBits) +
                      "/" +
                      std::to_string(
                          project.target.ptrdiffWidthBits));
        feedField(objectHash, "entry-module", entryModule);
        for (const auto& unit : project.units) {
            feedField(objectHash, "unit-path",
                      unit.logicalPath.empty()
                          ? relativeName(unit.path)
                          : unit.logicalPath);
            feedField(objectHash, "unit-sha256",
                      sha256Hex(unit.source));
        }
        computed.objectFingerprint =
            hexDigest(objectHash.finish());
        computed.objectCachePath =
            project.packageRoot / "target" / "build" /
            "objects" /
            (computed.objectFingerprint + ".cat.o");
        computed.objectCacheIndexPath =
            project.packageRoot / "target" / "build" /
            "objects" / "index.json";
    }

    Sha256 hash;
    feedField(hash, "format", "claw-fingerprint-v1");
    feedField(hash, "package", computed.packageName);
    feedField(hash, "profile", computed.profile);
    // The flag set each profile name stands for today; the
    // compiler build-id below already changes with any
    // backend change, this keeps the record self-describing.
    feedField(hash, "profile-flags",
              release ? "optimized,whole-program-o2,gc-sections,"
                        "merge-functions,full-relro,strip"
                      : "unoptimized,faithful-layout");
    feedField(hash, "compiler-version", computed.compilerVersion);
    feedField(hash, "compiler-build-id", computed.compilerBuildId);
    feedField(hash, "target-triple", computed.targetTriple);
    feedField(hash, "target-spec",
              project.target.name + "/" +
                  std::to_string(project.target.pointerWidthBits) +
                  "/" +
                  std::to_string(project.target.ptrdiffWidthBits));
    feedField(hash, "output-path",
              computed.outputPath.generic_string());
    for (const std::string& library : computed.linkLibraries) {
        feedField(hash, "link-library", library);
    }
    for (const auto& input : computed.inputs) {
        feedField(hash, "input-path", input.path);
        feedField(hash, "input-sha256", input.sha256);
    }
    computed.fingerprint = hexDigest(hash.finish());
    return computed;
}

bool isCacheHit(const ComputedFingerprint& computed,
                bool explicitOutput) {
    const auto content = readRecordContent(computed);
    if (!content.has_value() ||
        !looksLikePriorFingerprintRecord(*content)) {
        return false;
    }
    const auto record = JsonParser(*content).parse();
    if (!record.has_value()) {
        return false;
    }
    const auto fieldEquals = [&record](const char* name,
                                       const std::string& want) {
        const auto got = record->stringField(name);
        return got.has_value() && *got == want;
    };
    if (!fieldEquals("generator", "claw-fingerprint-v1") ||
        !fieldEquals("package", computed.packageName) ||
        !fieldEquals("profile", computed.profile) ||
        !fieldEquals("fingerprint", computed.fingerprint) ||
        !fieldEquals("compiler_version",
                     computed.compilerVersion) ||
        !fieldEquals("compiler_build_id",
                     computed.compilerBuildId) ||
        !fieldEquals("target_triple", computed.targetTriple) ||
        !fieldEquals("output_path",
                     computed.outputPath.generic_string()) ||
        !fieldEquals("object_path",
                     computed.objectPath.generic_string())) {
        return false;
    }
    // The recorded input list must be exactly the computed
    // one (the fingerprint already covers it; this keeps a
    // hand-edited record from claiming a hit its own input
    // list contradicts).
    const JsonValue* inputs = record->field("inputs");
    if (inputs == nullptr ||
        inputs->type != JsonValue::Type::Array ||
        inputs->items.size() != computed.inputs.size()) {
        return false;
    }
    for (size_t i = 0; i < inputs->items.size(); ++i) {
        const auto path = inputs->items[i].stringField("path");
        const auto digest = inputs->items[i].stringField("sha256");
        if (!path.has_value() || !digest.has_value() ||
            *path != computed.inputs[i].path ||
            *digest != computed.inputs[i].sha256) {
            return false;
        }
    }
    const JsonValue* libraries = record->field("link_libraries");
    if (libraries == nullptr ||
        libraries->type != JsonValue::Type::Array ||
        libraries->items.size() != computed.linkLibraries.size()) {
        return false;
    }
    for (size_t i = 0; i < libraries->items.size(); ++i) {
        if (libraries->items[i].type != JsonValue::Type::String ||
            libraries->items[i].text != computed.linkLibraries[i]) {
            return false;
        }
    }
    const auto outputHash = record->stringField("output_sha256");
    const auto objectHash = record->stringField("object_sha256");
    if (!outputHash.has_value() || !objectHash.has_value()) {
        return false;
    }
    const auto actualOutput =
        hashFileContents(computed.outputPath, explicitOutput);
    if (!actualOutput.has_value() || *actualOutput != *outputHash) {
        return false;
    }
    const auto actualObject =
        hashFileContents(computed.objectPath, false);
    return actualObject.has_value() &&
           *actualObject == *objectHash;
}

std::optional<std::string> hashRegularFile(
    const std::filesystem::path& path) {
    return hashFileContents(path, false);
}

std::optional<std::string> provenCachedObject(
    const ComputedFingerprint& computed) {
    // The cache chain must be real folders, never symlinks:
    // a planted link at objects/ (or above it) bypasses the
    // cache instead of being followed, and the build redoes
    // codegen with the link left exactly as it is.
    const auto objectsDir = computed.objectCachePath.parent_path();
    if (!isDirectoryNoFollow(objectsDir) ||
        !isDirectoryNoFollow(objectsDir.parent_path()) ||
        !isDirectoryNoFollow(
            objectsDir.parent_path().parent_path())) {
        return std::nullopt;
    }
    // Claimed hashes for this build's object fingerprint,
    // from either proof: the per-profile record (stage 3)
    // or the multi-version index (stage 4, what makes an
    // A -> B -> A revert link-only). Neither is trusted
    // beyond the exact hash check on the bytes below.
    std::vector<std::string> claimedHashes;
    if (const auto content = readRecordContent(computed);
        content.has_value() &&
        looksLikePriorFingerprintRecord(*content)) {
        if (const auto record = JsonParser(*content).parse();
            record.has_value()) {
            const auto recordedFingerprint =
                record->stringField("object_fingerprint");
            const auto recordedHash =
                record->stringField("object_sha256");
            if (recordedFingerprint.has_value() &&
                *recordedFingerprint ==
                    computed.objectFingerprint &&
                recordedHash.has_value() &&
                isHex64(*recordedHash)) {
                claimedHashes.push_back(*recordedHash);
            }
        }
    }
    if (const auto content = readRegularFileBounded(
            computed.objectCacheIndexPath, 1u << 20);
        content.has_value()) {
        if (const auto entries = parseObjectCacheIndex(*content);
            entries.has_value()) {
            for (const ObjectCacheIndexEntry& entry : *entries) {
                if (entry.objectFingerprint ==
                    computed.objectFingerprint) {
                    claimedHashes.push_back(entry.objectSha256);
                }
            }
        }
    }
    if (claimedHashes.empty()) {
        return std::nullopt;
    }
    // Hash the exact bytes that will be reused: a cache
    // entry swapped, truncated, or tampered after it was
    // recorded/indexed hashes differently and is unproven.
    // The bound only guards memory; an object past it
    // simply redoes codegen (documented residual).
    constexpr std::uint64_t kObjectReadBound =
        std::uint64_t{512} << 20;
    auto bytes = readRegularFileBounded(computed.objectCachePath,
                                        kObjectReadBound);
    if (!bytes.has_value()) {
        return std::nullopt;
    }
    const std::string actual = sha256Hex(*bytes);
    for (const std::string& claimed : claimedHashes) {
        if (actual == claimed) {
            return bytes;
        }
    }
    return std::nullopt;
}

std::string renderFingerprintRecord(
    const ComputedFingerprint& computed) {
    // The executable may be an explicitly named symlink;
    // hash its regular-file target. The object is implicit
    // and must be a regular non-symlink file.
    const auto outputHash =
        hashFileContents(computed.outputPath, true);
    const auto objectHash =
        hashFileContents(computed.objectPath, false);
    if (!outputHash.has_value() || !objectHash.has_value()) {
        throw std::runtime_error(
            "Unable to hash the built artifacts for the build "
            "fingerprint record '" +
            computed.recordPath.string() +
            "'. The executable was built; build again to "
            "record its fingerprint.");
    }
    std::string out = "{\"generator\":\"claw-fingerprint-v1\"";
    const auto addField = [&out](const char* name,
                                 const std::string& value) {
        out += ",\"";
        out += name;
        out += "\":";
        out += jsonString(value);
    };
    addField("package", computed.packageName);
    addField("profile", computed.profile);
    addField("fingerprint", computed.fingerprint);
    addField("object_fingerprint",
             computed.objectFingerprint);
    addField("compiler_version", computed.compilerVersion);
    addField("compiler_build_id", computed.compilerBuildId);
    addField("target_triple", computed.targetTriple);
    out += ",\"link_libraries\":[";
    for (size_t i = 0; i < computed.linkLibraries.size(); ++i) {
        if (i > 0) {
            out += ",";
        }
        out += jsonString(computed.linkLibraries[i]);
    }
    out += "]";
    addField("output_path", computed.outputPath.generic_string());
    addField("output_sha256", *outputHash);
    addField("object_path", computed.objectPath.generic_string());
    addField("object_sha256", *objectHash);
    out += ",\"inputs\":[";
    for (size_t i = 0; i < computed.inputs.size(); ++i) {
        if (i > 0) {
            out += ",";
        }
        out += "{\"path\":";
        out += jsonString(computed.inputs[i].path);
        out += ",\"sha256\":";
        out += jsonString(computed.inputs[i].sha256);
        out += "}";
    }
    out += "]}\n";
    return out;
}

} // namespace claw::driver::fingerprint_detail
