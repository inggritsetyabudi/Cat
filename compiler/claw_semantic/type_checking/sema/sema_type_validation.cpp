#include "claw_semantic/type_checking/sema/sema_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <unordered_set>

namespace claw::frontend {

using namespace sema_detail;

bool SemanticAnalyzer::typeContainsBorrowedStorage(const ResolvedType& type) const {
    if (type.isView() || !type.scopeName.empty() || !type.viewScope.empty()) {
        return true;
    }

    const std::string base = canonicalTypeName(type.name);
    if (base == "Span") {
        return true;
    }
    if (base == "Fn") {
        // A closure signature is not stored storage: `fn(Str) ->
        // Str` parameters and result are views passed at call
        // time, while the stored value is the owned fat pointer.
        // A borrow-capture closure is a view Fn, caught above.
        // Without this, a shape could not store a Str-signature
        // closure field at all.
        return false;
    }

    for (const auto& param : type.params) {
        if (typeContainsBorrowedStorage(param)) {
            return true;
        }
    }
    return false;
}

bool SemanticAnalyzer::typeStoresBorrowedCarrier(const ResolvedType& type) const {
    // An Unknown type was already diagnosed where it was
    // spelled (for example `Map[Str, Int32]` rejected by the
    // type catalog); reporting the carrier again at the
    // binding/assignment/return is a cascade, not a second
    // root error (integration batch 28).
    if (type.isUnknown()) {
        return false;
    }
    if (type.isView() || type.name == "Span" ||
        isBorrowedStrMaybeType(type) || isBorrowedSpanMaybeType(type) ||
        isBorrowedArenaResultType(type) || type.name == "Fn") {
        return false;
    }
    // A named-scope view (`Name[s]`, `ref[s] Str`) carries its
    // own statically checked scope, so nesting it in a generic
    // shape stays tracked; only an unscoped borrow nested in
    // another constructor loses its owner.
    const auto containsUnscopedBorrow =
        [](const auto& self, const ResolvedType& candidate) -> bool {
        if (candidate.isView()) {
            return candidate.viewScope.empty();
        }
        if (candidate.name == "Span") {
            return candidate.scopeName.empty();
        }
        if (candidate.name == "Fn") {
            return false;
        }
        return std::any_of(
            candidate.params.begin(), candidate.params.end(),
            [&](const ResolvedType& param) { return self(self, param); });
    };
    for (const auto& param : type.params) {
        if (containsUnscopedBorrow(containsUnscopedBorrow, param)) {
            return true;
        }
    }
    return false;
}

bool SemanticAnalyzer::typeUsesOnlyNamedScope(const ResolvedType& type, std::string_view scopeName) const {
    if (type.isView()) {
        if (type.viewScope.empty() || type.viewScope != scopeName) {
            return false;
        }
    }
    if (!type.scopeName.empty()) {
        if (type.scopeName != scopeName) {
            return false;
        }
    }

    const std::string base = canonicalTypeName(type.name);
    if (base == "Span" && !type.isView()) {
        return false;
    }

    for (const auto& param : type.params) {
        if (typeContainsBorrowedStorage(param) && !typeUsesOnlyNamedScope(param, scopeName)) {
            return false;
        }
    }
    return true;
}

bool SemanticAnalyzer::typeContainsScopeName(const ResolvedType& type) const {
    if (!type.scopeName.empty() || !type.viewScope.empty()) {
        return true;
    }
    for (const auto& param : type.params) {
        if (typeContainsScopeName(param)) {
            return true;
        }
    }
    return false;
}

bool SemanticAnalyzer::typeIsMustUse(const ResolvedType& type) const {
    const std::string base = canonicalTypeName(type.name);
    return base == "Result" || base == "Maybe";
}

bool SemanticAnalyzer::isImplicitTailExpr(const ExprStmt* stmt) const {
    return stmt && stmt == implicitTailExpr;
}

bool SemanticAnalyzer::isNamedScopeActive(std::string_view scopeName) const {
    return std::find(activeNamedScopes.begin(), activeNamedScopes.end(), scopeName) != activeNamedScopes.end();
}

bool SemanticAnalyzer::symbolCanStoreNamedScope(const Symbol& symbol, std::string_view scopeName) const {
    return std::find(symbol.declaredNamedScopes.begin(), symbol.declaredNamedScopes.end(), scopeName) != symbol.declaredNamedScopes.end();
}

ResolvedType SemanticAnalyzer::bindFormalScopeName(
    const ResolvedType& type,
    std::string_view formalScope,
    std::string_view actualScope) const {
    ResolvedType bound = type;
    if (!formalScope.empty() && bound.scopeName == formalScope) {
        bound.scopeName = std::string(actualScope);
    } else if (actualScope.empty() && bound.scopeName == formalScope) {
        bound.scopeName.clear();
    }
    if (!formalScope.empty() && bound.viewScope == formalScope) {
        bound.viewScope = std::string(actualScope);
    } else if (actualScope.empty() && bound.viewScope == formalScope) {
        bound.viewScope.clear();
    }
    bound.params.clear();
    for (const auto& param : type.params) {
        bound.params.push_back(bindFormalScopeName(param, formalScope, actualScope));
    }
    return bound;
}

bool SemanticAnalyzer::bindSignatureScopes(
    const ResolvedType& expected,
    const ResolvedType& actual,
    const FunctionSignature& signature,
    std::unordered_map<std::string, std::string>& bindings,
    const AstNode* node) {
    auto bindOne = [&](const std::string& formal, const std::string& concrete) {
        if (formal.empty() || std::find(signature.scopeParams.begin(), signature.scopeParams.end(), formal) == signature.scopeParams.end()) {
            return true;
        }
        if (concrete.empty()) {
            reportError(node, "The argument for scope name '" + formal + "' must be a value tied to that scope.", "CAT0114");
            return false;
        }
        const auto existing = bindings.find(formal);
        if (existing != bindings.end() && existing->second != concrete) {
            reportError(
                node,
                "scope name '" + formal + "' refers to two different scopes here ('" + existing->second + "' and '" + concrete + "').", "CAT0114");
            return false;
        }
        if (!isNamedScopeActive(concrete)) {
            reportError(node, "Scope '" + concrete + "' used for scope name '" + formal + "' is not active here.", "CAT0114");
            return false;
        }
        bindings[formal] = concrete;
        return true;
    };

    bool valid = bindOne(expected.scopeName, actual.scopeName);
    valid = bindOne(expected.viewScope, actual.viewScope) && valid;
    const size_t count = std::min(expected.params.size(), actual.params.size());
    for (size_t i = 0; i < count; ++i) {
        valid = bindSignatureScopes(expected.params[i], actual.params[i], signature, bindings, node) && valid;
    }
    return valid;
}

ResolvedType SemanticAnalyzer::instantiateSignatureType(
    const ResolvedType& type,
    const std::unordered_map<std::string, std::string>& bindings) const {
    ResolvedType instantiated = type;
    const auto scopeName = bindings.find(instantiated.scopeName);
    if (scopeName != bindings.end()) {
        instantiated.scopeName = scopeName->second;
    }
    const auto viewScope = bindings.find(instantiated.viewScope);
    if (viewScope != bindings.end()) {
        instantiated.viewScope = viewScope->second;
    }
    instantiated.params.clear();
    for (const auto& param : type.params) {
        instantiated.params.push_back(instantiateSignatureType(param, bindings));
    }
    return instantiated;
}

void SemanticAnalyzer::enterSemanticScope() {
    scopes.enterScope();
    ++lexicalScopeDepth;
}

void SemanticAnalyzer::exitSemanticScope() {
    if (lexicalScopeDepth > 0) {
        --lexicalScopeDepth;
    }
    scopes.exitScope();
}

bool SemanticAnalyzer::enterNamedBorrowScope(const std::string& name, const SourceSpan& span, bool isFormalParameter) {
    if (lookupNamedBorrowScope(name)) {
        reportError(span, "Borrow scope '" + name + "' is already active. Choose a different scope name.", "CAT0114");
        return false;
    }

    namedBorrowScopes.push_back(NamedBorrowScope{name, span, lexicalScopeDepth, isFormalParameter});
    return true;
}

void SemanticAnalyzer::exitNamedBorrowScope() {
    if (!namedBorrowScopes.empty()) {
        namedBorrowScopes.pop_back();
    }
}

const NamedBorrowScope* SemanticAnalyzer::lookupNamedBorrowScope(const std::string& name) const {
    for (auto it = namedBorrowScopes.rbegin(); it != namedBorrowScopes.rend(); ++it) {
        if (it->name == name) {
            return &*it;
        }
    }
    return nullptr;
}

bool SemanticAnalyzer::validateScopedViewType(const ResolvedType& type, const AstNode* node, std::string_view context) {
    if (!type.isView() || type.viewScope.empty()) {
        return true;
    }

    if (type.viewKind != "ref") {
        reportError(node, "Scoped views are written `ref[s]`, not `" + type.describeDiagnostic() + "`.", "CAT0114");
        return false;
    }

    if (!lookupNamedBorrowScope(type.viewScope)) {
        reportError(
            node,
            "Scoped view `" + type.describeDiagnostic() + "` is only valid inside `scope " + type.viewScope +
                " { ... }` for " + std::string(context) + ".", "CAT0114");
        return false;
    }

    return true;
}

bool SemanticAnalyzer::validateAnchorPayloadType(const ResolvedType& type, const AstNode* node, std::string_view context) {
    std::unordered_set<std::string> visitedTypes;
    // Growing generic recursion (`shape S[T] { x: Vec[S[Vec[T]]] }`)
    // unfolds to a new instantiation at every level, so the visited
    // set alone never closes it. Bound nominal expansion depth like
    // the layout computer does; past the bound the type is a legal
    // recursive-through-indirection type (a direct cycle is already
    // named by layout validation), so stop instead of hanging.
    auto validateNested = [&](const auto& self, const ResolvedType& current, bool insideAnchorPayload, int depth) -> bool {
        if (current.isUnknown()) {
            return true;
        }
        if (canonicalTypeName(current.name) == "Anchor") {
            if (insideAnchorPayload) {
                reportError(node, "`" + type.describeDiagnostic() + "` is unsupported because an Anchor payload cannot contain another Anchor (found nested type `" + current.describeDiagnostic() + "`); dropping the outer Anchor only frees its own storage. Recursive payload destruction is not supported.", "CAT0111");
                return false;
            }
            if (current.params.size() != 1) {
                reportError(node, "Anchor[T] requires exactly one payload type.", "CAT0111");
                return false;
            }
            return self(self, current.params.front(), true, depth);
        }
        if (insideAnchorPayload) {
            if (current.isOpaqueExternal()) {
                reportError(node, "`" + type.describeDiagnostic() + "` cannot be used in " + std::string(context) +
                    " because Anchor[T] requires a concrete owned payload, not an opaque external value.", "CAT0111");
                return false;
            }
            if (current.isView()) {
                reportError(node, "`" + type.describeDiagnostic() + "` cannot be used in " + std::string(context) +
                    " because Anchor[T] requires an owned payload. Store an owned value instead of `" + current.describeDiagnostic() + "`.", "CAT0111");
                return false;
            }
            if (!current.scopeName.empty() || !current.viewScope.empty()) {
                const std::string scopeName = !current.scopeName.empty() ? current.scopeName : current.viewScope;
                reportError(node, "`" + type.describeDiagnostic() + "` cannot be used in " + std::string(context) +
                    " because Anchor[T] cannot hold scoped type `" + current.describeDiagnostic() +
                    "` tied to `scope " + scopeName + "`.", "CAT0114");
                return false;
            }
            if (canonicalTypeName(current.name) == "Span") {
                reportError(node, "`" + type.describeDiagnostic() + "` cannot be used in " + std::string(context) +
                    " because Anchor[T] cannot hold Span[T]. Keep the Span borrow local or store the owned collection instead.", "CAT0114");
                return false;
            }
            if (isRawAddressType(current)) {
                reportError(node, "`" + type.describeDiagnostic() + "` cannot be used in " + std::string(context) +
                    " because Anchor[T] cannot hold raw address types.", "CAT0115");
                return false;
            }
        }

        const std::string visitKey = current.nominalIdentity + "|" + current.describeDiagnostic() +
            (insideAnchorPayload ? "|anchor-payload" : "|ordinary-type");
        if (!visitedTypes.insert(visitKey).second) {
            return true;
        }

        for (const auto& param : current.params) {
            if (!self(self, param, insideAnchorPayload, depth)) {
                return false;
            }
        }

        if (depth >= 128) {
            return true;
        }
        if (const ShapeInfo* shape = lookupShapeForType(current)) {
            const auto bindings = buildTypeBindings(shape->typeParams, current.params);
            for (const auto& fieldName : shape->fieldOrder) {
                const auto fieldIt = shape->fields.find(fieldName);
                if (fieldIt == shape->fields.end()) {
                    continue;
                }
                const ResolvedType fieldType = substituteType(fieldIt->second, bindings);
                if (!self(self, fieldType, insideAnchorPayload, depth + 1)) {
                    return false;
                }
            }
        }

        if (const ChoiceInfo* choice = lookupChoiceForType(current)) {
            const auto bindings = buildTypeBindings(choice->typeParams, current.params);
            for (const auto& variantName : choice->variantOrder) {
                const auto variantIt = choice->variants.find(variantName);
                if (variantIt == choice->variants.end()) {
                    continue;
                }
                for (const auto& payloadType : variantIt->second.payloadTypes) {
                    const ResolvedType specializedPayload = substituteType(payloadType, bindings);
                    if (!self(self, specializedPayload, insideAnchorPayload, depth + 1)) {
                        return false;
                    }
                }
            }
        }

        return true;
    };

    return validateNested(validateNested, type, false, 0);
}

// Arena final payload rule: T must be owned with no borrowed
// storage anywhere inside it, recursively. String, Anchor[...],
// collections over valid payloads, nested Arena[...] and Id[...]
// (including Id[T] itself, for self-referential and cyclic payloads)
// are valid, as is Unit (a full value since PRD section 22 point
// 12) and an owned `fn(A) -> R` closure value (point 10: the
// annotated signature type is owned, its parameters/result are
// call-time views rather than stored storage, and a borrow-
// capture closure carries View category, rejected above);
// ref/ref mut/Span/Str are not. A
// normal shape or choice can never store a borrowed field, so borrow
// can only enter through the payload spelling itself or a generic
// instantiation such as Box[Str], which the expansion below catches.
bool SemanticAnalyzer::validateArenaPayloadType(const ResolvedType& type, const AstNode* node) {
    std::unordered_set<std::string> visitedTypes;
    auto reject = [&](const ResolvedType& current) {
        const std::string base = canonicalTypeName(current.name);
        const auto display = [](const ResolvedType& shown) {
            return shown.name == "Str" ? std::string("Str") : shown.describeDiagnostic();
        };
        const std::string message = base == "Float128"
            ? "`Float128` cannot be an arena payload in `" + display(type) +
                  "` yet; `Float128` is staged, so store `Float64` or an integer type for now."
            : "arena payloads must be owned and cannot borrow (`" + display(current) +
                  "` in `" + display(type) +
                  "`); use `String` for owned text or `Id[...]` to link payloads";
        // The same payload is often spelled twice (annotation and
        // constructor); report it once.
        for (const auto& diagnostic : diagnostics) {
            if (diagnostic.message == message) {
                return false;
            }
        }
        reportError(node, message, "CAT0114");
        return false;
    };
    // Depth-bounded nominal expansion, as in
    // validateAnchorPayloadType: growing generic recursion through
    // an indirection is legal and must not unfold forever.
    auto validate = [&](const auto& self, const ResolvedType& current, int depth) -> bool {
        if (current.isUnknown() || current.isGeneric) {
            return true; // an earlier diagnostic, or a generic parameter
        }
        if (current.isOpaqueExternal() || current.isView() ||
            !current.scopeName.empty() || !current.viewScope.empty()) {
            return reject(current);
        }
        const std::string base = canonicalTypeName(current.name);
        static const std::unordered_set<std::string> validLeaves = {
            "Bool", "Char", "Int8", "UInt8", "Int16", "UInt16", "Int32", "UInt32",
            "Int64", "UInt64", "Int128", "UInt128", "USize", "Float32", "Float64",
            "String", "ArenaError", "CStrError", "Unit"};
        if (validLeaves.contains(base) && current.params.empty()) {
            return true;
        }
        if (base == "Fn") {
            // Owned closure value; do not recurse into the
            // signature, whose Str/ref parameters are not stored.
            // A view Fn (borrow capture, `ref fn(...)`) was
            // rejected by the isView check above.
            return true;
        }
        if (base == "Float128" || base == "Str" || base == "Span" ||
            base == "CStr" || base == "OwnedCStr" || isRawAddressTypeName(base)) {
            return reject(current);
        }
        if ((base == "Array" || base == "Pool") && current.params.size() == 2) {
            // The second argument is a compile-time count, not a type.
            return self(self, current.params.front(), depth);
        }
        if (base == "Tuple" || base == "Maybe" || base == "Result" ||
            base == "Vec" || base == "Map" || base == "Set" || base == "Queue" ||
            base == "Range" || base == "Anchor" || base == "Arena" || base == "Id") {
            // Pool[T, N] is handled above; Arena[T] is a heap
            // indirection, so its payload recursion is safe here.
            return std::all_of(current.params.begin(), current.params.end(),
                               [&](const ResolvedType& param) { return self(self, param, depth); });
        }
        const std::string visitKey = current.nominalIdentity + "|" + current.describeDiagnostic();
        if (!visitedTypes.insert(visitKey).second) {
            return true; // self-referential payload through Id[T]
        }
        if (depth >= 128) {
            return true;
        }
        if (const ShapeInfo* shape = lookupShapeForType(current)) {
            if (shape->isViewShape) {
                return reject(current);
            }
            const auto bindings = buildTypeBindings(shape->typeParams, current.params);
            for (const auto& fieldName : shape->fieldOrder) {
                const auto fieldIt = shape->fields.find(fieldName);
                if (fieldIt == shape->fields.end()) {
                    continue;
                }
                if (!self(self, substituteType(fieldIt->second, bindings), depth + 1)) {
                    return false;
                }
            }
            return true;
        }
        if (const ChoiceInfo* choice = lookupChoiceForType(current)) {
            const auto bindings = buildTypeBindings(choice->typeParams, current.params);
            for (const auto& variantName : choice->variantOrder) {
                const auto variantIt = choice->variants.find(variantName);
                if (variantIt == choice->variants.end()) {
                    continue;
                }
                for (const auto& payloadType : variantIt->second.payloadTypes) {
                    if (!self(self, substituteType(payloadType, bindings), depth + 1)) {
                        return false;
                    }
                }
            }
            return true;
        }
        // A named shape/choice whose declaration is not registered
        // yet (self-referential field) or not imported: its own
        // declaration was validated for borrowed fields, so do not
        // reject the payload for being unexpandable here.
        return true;
    };
    return validate(validate, type, 0);
}

// Every Arena[T]/Pool[T, N]/Id[T] spelled in a type position
// validates its payload there, so `Arena[Str]` / `Pool[Str, 2]` are
// rejected at the annotation, not only at alloc. Nested spellings
// (Maybe[Id[Str]], Arena[Arena[Str]]) are found by walking type
// arguments; a Pool capacity argument is a count, not a type, and is
// skipped by the walk below.
bool SemanticAnalyzer::validateArenaTypesInType(const ResolvedType& type, const AstNode* node) {
    bool valid = true;
    if (((type.name == "Arena" || type.name == "Id") && type.params.size() == 1) ||
        (type.name == "Pool" && type.params.size() == 2)) {
        valid = validateArenaPayloadType(type.params.front(), node) && valid;
    }
    if (type.name == "Pool" && type.params.size() == 2) {
        return validateArenaTypesInType(type.params.front(), node) && valid;
    }
    for (const auto& param : type.params) {
        valid = validateArenaTypesInType(param, node) && valid;
    }
    return valid;
}

// Array[T, N] byte-size guard, semantic layer. The type catalog
// already rejects overflow for builtin and nested elements while
// resolving the spelling (and marks that Array Unknown, which this
// walk skips); element types whose layout needs the declaration
// table -- shapes, choices, Maybe/Result -- only resolve here,
// against the full analysis. Called at every type spelling
// (resolveTypeNode) and again from validateNamedLayouts for
// signatures and fields resolved before their element shape was
// registered; each distinct overflowing Array type reports once,
// so the second pass never duplicates the first.
bool SemanticAnalyzer::validateArrayLayoutSizesInType(
    const ResolvedType& type, const SourceSpan& span) {
    if (type.name == "Array" && type.params.size() == 2) {
        // The length argument is a count, not a type: walk only
        // the element (a nested Array element checks itself).
        bool reported = validateArrayLayoutSizesInType(type.params.front(), span);
        if (type.isUnknown()) {
            return reported;
        }
        unsigned long long length = 0;
        const std::string& lengthText = type.params[1].name;
        const auto parsed = std::from_chars(
            lengthText.data(), lengthText.data() + lengthText.size(), length);
        if (parsed.ec != std::errc{} ||
            parsed.ptr != lengthText.data() + lengthText.size() || length == 0) {
            return reported;
        }
        const auto stride = fixedArrayElementStrideBytes(
            type.params.front(), analysisResult, target);
        if (!stride.has_value() ||
            fixedArrayByteSize(static_cast<size_t>(length), *stride, target)
                .has_value()) {
            return reported;
        }
        // Overflow found counts even when this exact type was
        // already reported at an earlier spelling, so callers
        // suppressing a generic layout error stay suppressed.
        reported = true;
        if (reportedArrayLayoutOverflows.insert(type.describeQualified()).second) {
            reportError(
                span,
                fixedArrayOverflowDiagnostic(
                    type, static_cast<size_t>(length), *stride), "CAT0107");
        }
        return reported;
    }
    if (type.name == "Pool" && type.params.size() == 2) {
        return validateArrayLayoutSizesInType(type.params.front(), span);
    }
    bool reported = false;
    for (const auto& param : type.params) {
        reported = validateArrayLayoutSizesInType(param, span) || reported;
    }
    return reported;
}
std::optional<std::vector<const Symbol*>>
SemanticAnalyzer::resolveBorrowSourceSymbols(const Expr* expr) const {
    if (!expr) {
        return std::nullopt;
    }
    if (dynamic_cast<const StringExpr*>(expr)) {
        return std::vector<const Symbol*>{}; // static: no owner
    }
    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        if (ident->name == "None") {
            const auto ctor = analysisResult.choiceConstructors.find(expr);
            if (ctor != analysisResult.choiceConstructors.end() &&
                typeCarriesBorrow(ctor->second.resultType)) {
                return std::vector<const Symbol*>{};
            }
        }
        const auto sym = lookupSymbol(ident->name);
        if (sym && sym->kind == SymbolKind::Variable) {
            if (sym->isStatic) {
                return std::vector<const Symbol*>{};
            }
            return std::vector<const Symbol*>{sym.get()};
        }
        return std::nullopt;
    }
    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        return resolveBorrowSourceSymbols(member->object.get());
    }
    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        return resolveBorrowSourceSymbols(index->object.get());
    }
    if (auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        return resolveBorrowSourceSymbols(borrow->target.get());
    }
    const auto branchTail = [](const BlockStmt* block) -> const Expr* {
        if (!block || block->statements.empty()) return nullptr;
        const auto* stmt =
            dynamic_cast<const ExprStmt*>(block->statements.back().get());
        return stmt ? stmt->expr.get() : nullptr;
    };
    const auto joinBranches =
        [&](const std::vector<const Expr*>& tails)
        -> std::optional<std::vector<const Symbol*>> {
        std::vector<const Symbol*> joined;
        for (const Expr* tail : tails) {
            const auto branch = resolveBorrowSourceSymbols(tail);
            if (!branch.has_value()) {
                return std::nullopt;
            }
            for (const Symbol* symbol : *branch) {
                if (std::find(joined.begin(), joined.end(), symbol) ==
                    joined.end()) {
                    joined.push_back(symbol);
                }
            }
        }
        return joined;
    };
    if (auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        return joinBranches({branchTail(ifExpr->thenBlock.get()),
                             branchTail(ifExpr->elseBlock.get())});
    }
    if (auto* pickExpr = dynamic_cast<const PickExpr*>(expr)) {
        std::vector<const Expr*> tails;
        for (const auto& branch : pickExpr->branches) {
            tails.push_back(branchTail(branch.body.get()));
        }
        return tails.empty() ? std::nullopt : joinBranches(tails);
    }
    if (auto* call = dynamic_cast<const CallExpr*>(expr)) {
        const auto ctor = analysisResult.choiceConstructors.find(expr);
        if (ctor != analysisResult.choiceConstructors.end() &&
            typeCarriesBorrow(ctor->second.resultType)) {
            if ((ctor->second.variantName == "Some" ||
                 ctor->second.variantName == "Ok") &&
                call->args.size() == 1) {
                return resolveBorrowSourceSymbols(
                    call->args.front().get());
            }
            if (ctor->second.variantName == "Fail" ||
                ctor->second.variantName == "None") {
                return std::vector<const Symbol*>{};
            }
            return std::nullopt;
        }
        auto methodSignature = lookupMethodSignature(call->callee.get());
        const FunctionSignature* signature =
            methodSignature.has_value()
                ? &methodSignature->function
                : lookupCallableSignature(call->callee.get());
        const auto* member =
            dynamic_cast<const MemberExpr*>(call->callee.get());
        if (methodSignature.has_value()) {
            if (methodSignature->viewReturnFromReceiver) {
                return member ? resolveBorrowSourceSymbols(
                                    member->object.get())
                              : std::nullopt;
            }
            if (methodSignature->viewReturnSourceArg.has_value()) {
                const size_t sourceIndex =
                    *methodSignature->viewReturnSourceArg;
                return sourceIndex < call->args.size()
                    ? resolveBorrowSourceSymbols(
                          call->args[sourceIndex].get())
                    : std::nullopt;
            }
        }
        if (signature && typeCarriesBorrow(signature->returnType) &&
            signature->hasViewReturnSourceSummary()) {
            // Every source in the return may-set must be a
            // valid scoped root, not only the first.
            std::vector<const Expr*> sourceExprs;
            const bool methodReceiver =
                methodSignature.has_value() &&
                signature->receiverType.has_value();
            for (const size_t source : signature->viewReturnSources()) {
                if (methodReceiver && source == 0 && member) {
                    sourceExprs.push_back(member->object.get());
                } else {
                    const size_t argIndex =
                        methodReceiver ? source - 1 : source;
                    if (argIndex >= call->args.size()) {
                        return std::nullopt;
                    }
                    sourceExprs.push_back(call->args[argIndex].get());
                }
            }
            return joinBranches(sourceExprs);
        }
        if (signature && typeContainsScopeName(signature->returnType) &&
            signature->scopeReturnSourceParam.has_value() &&
            *signature->scopeReturnSourceParam < call->args.size()) {
            return resolveBorrowSourceSymbols(
                call->args[*signature->scopeReturnSourceParam].get());
        }
    }
    return std::nullopt;
}

bool SemanticAnalyzer::validateScopedBorrowSource(
    const Expr* expr,
    const ResolvedType& targetType,
    const AstNode* node,
    std::string_view context) {
    if (!targetType.isView() || targetType.viewScope.empty()) {
        return true;
    }

    const auto* namedScope = lookupNamedBorrowScope(targetType.viewScope);
    if (!namedScope) {
        reportError(
            node,
            "Scoped view `" + targetType.describeDiagnostic() + "` is only valid inside `scope " + targetType.viewScope +
                " { ... }` for " + std::string(context) + ".", "CAT0114");
        return false;
    }

    const auto sourceSymbols = resolveBorrowSourceSymbols(expr);
    if (!sourceSymbols.has_value() || sourceSymbols->empty()) {
        reportError(
            node,
            "Scoped view `" + targetType.describeDiagnostic() +
                "` must come from a named value that exists for the whole scope. Hint: borrow a binding declared outside the scope instead.", "CAT0114");
        return false;
    }

    for (const Symbol* sourceSymbol : *sourceSymbols) {
        if (sourceSymbol->lexicalDepth > namedScope->lexicalDepth) {
            reportError(
                node,
                "Source value for `" + targetType.describeDiagnostic() + "` is declared inside `scope " +
                    targetType.viewScope + "`, so it is destroyed before that scope ends. Hint: move the source binding outside the inner block, or keep the ref in a shorter scope.", "CAT0114");
            return false;
        }

        if (namedScope->isFormalParameter) {
            std::vector<std::string> sourceScopes;
            collectNamedScopeNames(sourceSymbol->type, sourceScopes);
            if (std::find(sourceScopes.begin(), sourceScopes.end(), targetType.viewScope) == sourceScopes.end()) {
                reportError(
                    node,
                    "Source value for `" + targetType.describeDiagnostic() + "` does not belong to scope '" +
                        targetType.viewScope + "'. Borrow from a parameter that uses the same scope name.", "CAT0114");
                return false;
            }
        }

        if (sourceSymbol->type.isView() && !sourceSymbol->type.viewScope.empty() &&
            sourceSymbol->type.viewScope != targetType.viewScope) {
            reportError(
                node,
                "Cannot rebind `" + sourceSymbol->type.describeDiagnostic() + "` into `" + targetType.describeDiagnostic() +
                    "`. Scoped refs must stay in the same named scope.", "CAT0114");
            return false;
        }

    }
    return true;
}

} // namespace claw::frontend
