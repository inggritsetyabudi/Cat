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

// Choice payload patterns by spelling and nominal
// identity, so a return that may hold a closure inside
// a choice payload is recognized as claim-carrying.
struct BorrowChoiceInfo {
    std::vector<std::string> typeParams;
    std::vector<std::vector<ResolvedType>> variants;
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
    // Contract-only `-> ref mut Span[T]` spelling
    // (2026-12-27, option A): returnPattern is the
    // plain Span the caller receives, and this flag
    // is the writable proof dispatch carries.
    bool contractRefMutSpanReturn = false;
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
    // Declared type pattern of each static, so a
    // `pool.take()` binding patterns as the Pool it
    // claims and element reads stay proven plain.
    std::unordered_map<std::string, ResolvedType> staticPatterns;
    BorrowSiblingRegistry methods;
    BorrowSiblingRegistry functions;
    std::unordered_map<std::string, BorrowShapeInfo> shapes;
    std::unordered_map<std::string, BorrowChoiceInfo> choices;
    std::unordered_map<std::string, std::string> typeIdentities;
    std::unordered_map<std::string, BorrowContract> contracts;
    std::unordered_map<std::string, FunctionSignature>
        importedFunctions;
    std::vector<FunctionSignature> importedMethods;
    std::unordered_map<
        std::string,
        std::unordered_map<std::string, FunctionSignature>>
        moduleFunctions;
    // Nested claim summaries and claim effects of every
    // sibling declaration, derived once by a
    // deterministic least fixpoint over the defining
    // bodies (workspace_borrow_provenance.cpp) and
    // copied into each exported signature, so an
    // imported maker stamps its claim root exactly as
    // a local maker does. Mutable: the walk context is
    // otherwise read-only while summaries derive.
    mutable bool claimSummariesComputed = false;
    mutable bool claimSummariesComputing = false;
    mutable std::unordered_map<const FnDecl*, FnClaimSummary>
        claimSummariesByDecl;
    mutable std::unordered_map<const FnDecl*, ClaimEffectSummary>
        claimEffectsByDecl;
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

// True when a type pattern may hold a closure anywhere
// inside it (a shape field, a choice payload, a type
// parameter), following the walk context's shapes and
// choices. An exported return of such a type carries
// its nested claim summary in the signature.
bool patternMayHoldFn(const ResolvedType& pattern,
                      const BorrowWalkContext& context);

// Installed-layout homes (ratified 2026-12-31): $CLAW_HOME or
// ~/.claw for everything claw, $PAW_HOME or ~/.paw for
// everything Paw. Read-only lookups; nothing is created.
std::filesystem::path clawHomeDir();
std::filesystem::path pawHomeDir();

// A path as UTF-8 text on every OS: map keys and
// package diagnostics alike.
// path::string() is the native encoding -- the ANSI
// codepage on Windows -- so two roots differing only
// outside that codepage would share one key and read as
// one package. Identity keys are exact or they are wrong.
inline std::string pathText(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return std::string(utf8.begin(), utf8.end());
}

// A manifest path spelling (UTF-8 text from claw.toml) as a
// filesystem path. Constructing path from the narrow string
// decodes it through the ANSI codepage on Windows; the
// u8string form is exact on every OS.
// A relative path in POSIX '/' form, UTF-8: the canonical
// checksum spelling. generic_string() is ANSI-encoded on
// Windows, which would hash one package two ways.
inline std::string genericUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.generic_u8string();
    return std::string(utf8.begin(), utf8.end());
}

inline std::filesystem::path pathFromUtf8(const std::string& text) {
    return std::filesystem::path(
        std::u8string(text.begin(), text.end()));
}

} // namespace workspace_detail

} // namespace claw::workspace
