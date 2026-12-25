#pragma once

// Helper internal workspace, dipakai bersama file workspace/*.cpp.
#include "claw_driver/workspace/workspace.h"

#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace claw::frontend {
struct FnDecl;
}

namespace claw::workspace {

using namespace claw::frontend;

namespace workspace_detail {

ResolvedType makePlainResolvedType(const std::string& name);

bool hasLowercaseInitial(const std::string& name);

bool hasUppercaseInitial(const std::string& name);

TypeCatalog buildExportTypeCatalog(const LoadedUnit& unit);

void attachDiagnosticPath(std::vector<Diagnostic>* diagnostics, const std::filesystem::path& path);

// Sibling callables of one defining module, for the export
// summary's borrow-provenance body walk. Methods are keyed
// `ImplType.method`: a same-named method on another type is a
// different callable and must never prove a call site. Each
// sibling carries its declaration patterns (type parameters,
// bounds, receiver/parameter/return types) so the walk can
// record a symbolic return equation term naming it by
// identity, with the call's type arguments as patterns over
// the enclosing declaration -- the importer re-evaluates the
// equation at its instantiation and narrows the may-set to
// the subset the resolved implementations return.
struct BorrowSibling {
    const FnDecl* fn = nullptr;
    std::string implType;
    std::string identity;
    std::vector<std::string> typeParams;
    std::vector<BoundInfo> bounds;
    std::optional<ResolvedType> receiverPattern;
    std::vector<ResolvedType> paramPatterns;
    ResolvedType returnPattern;
    std::string contractName;
    std::string contractIdentity;
    std::vector<ResolvedType> contractArgs;
};
using BorrowSiblingRegistry =
    std::unordered_map<std::string, std::vector<BorrowSibling>>;

// Shape field patterns by spelling and by nominal identity,
// so a field read knows its full type (`self.inner` is
// `Box[T]`, not just a head) for dispatch resolution.
struct BorrowShapeInfo {
    std::vector<std::string> typeParams;
    std::unordered_map<std::string, ResolvedType> fields;
    std::string nominalIdentity;
};

// One contract's method patterns, for recording a bound
// dispatch term: the contract identity and arguments decide
// which implementation the importer resolves, never the
// method spelling alone.
struct BorrowContractMethod {
    bool hasSelf = false;
    std::vector<ResolvedType> paramPatterns;
    ResolvedType returnPattern;
};
struct BorrowContract {
    std::string name;
    std::string identity;
    std::vector<std::string> typeParams;
    std::unordered_map<std::string, BorrowContractMethod> methods;
};

// Everything the provenance walk may resolve syntactically
// in one defining module: its own siblings and shapes, the
// contracts its bounds name, and the imported callables its
// bodies may forward to (whose equations travel in their
// signatures). Anything outside this context stays
// conservative; the walk never guesses a source.
struct BorrowWalkContext {
    std::string moduleName;
    std::unordered_set<std::string> statics;
    // Statics whose type is `Pool`: naming one in a view or
    // calling `take()` on it exclusively claims the root,
    // unlike a shared scalar/text static.
    std::unordered_set<std::string> staticPools;
    BorrowSiblingRegistry methods;
    BorrowSiblingRegistry functions;
    std::unordered_map<std::string, BorrowShapeInfo> shapes;
    std::unordered_map<std::string, std::string> typeIdentities;
    std::unordered_map<std::string, BorrowContract> contracts;
    std::unordered_map<std::string, FunctionSignature>
        importedFunctions;
    std::vector<FunctionSignature> importedMethods;
    std::unordered_map<
        std::string,
        std::unordered_map<std::string, FunctionSignature>>
        moduleFunctions;
};

// Fills an exported signature's borrow-return source: proven
// exactly from the defining body when the walk can, otherwise
// the conservative signature derivation. The symbolic return
// equation (and the sibling equations it references) rides
// along whenever the walk could record one, so an importer
// can narrow per instantiation even when the collapsed set
// here must stay conservative.
void deriveExportedViewReturnSource(
    FunctionSignature& signature, const FnDecl* fn,
    const std::string& selfType,
    const BorrowWalkContext& context);

} // namespace workspace_detail

} // namespace claw::workspace
