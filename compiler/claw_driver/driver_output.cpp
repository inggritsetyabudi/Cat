#include "claw_driver/driver_internal.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace claw::driver {

using namespace driver_detail;

namespace driver_detail {

bool standardErrorIsTerminal() {
#if defined(_WIN32)
    return _isatty(_fileno(stderr)) != 0;
#else
    return isatty(fileno(stderr)) != 0;
#endif
}

bool standardOutputIsTerminal() {
#if defined(_WIN32)
    return _isatty(_fileno(stdout)) != 0;
#else
    return isatty(fileno(stdout)) != 0;
#endif
}

bool streamColorEnabled(bool toStderr) {
    const bool terminal =
        toStderr ? standardErrorIsTerminal() : standardOutputIsTerminal();
    if (!terminal || std::getenv("NO_COLOR") != nullptr) {
        return false;
    }
#if defined(_WIN32)
    // Windows always uses plain text: no color is claimed or
    // emitted there (Windows CLI behavior is not live-proven;
    // the proven target is GNU/Linux x86_64).
    return false;
#else
    // TERM must name a color-capable terminal: unset, empty,
    // and "dumb" are all plain (integration batch 30: unset/empty used
    // to color, contradicting the help/docs contract).
    const char* term = std::getenv("TERM");
    return term != nullptr && std::string_view(term) != "" &&
           std::string_view(term) != "dumb";
#endif
}

bool diagnosticColorEnabled() {
    return streamColorEnabled(true);
}

std::string cliErrorPrefix() {
    return diagnosticColorEnabled() ? "\033[1;31merror:\033[0m " : "error: ";
}

std::string cliHelpPrefix() {
    return diagnosticColorEnabled() ? "\033[36m = help:\033[0m " : " = help: ";
}

std::string colorizeDiagnosticToken(std::string text, std::string_view token, std::string_view color) {
    size_t position = 0;
    while ((position = text.find(token, position)) != std::string::npos) {
        const std::string replacement = std::string(color) + std::string(token) + "\033[0m";
        text.replace(position, token.size(), replacement);
        position += replacement.size();
    }
    return text;
}

void printBuildError(std::string_view message) {
    std::cerr << (diagnosticColorEnabled() ? "\033[1;31merror:\033[0m " : "error: ")
              << message << '\n';
}

void printFrontendOnlyLlvmRejection() {
    const bool color = diagnosticColorEnabled();
    std::cerr << (color ? "\033[1;31merror:\033[0m " : "error: ")
              << "'claw llvm' is unavailable: this claw binary is a "
                 "frontend-only build without LLVM, and LLVM IR "
                 "inspection uses the direct builder\n"
              << (color ? "\033[36m = help:\033[0m " : " = help: ")
              << "rebuild Claw with LLVM SDK 23.1.3 (the CMake default, "
                 "via CLAW_LLVM_CONFIG); check/fmt/doc and ast/hir/mir/lir "
                 "inspection still work in this frontend-only build\n";
}

void printFrontendOnlyBuildRejection() {
    // Frontend-only (CLAW_WITHOUT_LLVM=ON) variant: no native backend
    // is included, so build/run are rejected early and honestly,
    // before progress or semantic analysis. Check, fmt, doc and
    // ast/hir/mir/lir inspection keep working in this build.
    const bool color = diagnosticColorEnabled();
    std::cerr << (color ? "\033[1;31merror:\033[0m " : "error: ")
              << "native backend 'llvm-direct-lld"
              << "' is unavailable: this claw binary is a frontend-only "
                 "build without LLVM and cannot build or run native "
                 "executables\n"
              << (color ? "\033[36m = help:\033[0m " : " = help: ")
              << "rebuild Claw with LLVM SDK 23.1.3 (the CMake default, "
                 "via CLAW_LLVM_CONFIG) to use the only backend, "
                 "'llvm-direct-lld' (no external clang); "
                 "check/fmt/doc and ast/hir/mir/lir inspection still work "
                 "in this frontend-only build\n";
}

void printBuildFailure(std::string_view name) {
    printBuildError("build failed for `" + std::string(name) + "`");
}

// The `@since`/`@deprecated` dating lines `claw doc` renders
// under an item (compatibility decision, 2027-01-01), in the
// one spelling docs/language/compatibility.md promises.
std::string compatDocumentation(
    const claw::frontend::compat::CompatMetadata& compat) {
    std::string text;
    if (compat.sinceVersion.has_value() || !compat.sinceEdition.empty()) {
        text += "**Since**";
        if (compat.sinceVersion.has_value()) {
            text += " " + compat.sinceVersion->str();
        }
        if (!compat.sinceEdition.empty()) {
            text += compat.sinceVersion.has_value()
                ? " (edition " + compat.sinceEdition + ")"
                : " edition " + compat.sinceEdition;
        }
        text += ".";
        if (!compat.sinceDescription.empty()) {
            text += " " + compat.sinceDescription;
        }
    }
    if (compat.deprecated) {
        if (!text.empty()) {
            text += "\n\n";
        }
        text += "**Deprecated**";
        if (compat.deprecatedSince.has_value()) {
            text += " since " + compat.deprecatedSince->str();
        }
        if (compat.removedIn.has_value()) {
            text += compat.deprecatedSince.has_value() ? ", removed in "
                                                       : " removed in ";
            text += compat.removedIn->str();
        }
        text += ".";
        if (!compat.replacement.empty()) {
            text += " Use `" + compat.replacement + "` instead.";
        }
        if (!compat.deprecatedDescription.empty()) {
            text += " " + compat.deprecatedDescription;
        }
    }
    return text;
}

DocumentationResult renderDocumentation(
    const claw::frontend::ModuleDecl& module,
    const std::vector<claw::frontend::ImportedBinding>&
        importedBindings) {
    // One rendered block per documented or dated share item, in
    // source order across own declarations and `share import`
    // re-exports (the AST keeps the two in separate vectors, so
    // merge by span). A re-exported item renders with the `///`
    // and dating metadata from its origin module, carried on its
    // imported binding; a `///` above the `share import` itself
    // renders as the re-export's introduction ahead of its items.
    // A dated item renders even without a `///` comment: the
    // since/deprecated line is documentation a reader needs, but
    // the item still counts as undocumented for the empty-result
    // explanation.
    //
    // A share shape/choice/contract also renders its public
    // members under its own heading, in declaration order:
    // `## Owner.member`, the full signature in a `cat` fence
    // (an `implements` header with its bound clause above a
    // generic or contract method, an owner header above a
    // field/variant/contract method), the member's `///`,
    // and its dating line. Members are inherent `share fn`
    // methods, contract methods, contract-implementation
    // methods (`## Owner.method (Contract)`, so they never
    // read as inherent callables), `share` shape fields, and
    // choice variants. Every member renders at least its
    // signature, documented or not -- a member is part of
    // the owner's public surface, so omitting an undocumented
    // one would silently hide API a reader can use (the
    // owner block renders for the same reason even when the
    // owner itself has no `///`). A private field and an
    // implementation of a private contract never render:
    // neither is nameable by a reader.
    struct Block {
        size_t line = 0;
        size_t column = 0;
        size_t sequence = 0;
        std::string text;
    };
    using MethodDocs =
        std::vector<claw::frontend::ExportedMethodDocumentation>;
    std::vector<Block> blocks;
    DocumentationResult result;
    size_t sequence = 0;
    const auto addItem = [&](
                             size_t line, size_t column,
                             const std::string& name,
                             const std::optional<std::string>& docs,
                             const claw::frontend::compat::CompatMetadata&
                                 compat =
                                     claw::frontend::compat::CompatMetadata{},
                             const MethodDocs& methods = MethodDocs{}) {
        const MethodDocs& members = methods;
        ++result.shareTotal;
        if (!docs.has_value()) {
            ++result.shareUndocumented;
        }
        for (const auto& method : members) {
            ++result.shareTotal;
            if (!method.documentation.has_value()) {
                ++result.shareUndocumented;
            }
        }
        if (!docs.has_value() && compat.empty() && members.empty()) {
            return;
        }
        std::vector<std::string> sections;
        if (docs.has_value() && !docs->empty()) {
            sections.push_back(*docs);
        }
        const std::string dating = compatDocumentation(compat);
        if (!dating.empty()) {
            sections.push_back(dating);
        }
        for (const auto& method : members) {
            std::string section =
                "## " + name + "." +
                (method.heading.empty() ? method.name
                                        : method.heading) +
                                  "\n\n```cat\n" + method.signature +
                                  "\n```";
            if (method.documentation.has_value() &&
                !method.documentation->empty()) {
                section += "\n\n" + *method.documentation;
            }
            const std::string methodDating =
                compatDocumentation(method.compat);
            if (!methodDating.empty()) {
                section += "\n\n" + methodDating;
            }
            sections.push_back(std::move(section));
        }
        std::string body;
        for (size_t i = 0; i < sections.size(); ++i) {
            if (i != 0) {
                body += "\n\n";
            }
            body += sections[i];
        }
        blocks.push_back(Block{line, column, sequence++,
                               "# " + name + "\n\n" + body + "\n"});
    };

    // This module's own public members, keyed by owner, in
    // declaration order: fields/variants/contract methods
    // from the owner declaration first, then inherent share
    // methods and contract-implementation methods across
    // every implements block. Only a share owner renders
    // them (sema rejects a `share fn` method on any other
    // owner, CAT0110, so this is the exported surface
    // exactly). A contract implementation renders under its
    // share type, or under its share contract when the type
    // is not a local share item; a private contract's
    // implementation never renders.
    std::unordered_set<std::string> shareTypes;
    std::unordered_set<std::string> shareContracts;
    std::unordered_set<std::string> exportableContracts;
    for (const auto& binding : importedBindings) {
        if (binding.kind ==
            claw::frontend::SymbolKind::Contract) {
            exportableContracts.insert(binding.name);
        }
    }
    for (const char* builtin :
         {"Show", "Default", "Hash", "Equal", "Drop"}) {
        exportableContracts.insert(builtin);
    }
    for (const auto& decl : module.declarations) {
        if (!decl || !decl->isShared) {
            continue;
        }
        if (const auto* shape =
                dynamic_cast<const claw::frontend::ShapeDecl*>(
                    decl.get())) {
            shareTypes.insert(shape->name);
        } else if (const auto* choice =
                       dynamic_cast<const claw::frontend::ChoiceDecl*>(
                           decl.get())) {
            shareTypes.insert(choice->name);
        } else if (const auto* contract =
                       dynamic_cast<const claw::frontend::ContractDecl*>(
                           decl.get())) {
            shareContracts.insert(contract->name);
            exportableContracts.insert(contract->name);
        }
    }
    std::unordered_map<std::string, MethodDocs> ownMethods;
    for (const auto& decl : module.declarations) {
        if (!decl || !decl->isShared) {
            continue;
        }
        if (const auto* shape =
                dynamic_cast<const claw::frontend::ShapeDecl*>(
                    decl.get())) {
            const std::string header =
                claw::frontend::documentationOwnerHeader(
                    "shape", shape->name, shape->typeParams, true);
            for (const auto& field : shape->fields) {
                if (!field.isShared) {
                    continue;
                }
                ownMethods[shape->name].push_back(
                    claw::frontend::ExportedMethodDocumentation{
                        field.name,
                        header + "\n" +
                            claw::frontend::
                                documentationFieldSignature(field),
                        field.documentation,
                        claw::frontend::compat::CompatMetadata{},
                        ""});
            }
        } else if (const auto* choice =
                       dynamic_cast<const claw::frontend::ChoiceDecl*>(
                           decl.get())) {
            const std::string header =
                claw::frontend::documentationOwnerHeader(
                    "choice", choice->name, choice->typeParams,
                    true);
            for (const auto& variant : choice->variants) {
                ownMethods[choice->name].push_back(
                    claw::frontend::ExportedMethodDocumentation{
                        variant.tag,
                        header + "\n" +
                            claw::frontend::
                                documentationVariantSignature(
                                    variant),
                        variant.documentation,
                        claw::frontend::compat::CompatMetadata{},
                        ""});
            }
        } else if (const auto* contract =
                       dynamic_cast<const claw::frontend::ContractDecl*>(
                           decl.get())) {
            const std::string header =
                claw::frontend::documentationOwnerHeader(
                    "contract", contract->name,
                    contract->typeParams, true);
            for (const auto& method : contract->methods) {
                ownMethods[contract->name].push_back(
                    claw::frontend::ExportedMethodDocumentation{
                        method->name,
                        header + "\n" +
                            claw::frontend::
                                documentationMethodSignature(
                                    *method),
                        method->documentation,
                        method->compatMetadata(),
                        ""});
            }
        }
    }
    for (const auto& decl : module.declarations) {
        const auto* impl =
            dynamic_cast<const claw::frontend::ImplementsDecl*>(
                decl.get());
        if (!impl) {
            continue;
        }
        const bool isContractImpl =
            impl->contractName.has_value();
        if (isContractImpl &&
            !exportableContracts.contains(*impl->contractName)) {
            continue;
        }
        std::string owner;
        if (shareTypes.contains(impl->typeName)) {
            owner = impl->typeName;
        } else if (isContractImpl &&
                   shareContracts.contains(*impl->contractName)) {
            owner = *impl->contractName;
        } else {
            continue;
        }
        for (const auto& method : impl->methods) {
            if (!isContractImpl && !method->isShared) {
                continue;
            }
            std::string signature =
                claw::frontend::documentationMethodSignature(
                    *method);
            if (claw::frontend::
                    documentationImplementsHeaderNeeded(*impl)) {
                signature =
                    claw::frontend::
                        documentationImplementsHeader(*impl) +
                    "\n" + signature;
            }
            ownMethods[owner].push_back(
                claw::frontend::ExportedMethodDocumentation{
                    method->name,
                    signature,
                    method->documentation,
                    method->compatMetadata(),
                    isContractImpl
                        ? method->name + " (" +
                              *impl->contractName + ")"
                        : std::string{}});
        }
    }
    const MethodDocs noMethods;
    const auto methodsOf = [&](const std::string& owner)
        -> const MethodDocs& {
        const auto found = ownMethods.find(owner);
        return found == ownMethods.end() ? noMethods : found->second;
    };

    for (const auto& decl : module.declarations) {
        if (!decl || !decl->isShared) {
            continue;
        }
        std::string name;
        bool isTypeOwner = false;
        if (const auto* fn = dynamic_cast<const claw::frontend::FnDecl*>(decl.get())) {
            name = fn->name;
        } else if (const auto* shape = dynamic_cast<const claw::frontend::ShapeDecl*>(decl.get())) {
            name = shape->name;
            isTypeOwner = true;
        } else if (const auto* choice = dynamic_cast<const claw::frontend::ChoiceDecl*>(decl.get())) {
            name = choice->name;
            isTypeOwner = true;
        } else if (const auto* contract = dynamic_cast<const claw::frontend::ContractDecl*>(decl.get())) {
            name = contract->name;
            isTypeOwner = true;
        } else {
            continue;
        }
        addItem(decl->span.line, decl->span.column, name,
                decl->documentation, decl->compatMetadata(),
                isTypeOwner ? methodsOf(name) : noMethods);
    }

    const auto findBinding = [&](const std::string& name)
        -> const claw::frontend::ImportedBinding* {
        for (const auto& binding : importedBindings) {
            if (binding.name == name) return &binding;
        }
        return nullptr;
    };
    for (const auto& imp : module.imports) {
        if (!imp.isShared) {
            continue;
        }
        if (imp.documentation.has_value()) {
            blocks.push_back(Block{imp.span.line, imp.span.column,
                                   sequence++,
                                   *imp.documentation + "\n"});
        }
        if (!imp.items.empty()) {
            for (const auto& item : imp.items) {
                const std::string publicName =
                    item.alias.empty() ? item.name : item.alias;
                const auto* binding = findBinding(publicName);
                addItem(item.span.line, item.span.column,
                        publicName,
                        binding ? binding->documentation
                                : std::nullopt,
                        binding ? binding->compat
                                : claw::frontend::compat::
                                      CompatMetadata{},
                        binding ? binding->exportedMethodDocs
                                : noMethods);
            }
            continue;
        }
        // Whole-module re-export (`share import src.api as
        // api`): every share item of that module is public
        // API, rendered under its own name in name order (the
        // export summary is a map; name order keeps the output
        // deterministic).
        std::string publicName = imp.alias;
        if (publicName.empty()) {
            const size_t dot = imp.modulePath.rfind('.');
            publicName = dot == std::string::npos
                             ? imp.modulePath
                             : imp.modulePath.substr(dot + 1);
        }
        const auto* binding = findBinding(publicName);
        if (binding && binding->moduleInfo) {
            std::vector<std::string> names;
            for (const auto& [name, item] :
                 binding->moduleInfo->exportedItems) {
                (void)item;
                names.push_back(name);
            }
            std::sort(names.begin(), names.end());
            for (const auto& name : names) {
                const auto& exported =
                    binding->moduleInfo->exportedItems.at(name);
                addItem(imp.span.line, imp.span.column, name,
                        exported.documentation, exported.compat,
                        exported.exportedMethodDocs);
            }
        } else if (binding) {
            // Direct-item re-export (`share import dep.name`).
            addItem(imp.span.line, imp.span.column, publicName,
                    binding->documentation, binding->compat,
                    binding->exportedMethodDocs);
        }
    }

    std::stable_sort(blocks.begin(), blocks.end(),
                     [](const Block& a, const Block& b) {
                         if (a.line != b.line) return a.line < b.line;
                         if (a.column != b.column)
                             return a.column < b.column;
                         return a.sequence < b.sequence;
                     });
    std::ostringstream output;
    bool wroteItem = false;
    for (const auto& block : blocks) {
        if (wroteItem) {
            output << '\n';
        }
        output << block.text;
        wroteItem = true;
    }
    result.markdown = output.str();
    return result;
}

} // namespace driver_detail

} // namespace claw::driver
