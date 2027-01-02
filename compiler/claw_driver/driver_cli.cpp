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
// gets escapes; a pipe, a redirect, NO_COLOR, or TERM unset, empty,
// or "dumb" gets the exact same text with no escape bytes at all.
// Windows is always plain; no Windows color is claimed.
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
        {"build", "build [--release] [input] [output]",
         "Compile a program into a native executable",
         {{"--release", "Build with optimizations, stripped; warnings stay warnings"},
          {"-h, --help", "Print this help"}},
         {"There is one native backend and no flag selects it: LIR is built",
          "directly into an LLVM module, the runtime is emitted as LLVM IR,",
          "and LLD links in-process (no external clang, no fallback).",
          "A build writes the executable and its <output>.cat.o object only;",
          "no .ll file is written. For LLVM IR on demand, run",
          "`claw llvm [--release] [input] > output.ll`.",
          "An explicit [output] path is used exactly as given and may",
          "replace the regular file it names (a symlink there is",
          "followed to its target file, link preserved; a dangling",
          "symlink chain creates its final target), but never a",
          "source/input file. Implicit paths (the .cat.o, a default",
          "output, build-info) replace only a proven prior Claw",
          "artifact; a forged ELF header is not proof.",
          "Symlink handling here is proven on POSIX (Linux);",
          "Windows symlink behavior is not live-proven yet.",
          "With no [input], the current folder must be a project root",
          "(claw.toml), exactly like `claw run`. Input is a project",
          "folder (claw.toml), its claw.toml or root main.cat, or a",
          "standalone .cat file; a folder without claw.toml is",
          "rejected with an init/single-file tutor, never searched",
          "for a lone .cat file, and a module file inside a project",
          "is not an entry, build the project root instead.",
          "Project output is target/debug|release/<name>; a standalone",
          "file defaults to build/<name> beside it."}},
        {"run", "run [--release] [input] [output]",
         "Build and run a project or a single .cat file",
         {{"--release", "Build with optimizations, stripped; warnings stay warnings"},
          {"-h, --help", "Print this help"}},
         {"With no [input], the current folder must be a project root",
          "(claw.toml). A standalone .cat file runs directly; a folder",
          "without claw.toml is rejected with an init tutor, never",
          "searched for a lone .cat file. Build status goes to stderr;",
          "the program's own output stays on stdout. Like build, run",
          "writes no .ll file; use `claw llvm` for IR. An explicit",
          "[output] symlink is followed to its target file, link",
          "preserved, never a source/input file; symlink handling",
          "is proven on POSIX (Linux), Windows symlink behavior is",
          "not live-proven yet."}},
        {"check", "check [input]",
         "Check a program for errors without building it",
         {{"-h, --help", "Print this help"}},
         {"Runs the same semantic, ownership, and MIR gates as build,",
          "without code generation. Dead code is a warning, as in every profile.",
          "With no [input], the current folder must be a project root",
          "(claw.toml). A module file inside a project is checked in",
          "project context; a folder without claw.toml is rejected",
          "with an init/single-file tutor."}},
        {"validate", "validate [input]",
         "Check a workspace, including its entry point",
         {{"-h, --help", "Print this help"}},
         {"Like check, plus a required entry point: a project folder,",
          "its claw.toml or root main.cat, or a standalone file with",
          "fn main. With no [input], the current folder must be a",
          "project root (claw.toml). A module file inside a project",
          "is rejected with a tutor to the project root."}},
        {"init", "init [folder]",
         "Create a new project (claw.toml and root main.cat)",
         {{"-h, --help", "Print this help"}},
         {"Refuses a folder that already has a claw.toml; an existing",
          "regular main.cat is preserved. The folder name becomes the",
          "project name, TOML-escaped exactly. An explicitly named",
          "symlink folder is followed: the project is created in its",
          "real target folder, named after the path you gave.",
          "Symlink handling is proven on POSIX (Linux); Windows",
          "symlink behavior is not live-proven yet."}},
        {"fmt", "fmt [path] [--check]",
         "Format .cat source files; --check only reports changes",
         {{"--check", "Report files that would change; write nothing"},
          {"-h, --help", "Print this help"}},
         {"An explicitly named file is formatted as given (a symlink",
          "file is followed, its target formatted, link preserved);",
          "an explicitly named symlink folder is followed to its real",
          "target. Traversal inside a folder is recursive for .cat",
          "files, skipping target/, build/, hidden entries, and",
          "symlinks found inside the tree. Symlink handling is",
          "proven on POSIX (Linux); Windows symlink behavior is",
          "not live-proven yet."}},
        {"clean", "clean [--cache | --all] [path]",
         "Remove build artifacts",
         {{"--cache", "Remove only the build cache under "
          "target/build/ (objects/, fingerprints/, "
          "legacy cache/); executables are kept"},
          {"--all", "Remove all of target/ plus legacy build/"},
          {"-h, --help", "Print this help"}},
         {"Without a flag, removes target/debug/, target/release/, and",
          "legacy build/. [path] must be the project root folder",
          "containing claw.toml; a file, a project subfolder, or an",
          "unsafe root is refused, nothing removed. A symlink root",
          "is judged by its real target; an artifact symlink loses",
          "only the link, and a symlinked intermediate folder",
          "refuses the whole clean. Symlink handling is proven on",
          "POSIX (Linux); Windows symlink behavior is not",
          "live-proven yet."}},
        {"doc", "doc [source.cat | project]",
         "Print Markdown documentation for shared items",
         {{"-h, --help", "Print this help"}},
         {"Parses one .cat file and renders documented shared items",
          "(share declarations with a /// comment above them;",
          "a share shape/choice also lists its share methods",
          "with their signatures under its heading).",
          "With no input, or a project folder, the project entry",
          "(root main.cat, or lib.cat for a library) is documented.",
          "An empty result is explained on stderr, never silent.",
          "This is not a semantic check; run `claw check` for that."}},
        {"ast", "ast [--json] [input] [output]",
         "Print the parsed AST (compiler inspection output)",
         {{"--json", "Print the AST as JSON (never colored)"},
          {"-h, --help", "Print this help"}},
         {"Parse-stage inspection: the tree exactly as parsed, before",
          "semantic analysis. This is not a semantic check; run",
          "`claw check` for that. With no [input], the current folder",
          "must be a project root (claw.toml). A project entered",
          "through its folder or root main.cat prints every loaded",
          "module; a module file or a standalone file prints that",
          "one module.",
          "Text is colored only on a color terminal stdout; through a",
          "pipe, with NO_COLOR, or with TERM unset, empty, or dumb the",
          "exact same text prints plain. --json and an [output] file",
          "are always plain, with no escape bytes.",
          "An explicit [output] path is used exactly as given and may",
          "replace the regular file it names (a symlink there is",
          "followed to its target file, link preserved), but never a",
          "source/input file. Symlink handling here is proven on",
          "POSIX (Linux); Windows symlink behavior is not live-proven",
          "yet."}},
        {"hir", "hir [input]",
         "Print the analyzed HIR (compiler inspection output)",
         {{"-h, --help", "Print this help"}},
         {"With no [input], the current folder must be a project root",
          "(claw.toml); a folder without claw.toml is rejected with",
          "an init/single-file tutor."}},
        {"mir", "mir [input]",
         "Print the ownership-checked MIR (compiler inspection output)",
         {{"-h, --help", "Print this help"}},
         {"With no [input], the current folder must be a project root",
          "(claw.toml); a folder without claw.toml is rejected with",
          "an init/single-file tutor."}},
        {"mir-check", "mir-check [input]",
         "Internal: validate MIR CFG and drop/move/borrow dataflow; print findings",
         {{"-h, --help", "Print this help"}},
         {"With no [input], the current folder must be a project root",
          "(claw.toml); a folder without claw.toml is rejected with",
          "an init/single-file tutor."}},
        {"lir", "lir [input]",
         "Print the LIR used by the native backend (compiler inspection output)",
         {{"-h, --help", "Print this help"}},
         {"With no [input], the current folder must be a project root",
          "(claw.toml); a folder without claw.toml is rejected with",
          "an init/single-file tutor."}},
        {"llvm", "llvm [--release] [input]",
         "Print the LLVM IR for a program",
         {{"--release", "Print the exact whole-program release IR (program + runtime, internalized and optimized)"},
          {"-h, --help", "Print this help"}},
         {"With no [input], the current folder must be a project root",
          "(claw.toml). IR goes to stdout and nothing is written to",
          "disk; redirect to save it:",
          "`claw llvm [--release] [input] > output.ll`.",
          "Without --release this is the verified program IR a debug build",
          "lowers (a library module without fn main prints its admitted",
          "functions). With --release it is the exact merged whole-program",
          "module a release build links, under the same admission as",
          "`claw build --release` (an entry point is required, so a",
          "module file inside a project is rejected there)."}},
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

void printUsage(bool toStderr) {
    std::ostream& out = toStderr ? std::cerr : std::cout;
    const bool color = streamColorEnabled(toStderr);
    out << paint("Claw, the C@ compiler", kHeading, color) << "\n\n"
        << paint("Usage:", kHeading, color) << '\n';
    for (const std::string_view line :
         {"  claw <command> [arguments]",
          "  claw build [--release] [input] [output]",
          "  claw run [--release] [input] [output]",
          "  claw llvm [--release] [input]",
          "  claw init [folder]",
          "  claw clean [--cache | --all] [path]",
          "  claw fmt [path] [--check]",
          "  claw doc [source.cat | project]",
          "  claw ast [--json] [input] [output]",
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
         "Optimized build/run; whole-program IR for llvm"},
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
        << paint("emit-ast", kCommand, color) << ", "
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
    if (rawCommand == "emit-ast") return "ast";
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
    if (rawCommand == "ast" || rawCommand == "emit-ast") {
        return "ast";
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

} // namespace driver_detail

} // namespace claw::driver
