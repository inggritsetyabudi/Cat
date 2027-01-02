// Paw, the C@ package manager (separate tool, ratified
// 2026-12-31). Stage one implements `paw fetch` for git
// dependencies pinned by tag or full revision; registry,
// add/update and audit are staged and rejected by name.
// Paw owns ~/.paw (PAW_HOME overrides), edits nothing in
// claw.toml in this stage, and writes paw.lock beside it so
// `claw build` stays offline.

#include "claw_tools/package_manager/paw_fetch.h"
#include "claw_driver/windows_utf8.h"
#include "claw_tools/package_manager/paw_manifest.h"

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

#ifndef PAW_VERSION
#define PAW_VERSION "0.0.0-dev"
#endif

namespace {

// Same color rule as claw's CLI: a TTY without NO_COLOR and
// with a color TERM gets escapes; a pipe, a redirect,
// NO_COLOR, or TERM unset/empty/dumb gets the exact same
// text with no escape bytes. Windows is always plain.
bool colorEnabled(bool toStderr) {
#ifdef _WIN32
    (void)toStderr;
    return false;
#else
    if (isatty(toStderr ? STDERR_FILENO : STDOUT_FILENO) == 0) {
        return false;
    }
    if (std::getenv("NO_COLOR") != nullptr) return false;
    const char* term = std::getenv("TERM");
    return term != nullptr && *term != '\0' &&
           std::strcmp(term, "dumb") != 0;
#endif
}

std::string paint(std::string_view text, std::string_view code,
                  bool color) {
    if (!color || text.empty()) return std::string(text);
    return "\033[" + std::string(code) + "m" + std::string(text) +
           "\033[0m";
}

int printHelp(bool toStderr) {
    const bool color = colorEnabled(toStderr);
    std::ostream& out = toStderr ? std::cerr : std::cout;
    out << paint("paw", "1;36", color)
        << " -- the C@ package manager\n\n"
        << paint("Usage:", "1;36", color) << "\n  "
        << paint("paw fetch", "1;32", color) << " ["
        << paint("folder", "2;37", color)
        << "]  fetch git dependencies into the Paw cache and "
           "write paw.lock\n  "
        << paint("paw --version", "1;32", color)
        << "       print the Paw version\n  "
        << paint("paw --help", "1;32", color)
        << "          print this help\n\n"
        << "Dependencies are declared in the one manifest, "
           "claw.toml\n(there is no paw.toml): a local path, a "
           "registry version, or a\ngit URL pinned by tag or "
           "full revision -- exactly one source,\nnever a "
           "branch. `paw fetch` clones the pinned revision "
           "into the\nimmutable cache under ~/.paw (PAW_HOME "
           "overrides) and writes a\ndeterministic paw.lock; "
           "`claw build` then resolves offline from\nthe lock "
           "and cache and never downloads. The registry does "
           "not\nexist yet: a version-only dependency is "
           "rejected by name.\n";
    return toStderr ? 2 : 0;
}

int fail(const std::string& message) {
    std::cerr << paint("error:", "1;31", colorEnabled(true)) << " "
              << message << "\n";
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    // Windows: exact UTF-8 arguments from the wide command
    // line (the narrow argv is ANSI-codepage text, so a
    // non-ASCII project folder arrived mangled), and binary
    // standard streams so printed paths are exact bytes.
    bool argvFailed = false;
    const auto utf8 = claw::driver::windowsUtf8Argv(&argvFailed);
    if (argvFailed) {
        std::cerr << "error: the command line is not valid "
                     "UTF-8 text (an unpaired surrogate in an "
                     "argument); rename the folder it names.\n";
        return 1;
    }
    std::vector<std::string> owned;
    if (utf8.has_value()) owned = *utf8;
    std::vector<char*> pointers;
    if (utf8.has_value()) {
        for (auto& arg : owned) pointers.push_back(arg.data());
        argc = static_cast<int>(pointers.size());
        argv = pointers.data();
    }
    const std::string command = argc > 1 ? argv[1] : "";
    if (command == "--help" || command == "-h" || command == "help") {
        return printHelp(false);
    }
    if (command == "--version" || command == "-V" ||
        command == "version") {
        std::cout << "paw " << PAW_VERSION << "\n";
        return 0;
    }
    if (command != "fetch") {
        if (!command.empty()) {
            std::cerr << paint("error:", "1;31", colorEnabled(true))
                      << " unknown command '" << command
                      << "'. Hint: `paw fetch` is the implemented "
                         "command; registry, add/update and audit "
                         "are staged.\n";
        }
        return printHelp(true);
    }
    if (argc > 3) {
        return fail("`paw fetch` takes at most one folder. Hint: "
                    "paw fetch [folder].");
    }
    const std::filesystem::path root =
        argc == 3
            ? std::filesystem::path(std::u8string(
                  argv[2], argv[2] + std::strlen(argv[2])))
            : std::filesystem::current_path();
    const bool color = colorEnabled(false);
    try {
        const paw::FetchReport report = paw::fetchProject(
            root, [color](const std::string& line) {
                // Color the leading verb only; the text is
                // identical with and without escapes.
                const size_t space = line.find(' ');
                if (color && space != std::string::npos) {
                    std::cout << paint(line.substr(0, space), "1;32",
                                       true)
                              << line.substr(space) << "\n";
                } else {
                    std::cout << line << "\n";
                }
            });
        std::cout << paint("done:", "1;32", color) << " "
                  << report.fetched << " fetched, " << report.cached
                  << " already cached, " << report.locked
                  << " locked in paw.lock\n";
        return 0;
    } catch (const paw::PawError& error) {
        return fail(error.what());
    } catch (const std::exception& error) {
        return fail(std::string("unexpected failure: ") +
                    error.what());
    }
}
