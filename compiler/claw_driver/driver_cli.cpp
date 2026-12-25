#include "claw_driver/driver_internal.h"

#include "claw_driver/workspace/workspace.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace claw::driver {

using namespace driver_detail;

namespace driver_detail {
namespace {

// Claw palette (cyan/silver/green/yellow), one role per color so the
// help scans the same way everywhere it is printed:
//   heading / `claw`  bold cyan
//   command name      bold green
//   option            yellow
//   placeholder       dim silver
//   description       silver
// Color is decided per destination stream (stdout for help, stderr
// for usage errors): a TTY without NO_COLOR and with a color TERM
// gets escapes; a pipe, a redirect, NO_COLOR, or TERM=dumb gets the
// exact same text with no escape bytes at all.
constexpr std::string_view kHeading = "1;36";
constexpr std::string_view kCommand = "1;32";
constexpr std::string_view kOption = "33";
constexpr std::string_view kPlaceholder = "2;37";
constexpr std::string_view kDescription = "37";

std::string paint(std::string_view text, std::string_view code, bool color) {
    if (!color || text.empty()) return std::string(text);
    return "\033[" + std::string(code) + "m" + std::string(text) + "\033[0m";
}

struct HelpOption {
    std::string_view name;
    std::string_view description;
};

struct HelpCommand {
    std::string_view name;
    std::string_view usage; // after "claw "
    std::string_view description;
    std::vector<HelpOption> options;
    std::vector<std::string_view> notes;
};

const std::vector<HelpCommand>& helpCommands() {
    static const std::vector<HelpCommand> commands = {
        {"build", "build [--release] <input> [output]",
         "Compile a program into a native executable",
         {{"--release", "Build with optimizations; warnings are errors"},
          {"-h, --help", "Print this help"}},
         {"There is one native backend and no flag selects it: LIR is built",
          "directly into an LLVM module, the runtime is emitted as LLVM IR,",
          "and LLD links in-process (no external clang, no fallback).",
          "A build writes the executable and its <output>.cat.o object only;",
          "no .ll file is written. For LLVM IR on demand, run",
          "`claw llvm [--release] <input> > output.ll`.",
          "An explicit [output] path is used exactly as given. Artifact",
          "paths that would overwrite a source file, or an existing file",
          "that is not a prior build artifact, are refused."}},
        {"run", "run [--release] [input] [output]",
         "Build and run a project or a single .cat file",
         {{"--release", "Build with optimizations; warnings are errors"},
          {"-h, --help", "Print this help"}},
         {"With no [input], the current folder is built and run. Build",
          "status goes to stderr; the program's own output stays on stdout.",
          "Like build, run writes no .ll file; use `claw llvm` for IR."}},
        {"check", "check <input>",
         "Check a program for errors without building it",
         {{"-h, --help", "Print this help"}},
         {"Runs the same semantic, ownership, and MIR gates as build,",
          "without code generation. Dead code is a warning here."}},
        {"validate", "validate <input>",
         "Check a workspace, including its entry point",
         {{"-h, --help", "Print this help"}},
         {}},
        {"init", "init [folder]",
         "Create a new project (claw.toml and root main.cat)",
         {{"-h, --help", "Print this help"}},
         {"Refuses a folder that already has a claw.toml; an existing",
          "regular main.cat is preserved. The folder name becomes the",
          "project name, TOML-escaped exactly."}},
        {"fmt", "fmt [path] [--check]",
         "Format .cat source files; --check only reports changes",
         {{"--check", "Report files that would change; write nothing"},
          {"-h, --help", "Print this help"}},
         {}},
        {"clean", "clean [--cache | --all] [path]",
         "Remove build artifacts",
         {{"--cache", "Remove only target/build/cache/"},
          {"--all", "Remove all of target/ plus legacy build/"},
          {"-h, --help", "Print this help"}},
         {"Without a flag, removes target/debug/, target/release/, and",
          "legacy build/. [path] must be a project folder containing",
          "claw.toml; a file or unsafe root is refused, nothing removed."}},
        {"doc", "doc <source.cat>",
         "Print Markdown documentation for shared items",
         {{"-h, --help", "Print this help"}},
         {"Parses one .cat file and renders documented shared items;",
          "this is not a semantic check (run `claw check` for that)."}},
        {"hir", "hir <input>",
         "Print the analyzed HIR (compiler inspection output)",
         {{"-h, --help", "Print this help"}},
         {}},
        {"mir", "mir <input>",
         "Print the ownership-checked MIR (compiler inspection output)",
         {{"-h, --help", "Print this help"}},
         {}},
        {"mir-check", "mir-check <input>",
         "Internal: validate MIR CFG and drop/move/borrow dataflow; print findings",
         {{"-h, --help", "Print this help"}},
         {}},
        {"lir", "lir <input>",
         "Print the LIR used by the native backend (compiler inspection output)",
         {{"-h, --help", "Print this help"}},
         {}},
        {"llvm", "llvm [--release] <input>",
         "Print the LLVM IR for a program",
         {{"--release", "Print the exact whole-program release IR (program + runtime, internalized and optimized)"},
          {"-h, --help", "Print this help"}},
         {"IR goes to stdout and nothing is written to disk; redirect to",
          "save it: `claw llvm [--release] <input> > output.ll`.",
          "Without --release this is the verified program IR a debug build",
          "lowers (a library module without fn main prints its admitted",
          "functions). With --release it is the exact merged whole-program",
          "module a release build links, under the same admission as",
          "`claw build --release` (an entry point is required)."}},
        {"help", "help [command]",
         "Print help for Claw or one command",
         {{"-h, --help", "Print this help"}},
         {"`claw --help`, `claw <command> --help`, and `claw help <command>`",
          "print the same help text."}},
        {"version", "version",
         "Print the compiler version",
         {{"-V, --version", "Print the compiler version"},
          {"-h, --help", "Print this help"}},
         {}},
    };
    return commands;
}

const HelpCommand* findHelpCommand(std::string_view topic) {
    for (const auto& command : helpCommands()) {
        if (command.name == topic) return &command;
    }
    return nullptr;
}

// Color one usage line token by token: `claw` cyan, the command
// green, options yellow, placeholders and separators dim silver.
std::string paintUsageLine(std::string_view line, bool color) {
    if (!color) return std::string(line);
    std::string out;
    size_t i = 0;
    bool firstWord = true;
    bool secondWord = false;
    while (i < line.size()) {
        if (line[i] == ' ') {
            out += ' ';
            ++i;
            continue;
        }
        size_t j = i;
        while (j < line.size() && line[j] != ' ') ++j;
        const std::string_view token = line.substr(i, j - i);
        std::string_view code;
        if (firstWord && token == "claw") {
            code = "36";
        } else if (secondWord && findHelpCommand(token) != nullptr) {
            code = kCommand;
        } else if (token.find("--") != std::string_view::npos ||
                   (token.size() > 1 && token[0] == '-' &&
                    std::isalpha(static_cast<unsigned char>(token[1])))) {
            code = kOption;
        } else if (token.front() == '[' || token.front() == '<' ||
                   token == "|") {
            code = kPlaceholder;
        }
        out += code.empty() ? std::string(token) : paint(token, code, color);
        secondWord = firstWord;
        firstWord = false;
        i = j;
    }
    return out;
}

void printRow(std::ostream& out, std::string_view name,
              std::string_view description, size_t width,
              std::string_view nameCode, bool color) {
    // Wrap long descriptions at 78 columns with a hanging indent
    // aligned under the description column; plain and colored text
    // wrap identically.
    const size_t column = 2 + width + 1;
    const size_t room = 78 > column ? 78 - column : 20;
    out << "  " << paint(name, nameCode, color);
    if (name.size() < width) out << std::string(width - name.size(), ' ');
    out << ' ';
    std::string_view rest = description;
    bool firstLine = true;
    while (rest.size() > room) {
        size_t split = rest.rfind(' ', room);
        if (split == std::string_view::npos || split == 0) break;
        if (!firstLine) out << std::string(column, ' ');
        out << paint(rest.substr(0, split), kDescription, color) << '\n';
        rest = rest.substr(split + 1);
        firstLine = false;
    }
    if (!firstLine) out << std::string(column, ' ');
    out << paint(rest, kDescription, color) << '\n';
}

size_t editDistance(std::string_view a, std::string_view b) {
    std::vector<size_t> previous(b.size() + 1), current(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) previous[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        current[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            const size_t substitute =
                previous[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
            current[j] = std::min({previous[j] + 1, current[j - 1] + 1,
                                   substitute});
        }
        std::swap(previous, current);
    }
    return previous[b.size()];
}

std::string lowered(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

} // namespace

namespace {

namespace fs = std::filesystem;

// True when `path` itself exists, including as a dangling symlink
// (fs::exists follows the link and reports a dangling link as
// missing, which is exactly the case init/clean must not write or
// delete through).
bool lexists(const fs::path& path) {
    std::error_code ec;
    const auto status = fs::symlink_status(path, ec);
    return !ec && fs::exists(status);
}

bool isAncestorOf(const fs::path& ancestor, const fs::path& path) {
    auto ancestorIt = ancestor.begin();
    auto pathIt = path.begin();
    for (; ancestorIt != ancestor.end(); ++ancestorIt, ++pathIt) {
        if (pathIt == path.end() || *ancestorIt != *pathIt) {
            return false;
        }
    }
    return pathIt != path.end();
}

// Strict UTF-8: no overlong forms, no surrogates, nothing above
// U+10FFFF. A project name that is not UTF-8 cannot be written
// into claw.toml (TOML documents are UTF-8), so init rejects it
// before creating anything instead of emitting an invalid file.
bool isValidUtf8(std::string_view text) {
    size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        if (lead < 0x80) {
            ++i;
            continue;
        }
        size_t length = 0;
        char32_t value = 0;
        char32_t minimum = 0;
        if ((lead & 0xE0) == 0xC0) {
            length = 2;
            value = lead & 0x1F;
            minimum = 0x80;
        } else if ((lead & 0xF0) == 0xE0) {
            length = 3;
            value = lead & 0x0F;
            minimum = 0x800;
        } else if ((lead & 0xF8) == 0xF0) {
            length = 4;
            value = lead & 0x07;
            minimum = 0x10000;
        } else {
            return false;
        }
        if (i + length > text.size()) {
            return false;
        }
        for (size_t j = 1; j < length; ++j) {
            const auto continuation =
                static_cast<unsigned char>(text[i + j]);
            if ((continuation & 0xC0) != 0x80) {
                return false;
            }
            value = static_cast<char32_t>((value << 6) |
                                          (continuation & 0x3F));
        }
        if (value < minimum || value > 0x10FFFF ||
            (value >= 0xD800 && value <= 0xDFFF)) {
            return false;
        }
        i += length;
    }
    return true;
}

// Escape a folder name as a TOML basic string body, so a folder
// named `bad"name` or `bad\name` still produces a claw.toml that
// parses back to exactly that name. Spaces and non-ASCII UTF-8
// stay literal; only the characters TOML requires escaped are.
std::string escapeTomlBasicString(std::string_view text) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\t': out += "\\t"; break;
        case '\n': out += "\\n"; break;
        case '\f': out += "\\f"; break;
        case '\r': out += "\\r"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20 || c == '\x7f') {
                out += "\\u00";
                out += kHex[(static_cast<unsigned char>(c) >> 4) & 0xF];
                out += kHex[static_cast<unsigned char>(c) & 0xF];
            } else {
                out += c;
            }
            break;
        }
    }
    return out;
}

bool writeNewFile(const fs::path& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    out << content;
    out.close();
    return static_cast<bool>(out);
}

} // namespace

void printUsage(bool toStderr) {
    std::ostream& out = toStderr ? std::cerr : std::cout;
    const bool color = streamColorEnabled(toStderr);
    out << paint("Claw, the C@ compiler", kHeading, color) << "\n\n"
        << paint("Usage:", kHeading, color) << '\n';
    for (const std::string_view line :
         {"  claw <command> [arguments]",
          "  claw build [--release] <input> [output]",
          "  claw run [--release] [input] [output]",
          "  claw llvm [--release] <input>",
          "  claw init [folder]",
          "  claw clean [--cache | --all] [path]",
          "  claw fmt [path] [--check]",
          "  claw doc <source.cat>",
          "  claw help [command]"}) {
        out << paintUsageLine(line, color) << '\n';
    }
    out << '\n' << paint("Commands:", kHeading, color) << '\n';
    size_t width = 0;
    for (const auto& command : helpCommands()) {
        width = std::max(width, command.name.size());
    }
    for (const auto& command : helpCommands()) {
        printRow(out, command.name, command.description, width, kCommand,
                 color);
    }
    out << '\n' << paint("Options:", kHeading, color) << '\n';
    const std::vector<HelpOption> options = {
        {"-h, --help",
         "Print help (also: claw <command> --help, claw help <command>)"},
        {"-V, --version", "Print the compiler version"},
        {"--release",
         "Optimized build/run (warnings are errors); whole-program IR for llvm"},
    };
    size_t optionWidth = 0;
    for (const auto& option : options) {
        optionWidth = std::max(optionWidth, option.name.size());
    }
    for (const auto& option : options) {
        printRow(out, option.name, option.description, optionWidth, kOption,
                 color);
    }
    out << '\n'
        << paint("Aliases:", kHeading, color) << ' '
        << paint("emit-hir", kCommand, color) << ", "
        << paint("emit-mir", kCommand, color) << ", "
        << paint("emit-lir", kCommand, color) << ", "
        << paint("build-native", kCommand, color) << '\n'
        << paint("Run `claw help <command>` for command details.",
                 kDescription, color)
        << '\n';
}

void printCommandHelp(std::string_view topic, bool toStderr) {
    const HelpCommand* command = findHelpCommand(topic);
    if (command == nullptr) {
        printUsage(toStderr);
        return;
    }
    std::ostream& out = toStderr ? std::cerr : std::cout;
    const bool color = streamColorEnabled(toStderr);
    out << paint("Claw " + std::string(command->name), kHeading, color)
        << paint(" — ", kDescription, color)
        << paint(command->description, kDescription, color) << "\n\n"
        << paint("Usage:", kHeading, color) << '\n'
        << paintUsageLine("  claw " + std::string(command->usage), color)
        << "\n\n"
        << paint("Options:", kHeading, color) << '\n';
    size_t width = 0;
    for (const auto& option : command->options) {
        width = std::max(width, option.name.size());
    }
    for (const auto& option : command->options) {
        printRow(out, option.name, option.description, width, kOption, color);
    }
    if (!command->notes.empty()) {
        out << '\n' << paint("Notes:", kHeading, color) << '\n';
        for (const std::string_view note : command->notes) {
            out << "  " << paint(note, kDescription, color) << '\n';
        }
    }
}

std::string helpTopicForCommand(std::string_view rawCommand) {
    if (rawCommand == "emit-hir") return "hir";
    if (rawCommand == "emit-mir") return "mir";
    if (rawCommand == "emit-lir") return "lir";
    if (rawCommand == "check-mir") return "mir-check";
    if (rawCommand == "build-native") return "build";
    if (findHelpCommand(rawCommand) != nullptr) return std::string(rawCommand);
    return {};
}

std::string suggestCommand(std::string_view rawCommand) {
    const std::string needle = lowered(rawCommand);
    std::string best;
    size_t bestDistance = 3; // only suggest within edit distance 2
    for (const auto& command : helpCommands()) {
        const std::string candidate(command.name);
        const size_t distance = editDistance(needle, candidate);
        const bool prefix =
            needle.size() >= 3 &&
            (candidate.starts_with(needle) || needle.starts_with(candidate));
        if ((distance < bestDistance || (prefix && best.empty())) &&
            (distance <= 2 || prefix)) {
            best = candidate;
            bestDistance = distance;
        }
    }
    return best;
}

std::string canonicalizeCommand(std::string_view rawCommand) {
    if (rawCommand == "check") {
        return "check";
    }
    if (rawCommand == "doc") {
        return "doc";
    }
    if (rawCommand == "validate") {
        return "validate";
    }
    if (rawCommand == "hir" || rawCommand == "emit-hir") {
        return "hir";
    }
    if (rawCommand == "mir" || rawCommand == "emit-mir") {
        return "mir";
    }
    if (rawCommand == "mir-check" || rawCommand == "check-mir") {
        return "mir-check";
    }
    if (rawCommand == "lir" || rawCommand == "emit-lir") {
        return "lir";
    }
    if (rawCommand == "llvm") {
        return "llvm";
    }
    if (rawCommand == "build" || rawCommand == "build-native" || rawCommand == "run") {
        return "build";
    }
    return {};
}

std::string buildUnitContext(const claw::workspace::LoadedProject& project,
                             const claw::workspace::LoadedUnit& unit,
                             std::string_view projectName) {
    if (!project.structuredPackage) return std::string(projectName) + "::main";
    std::error_code error;
    auto relative = std::filesystem::relative(unit.path, project.packageRoot, error);
    std::string module = error ? unit.path.stem().string() : relative.replace_extension().generic_string();
    std::string normalized;
    for (char character : module) {
        if (character == '/') normalized += "::";
        else normalized += character;
    }
    return std::string(projectName) + "::" + (normalized.empty() ? unit.path.stem().string() : normalized);
}

// `claw clean [--cache | --all] [path]`: remove exactly the
// documented artifact folders of one Claw project, and nothing
// else. The root must be a project folder (it contains
// claw.toml): a regular file is never silently promoted to its
// parent folder, a symlink root is resolved first and judged by
// its real target, and the filesystem root, the home folder, and
// any folder containing the home folder are refused even if a
// stray claw.toml sits there. Every in-scope path is preflighted
// before anything is removed: an artifact path that is a symlink
// loses only the link, a symlinked intermediate folder (target/
// or target/build/) would resolve the removal outside the
// project and refuses the whole clean, and a non-directory at an
// artifact path is not an artifact folder and also refuses.
int runCleanCommand(int argc, char** argv) {
    std::string mode = "default";
    bool modeSeen = false;
    bool targetSeen = false;
    fs::path target = ".";
    for (int i = 2; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--cache" || arg == "--all") {
            if (modeSeen) {
                std::cerr << cliErrorPrefix()
                          << "claw clean: give only one of --cache or --all.\n";
                printCommandHelp("clean", true);
                return 1;
            }
            modeSeen = true;
            mode = arg;
        } else if (!arg.empty() && arg.front() == '-') {
            std::cerr << cliErrorPrefix() << "claw clean: unknown option "
                      << arg << ".\n";
            printCommandHelp("clean", true);
            return 1;
        } else if (targetSeen) {
            std::cerr << cliErrorPrefix()
                      << "claw clean: unexpected extra argument '" << arg
                      << "'.\n";
            printCommandHelp("clean", true);
            return 1;
        } else {
            targetSeen = true;
            target = arg;
        }
    }

    std::error_code ec;
    const auto targetStatus = fs::symlink_status(target, ec);
    if (ec || !fs::exists(targetStatus)) {
        std::cerr << "claw clean: path does not exist: " << target.string() << "\n";
        return 1;
    }
    if (!fs::is_directory(target)) {
        if (fs::is_symlink(targetStatus)) {
            std::cerr << "claw clean: '" << target.string()
                      << "' is a symlink that does not resolve to a folder, so nothing was removed. "
                         "Hint: pass the project folder itself (the folder containing claw.toml).\n";
        } else {
            std::cerr << "claw clean: '" << target.string()
                      << "' is not a folder; clean removes artifacts from a project folder, "
                         "never from a file's parent folder, so nothing was removed. "
                         "Hint: pass the folder that contains claw.toml, for example `claw clean .` inside the project.\n";
        }
        return 1;
    }
    const fs::path root = fs::canonical(target, ec);
    if (ec) {
        std::cerr << "claw clean: cannot resolve path: " << target.string()
                  << ": " << ec.message() << "\n";
        return 1;
    }
    if (root == root.root_path()) {
        std::cerr << "claw clean: refusing to clean the filesystem root '" << root.string()
                  << "'; nothing was removed. Hint: pass a project folder.\n";
        return 1;
    }
    const char* homeEnv = std::getenv("HOME");
    if (homeEnv == nullptr || homeEnv[0] == '\0') {
        homeEnv = std::getenv("USERPROFILE");
    }
    if (homeEnv != nullptr && homeEnv[0] != '\0') {
        std::error_code homeEc;
        const fs::path home = fs::canonical(fs::path(homeEnv), homeEc);
        if (!homeEc && (root == home || isAncestorOf(root, home))) {
            std::cerr << "claw clean: refusing to clean '" << root.string()
                      << "' because it is your home folder or contains it; nothing was removed. "
                         "Hint: pass the project folder inside it.\n";
            return 1;
        }
    }
    if (!fs::is_regular_file(root / "claw.toml")) {
        std::cerr << "claw clean: '" << root.string()
                  << "' is not a Claw project folder (no claw.toml), so nothing was removed. "
                     "Hint: run `claw clean` inside a project folder or pass its path; "
                     "`claw init <folder>` creates a project.\n";
        return 1;
    }

    // The documented scopes, with the intermediate folders whose
    // being a symlink would move the removal outside the project.
    struct ArtifactPath {
        fs::path path;
        std::vector<fs::path> intermediates;
    };
    std::vector<ArtifactPath> scope;
    std::string scopeText;
    if (mode == "--cache") {
        scope.push_back({root / "target" / "build" / "cache",
                         {root / "target", root / "target" / "build"}});
        scopeText = "target/build/cache";
    } else if (mode == "--all") {
        scope.push_back({root / "target", {}});
        scope.push_back({root / "build", {}});
        scopeText = "target or build";
    } else {
        scope.push_back({root / "target" / "debug", {root / "target"}});
        scope.push_back({root / "target" / "release", {root / "target"}});
        scope.push_back({root / "build", {}});
        scopeText = "target/debug, target/release, or build";
    }

    struct PlannedRemoval {
        fs::path path;
        bool linkOnly;
    };
    std::vector<PlannedRemoval> plan;
    for (const auto& artifact : scope) {
        for (const auto& intermediate : artifact.intermediates) {
            std::error_code statusEc;
            const auto status = fs::symlink_status(intermediate, statusEc);
            if (!statusEc && fs::is_symlink(status)) {
                std::cerr << "claw clean: '" << intermediate.string()
                          << "' is a symlink, so removing '" << artifact.path.string()
                          << "' would delete outside the project folder; nothing was removed. "
                             "Hint: replace the symlink with a real folder inside the project, "
                             "or remove the stale link yourself.\n";
                return 1;
            }
        }
        std::error_code statusEc;
        const auto status = fs::symlink_status(artifact.path, statusEc);
        if (statusEc || !fs::exists(status)) {
            continue;
        }
        if (fs::is_symlink(status)) {
            plan.push_back({artifact.path, true});
        } else if (fs::is_directory(status)) {
            plan.push_back({artifact.path, false});
        } else {
            std::cerr << "claw clean: '" << artifact.path.string()
                      << "' exists but is not a folder, so it is not a build artifact folder; "
                         "nothing was removed. Hint: move that file aside yourself if this path "
                         "should hold build artifacts.\n";
            return 1;
        }
    }

    if (plan.empty()) {
        std::cout << "Nothing to clean in " << root.string() << ": no " << scopeText
                  << " to remove.\n";
        return 0;
    }
    size_t totalEntries = 0;
    for (const auto& removal : plan) {
        std::error_code removeEc;
        size_t removed = 0;
        if (removal.linkOnly) {
            removed = fs::remove(removal.path, removeEc) ? 1 : 0;
        } else {
            removed = fs::remove_all(removal.path, removeEc);
        }
        if (removeEc) {
            std::cerr << "claw clean: failed to remove '" << removal.path.string()
                      << "': " << removeEc.message() << "\n";
            return 1;
        }
        totalEntries += removed;
        std::cout << "Removed " << removal.path.string() << " (" << removed
                  << (removed == 1 ? " entry" : " entries") << ")\n";
    }
    std::cout << "Cleaned " << root.string() << ": " << plan.size()
              << (plan.size() == 1 ? " artifact path, " : " artifact paths, ")
              << totalEntries << (totalEntries == 1 ? " entry" : " entries")
              << " removed.\n";
    return 0;
}

// `claw init [folder]`: create claw.toml + root main.cat (the one
// fn main of a project lives in root main.cat, declared by
// entry = "main.cat"). Everything that can refuse is checked
// before anything is created or written, so a refused init
// leaves the folder exactly as it was: the folder name must be
// usable as the TOML project name (valid UTF-8; quotes,
// backslashes, spaces, and unicode are escaped, not rejected),
// an existing claw.toml means the folder is already a project,
// and an existing main.cat is kept only when it is a regular
// file -- a symlink or folder there is never written through.
// main.cat is written before claw.toml, so the manifest is the
// commit marker: an interrupted init can simply be rerun.
int runInitCommand(int argc, char** argv) {
    if (argc > 3 || (argc > 2 && std::string_view(argv[2]).rfind("-", 0) == 0)) {
        std::cerr << cliErrorPrefix() << (argc > 3
            ? "claw init: unexpected extra argument '" + std::string(argv[3]) + "'."
            : "claw init: unknown option " + std::string(argv[2]) + ".") << "\n";
        printCommandHelp("init", true);
        return 1;
    }
    const fs::path dir = argc > 2 ? argv[2] : ".";
    std::error_code ec;
    fs::path absoluteDir = fs::absolute(dir, ec).lexically_normal();
    // A trailing separator (`claw init my_project/`) leaves an
    // empty filename; step up to the named folder itself. The
    // filesystem root stays nameless and is refused below.
    while (absoluteDir.filename().empty() &&
           absoluteDir.parent_path() != absoluteDir) {
        absoluteDir = absoluteDir.parent_path();
    }
    if (ec) {
        std::cerr << "claw init: cannot resolve project folder: " << dir.string() << "\n";
        return 1;
    }
    const std::string name = absoluteDir.filename().string();
    if (name.empty() || name == "." || name == "..") {
        std::cerr << "claw init: cannot derive a project name from '" << dir.string()
                  << "'; nothing was created. Hint: run `claw init <folder>` with a named "
                     "folder, for example `claw init my_project`.\n";
        return 1;
    }
    if (!isValidUtf8(name)) {
        std::cerr << "claw init: the folder name is not valid UTF-8, so it cannot be written "
                     "as the project name in claw.toml; nothing was created. "
                     "Hint: rename the folder to a UTF-8 name, then run `claw init` again.\n";
        return 1;
    }
    if (lexists(dir) && !fs::is_directory(dir)) {
        std::cerr << "claw init: '" << dir.string()
                  << "' already exists and is not a folder; nothing was created. "
                     "Hint: pass a new folder name or an existing folder.\n";
        return 1;
    }
    const fs::path manifest = dir / "claw.toml";
    const fs::path entry = dir / "main.cat";
    if (lexists(manifest)) {
        std::cerr << "claw init: " << manifest.string()
                  << " already exists; this folder is already a Claw project. Nothing was changed.\n";
        return 1;
    }
    bool keepEntry = false;
    if (lexists(entry)) {
        std::error_code statusEc;
        const auto status = fs::symlink_status(entry, statusEc);
        if (statusEc || !fs::is_regular_file(status)) {
            std::cerr << "claw init: " << entry.string()
                      << " already exists but is not a regular file, so init will not write "
                         "through it; nothing was created. Hint: move it aside, then run "
                         "`claw init` again.\n";
            return 1;
        }
        keepEntry = true;
    }

    // Remember which ancestor folders init is about to create so
    // a failed init can roll them back (deepest first, and only
    // while still empty: fs::remove on a folder refuses otherwise).
    std::vector<fs::path> createdDirs;
    for (fs::path ancestor = absoluteDir; !lexists(ancestor);
         ancestor = ancestor.parent_path()) {
        createdDirs.push_back(ancestor);
        if (ancestor == ancestor.parent_path()) {
            break;
        }
    }
    const auto rollbackDirs = [&createdDirs]() {
        for (const auto& created : createdDirs) {
            std::error_code removeEc;
            fs::remove(created, removeEc);
        }
    };

    fs::create_directories(dir, ec);
    if (ec || !fs::is_directory(dir)) {
        rollbackDirs();
        std::cerr << "claw init: cannot create project folder: " << dir.string() << "\n";
        return 1;
    }

    bool wroteEntry = false;
    if (!keepEntry) {
        wroteEntry = writeNewFile(
            entry, "fn main() -> Int32 {\n    println(\"Hello, Cat!\")\n    return 0\n}\n");
        if (!wroteEntry) {
            std::error_code removeEc;
            fs::remove(entry, removeEc);
            rollbackDirs();
            std::cerr << "claw init: cannot write file: " << entry.string() << "\n";
            return 1;
        }
    }
    const std::string manifestText =
        "[project]\nname = \"" + escapeTomlBasicString(name) +
        "\"\nversion = \"0.1.0\"\nedition = \"2025\"\n"
        "entry = \"main.cat\"\n\n[dependencies]\n";
    if (!writeNewFile(manifest, manifestText)) {
        std::error_code removeEc;
        fs::remove(manifest, removeEc);
        if (wroteEntry) {
            fs::remove(entry, removeEc);
        }
        rollbackDirs();
        std::cerr << "claw init: cannot write file: " << manifest.string() << "\n";
        return 1;
    }

    std::cout << "Created project " << name << " (" << manifest.string() << ", "
              << entry.string() << (keepEntry ? "; kept the existing main.cat" : "")
              << ")\n";
    return 0;
}

} // namespace driver_detail

} // namespace claw::driver
