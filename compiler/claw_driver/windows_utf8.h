#pragma once

// Windows command line and standard streams as UTF-8, for
// the claw and paw entry points. The narrow argv the CRT
// hands main() is decoded through the ANSI codepage, so a
// project folder whose name is outside that codepage (a
// non-ASCII package path, a PAW_HOME under such a profile)
// arrived mangled before any package code ran. The wide
// command line is the exact text; converting it strictly to
// UTF-8 gives both tools the same byte form Linux argv has.
// An unpaired surrogate is an error, never a lossy name.
// Standard streams switch to binary so the UTF-8 bytes the
// tools print are exact, with no CRLF translation.

#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <fcntl.h>
#include <io.h>

#if defined(_MSC_VER)
#pragma comment(lib, "shell32.lib")
#endif
#endif

namespace claw::driver {

// The process arguments as UTF-8 strings on Windows, or
// nullopt when the platform already hands main() exact
// bytes (POSIX) -- or when the wide command line cannot be
// represented in UTF-8, which the caller reports by name
// instead of guessing. `failed` distinguishes the two.
inline std::optional<std::vector<std::string>>
windowsUtf8Argv(bool* failed) {
    *failed = false;
#if defined(_WIN32)
    (void)::_setmode(::_fileno(stdout), _O_BINARY);
    (void)::_setmode(::_fileno(stderr), _O_BINARY);
    int count = 0;
    wchar_t** wide =
        ::CommandLineToArgvW(::GetCommandLineW(), &count);
    if (wide == nullptr) {
        *failed = true;
        return std::nullopt;
    }
    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        const int length = ::WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, nullptr,
            0, nullptr, nullptr);
        if (length <= 0) {
            ::LocalFree(wide);
            *failed = true;
            return std::nullopt;
        }
        std::string text(static_cast<size_t>(length - 1), '\0');
        if (length > 1) {
            ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
                                  wide[i], -1, text.data(),
                                  length, nullptr, nullptr);
        }
        args.push_back(std::move(text));
    }
    ::LocalFree(wide);
    return args;
#else
    return std::nullopt;
#endif
}

} // namespace claw::driver
