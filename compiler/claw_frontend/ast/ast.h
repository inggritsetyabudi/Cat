#pragma once

#include <memory>
#include <cstdint>
#include <string>
#include <vector>
#include <optional>

#include "claw_frontend/compat/compat.h"
#include "claw_frontend/diagnostics/diagnostics.h"
#include "claw_frontend/lexer/lexer.h"

namespace claw::frontend {

struct AstNode {
    SourceSpan span;
    virtual ~AstNode() = default;
};

struct TypeNode : public AstNode {
    std::string name;
    bool isIntegerConst = false;
    std::string integerConstValue;
    bool isTuple = false;
    // `raw CStr` in a `foreign c` signature (PRD section 15/22.6):
    // the raw prefix is part of the foreign boundary spelling, not
    // a borrow view. Sema rejects it outside foreign signatures.
    bool isRawForeign = false;
    // Function type `fn(A, B) -> R` (PRD section 22 point 10):
    // name is "Fn", params are the parameter types, and
    // fnReturnType is the return type (Unit when omitted).
    bool isFnType = false;
    std::unique_ptr<TypeNode> fnReturnType;
    std::string viewKind;
    std::string scopeName;
    std::string viewScope;
    std::vector<std::unique_ptr<TypeNode>> params;
};

struct ImportItem {
    std::string name;
    std::string alias;
    // Spans of the item name and of the alias when written, so an
    // unused-import diagnostic points at the item, not at `import`.
    SourceSpan span;
    SourceSpan aliasSpan;
};

struct BlockStmt;

struct Expr : public AstNode {};

struct BoolExpr : public Expr {
    bool value = false;
};

struct IntExpr : public Expr {
    std::string value;
};

struct FloatExpr : public Expr {
    std::string value;
};

struct StringExpr : public Expr {
    std::string value;
};

struct CharExpr : public Expr {
    uint32_t value = 0;
};

struct TupleExpr : public Expr {
    std::vector<std::unique_ptr<Expr>> elements;
};

struct ArrayExpr : public Expr {
    std::vector<std::unique_ptr<Expr>> elements;
    // `vec[...]` (PRD section 2) shares the element list with the
    // fixed Array literal; sema gives it the owned Vec[T] type.
    bool isVec = false;
    // `set(...)` / `map{...}` (ratified design decision, 2026-12-24) share the same
    // element list so every walker visits the stored values: a
    // set literal stores its elements in order, a map literal
    // stores flattened key, value, key, value pairs. Sema gives
    // them the owned Set[T] / Map[K, V] types; duplicates keep
    // the first entry (set) or replace the value in place (map).
    bool isSet = false;
    bool isMap = false;
};

struct IdentExpr : public Expr {
    std::string name;
    std::string backendBindingKey;
};

struct BinaryExpr : public Expr {
    std::string op;
    std::unique_ptr<Expr> left;
    std::unique_ptr<Expr> right;
};

struct UnaryExpr : public Expr {
    std::string op;
    std::unique_ptr<Expr> operand;
    // `value as T` (op "as:<name>"): the full parsed target type.
    // Sema validates it is a plain numeric type; keeping the whole
    // TypeNode means a borrow view (`as ref Int64`) or type
    // arguments (`as Int64[Int32]`) are rejected by name instead of
    // being dropped silently down to the bare name.
    std::unique_ptr<TypeNode> castTarget;
};

struct CallExpr : public Expr {
    std::unique_ptr<Expr> callee;
    std::vector<std::unique_ptr<Expr>> args;
    // Explicit type arguments of a generic function call,
    // `print_all[Int32](xs)` (PRD section 22 point 1). Empty when
    // the type arguments are inferred from the call arguments.
    std::vector<std::unique_ptr<TypeNode>> typeArgs;
};

struct MemberExpr : public Expr {
    std::unique_ptr<Expr> object;
    std::string member;
    // Span of the member name token after '.', so an unknown
    // field/method diagnostic points at the member, not at the
    // receiver. Invalid on synthetic member expressions.
    SourceSpan memberSpan;
    // Type arguments of an associated call on a parameterized type,
    // `Box[Int32].default()` (PRD section 22 point 3). Empty for an
    // ordinary member access.
    std::vector<std::unique_ptr<TypeNode>> typeArgs;
};

struct IndexExpr : public Expr {
    std::unique_ptr<Expr> object;
    std::unique_ptr<Expr> index;
};

struct BorrowExpr : public Expr {
    bool isMutable = false;
    std::string scopeName;
    std::unique_ptr<Expr> target;
};

struct ShapeInitField {
    SourceSpan span;
    std::string name;
    std::unique_ptr<Expr> value;
};

// Closure (PRD section 22 point 10): `|x| x * 2` expression form and
// `|x, y| -> { ... }` block form. Captures borrow by default;
// `move |x| ...` takes ownership of captured values. Parameter
// types may be annotated or inferred from an expected fn type.
struct ClosureParam {
    SourceSpan span;
    std::string name;
    std::unique_ptr<TypeNode> type;
    std::string backendBindingKey;
};

// One captured outer variable, resolved by semantic analysis in
// first-use order. `type` is the IR spelling of the captured
// binding's type; `isMutated` records an assignment to the capture
// inside the body (only legal for a `move` capture of a `var`).
struct ClosureCapture {
    std::string name;
    std::string type;
    std::string bindingKey;
    bool isMutable = false;
    bool isMutated = false;
};

struct ClosureExpr : public Expr {
    bool isMove = false;
    std::vector<ClosureParam> params;
    std::unique_ptr<Expr> bodyExpr;
    std::unique_ptr<BlockStmt> bodyBlock;
    // Captured outer variables in first-use order, filled by
    // semantic analysis for ownership/IR tracking and native
    // environment layout.
    std::vector<ClosureCapture> captures;
};

// F-string (PRD section 22 point 11): `f"...{expr}..."` with
// `{{`/`}}` literal braces and no format mini-language. Parts
// alternate literal text and interpolated expressions; a part with
// a null expr is literal text (raw, escapes as in StringExpr).
struct FStringPart {
    std::string text;
    std::unique_ptr<Expr> expr;
};

struct FStringExpr : public Expr {
    std::vector<FStringPart> parts;
};

struct ShapeInitExpr : public Expr {
    std::string name;
    std::string scopeName;
    std::vector<ShapeInitField> fields;
};

struct Stmt : public AstNode {};

struct BlockStmt : public Stmt {
    std::vector<std::unique_ptr<Stmt>> statements;
};

struct ExprStmt : public Stmt {
    std::unique_ptr<Expr> expr;
};

struct ReturnStmt : public Stmt {
    std::unique_ptr<Expr> value;
};

struct AssignStmt : public Stmt {
    std::string op = "=";
    std::unique_ptr<Expr> target;
    std::unique_ptr<Expr> value;
};

enum class PickPatternKind {
    Wildcard,
    Binding,
    Tuple,
    // A choice variant tag; `name` is the tag and `elements` are the
    // payload patterns (PRD section 4: tag(Pattern, ...)). A bare name
    // is parsed as Binding and semantic analysis rewrites it to Variant
    // when the expected type is a choice that declares that variant, so
    // `Ok(None)` and a whole-payload binding `Ok(inner)` both parse.
    Variant,
};

struct PickPattern {
    SourceSpan span;
    PickPatternKind kind = PickPatternKind::Wildcard;
    std::string name;
    std::vector<std::unique_ptr<PickPattern>> elements;
    std::string backendBindingKey;
};

struct BindingStmt : public Stmt {
    bool isMutable = false;
    std::string name;
    // Span of the binding name token (the node span is `val`/`var`).
    SourceSpan nameSpan;
    std::unique_ptr<PickPattern> tuplePattern;
    std::unique_ptr<TypeNode> type;
    std::unique_ptr<Expr> value;
    std::string backendBindingKey;
};

struct TryStmt : public Stmt {
    bool isMutable = false;
    std::string name;
    SourceSpan nameSpan;
    SourceSpan failNameSpan;
    std::unique_ptr<TypeNode> type;
    std::unique_ptr<Expr> expr;
    bool autoPropagate = false;
    std::string failName;
    std::unique_ptr<BlockStmt> failBlock;
    std::string backendBindingKey;
    std::string failBindingKey;
};

struct IfStmt : public Stmt {
    std::unique_ptr<Expr> condition;
    std::unique_ptr<BlockStmt> thenBlock;
    std::unique_ptr<BlockStmt> elseBlock;
};

struct IfExpr : public Expr {
    std::unique_ptr<Expr> condition;
    std::unique_ptr<BlockStmt> thenBlock;
    std::unique_ptr<BlockStmt> elseBlock;
};

struct LoopStmt : public Stmt {
    std::unique_ptr<Expr> condition;
    std::unique_ptr<BlockStmt> body;
};

struct ScanStmt : public Stmt {
    std::string itemName;
    std::string indexName;
    SourceSpan itemSpan;
    SourceSpan indexSpan;
    std::string itemBindingKey;
    std::string indexBindingKey;
    std::unique_ptr<Expr> iterable;
    std::unique_ptr<BlockStmt> body;
};

struct ScopeStmt : public Stmt {
    std::string name;
    SourceSpan nameSpan;
    std::unique_ptr<BlockStmt> body;
};

struct StopStmt : public Stmt {};
struct SkipStmt : public Stmt {};

struct PickBranch {
    SourceSpan span;
    // Legacy flat view of `pattern`: the variant tag, "_" for the
    // catch-all, or the binding name for a binding branch. Empty for a
    // tuple pattern branch. Kept in sync by the parser and semantic
    // analysis for consumers that only need the flat shape.
    std::string tag;
    // Every binding name in `pattern`, in source order; semantic
    // analysis rebuilds this after resolving bare variant names.
    std::vector<std::string> bindings;
    std::unique_ptr<BlockStmt> body;
    // The full branch pattern tree. Always set by the parser.
    std::unique_ptr<PickPattern> pattern;
    // Borrowed view of `pattern` when it is a tuple pattern (owned by
    // `pattern`); kept for tuple-pattern consumers.
    const PickPattern* tuplePattern = nullptr;
    std::vector<std::string> bindingKeys;
};

struct PickStmt : public Stmt {
    std::unique_ptr<Expr> value;
    std::vector<PickBranch> branches;
};

struct PickExpr : public Expr {
    std::unique_ptr<Expr> value;
    std::vector<PickBranch> branches;
};


struct RawStmt : public Stmt {
    std::unique_ptr<BlockStmt> body;
};

// A compiler-builtin annotation (`@constructor`, `@test`,
// `@since(...)`, `@deprecated(...)`, `@derive(Show, Default)`;
// PRD sections 15 and 22, compatibility decision 2027-01-01).
// The parser rejects any other name, so an annotation is never
// silently ignored. `@derive` takes positional contract names
// in `args`; `@since`/`@deprecated` take named string fields in
// `namedArgs` (field name -> decoded string value, source
// order), validated by the parser against the closed field
// list of each annotation.
struct Annotation {
    SourceSpan span;
    std::string name;
    std::vector<std::string> args;
    std::vector<std::pair<std::string, std::string>> namedArgs;

    std::optional<std::string> field(const std::string& fieldName) const {
        for (const auto& [key, value] : namedArgs) {
            if (key == fieldName) {
                return value;
            }
        }
        return std::nullopt;
    }
};

// One contract bound of a generic declaration, written in the `with`
// clause after the parameter list: `fn print_all[T](items: Span[T])
// with T: Show` (PRD section 22 point 1). The contract may itself
// take type arguments, `T: Convert[Int32]`.
struct TypeBound {
    SourceSpan span;
    std::string param;
    std::string contract;
    std::vector<std::unique_ptr<TypeNode>> contractArgs;
};

struct Decl : public AstNode {
    // Span of the declaration name token (the node span is the
    // `fn`/`shape`/`choice`/`contract`/`static` keyword), so
    // duplicate, casing, and dead-code diagnostics point at the
    // name. Invalid on synthetic declarations.
    SourceSpan nameSpan;
    bool isShared = false;
    std::vector<Annotation> annotations;
    bool hasAnnotation(const std::string& name) const {
        for (const auto& annotation : annotations) {
            if (annotation.name == name) {
                return true;
            }
        }
        return false;
    }
    // The `@since`/`@deprecated` dating metadata of this
    // declaration (parser-validated, so every version/edition
    // here already parsed). Empty when neither annotation is
    // present.
    compat::CompatMetadata compatMetadata() const {
        compat::CompatMetadata metadata;
        for (const auto& annotation : annotations) {
            if (annotation.name == "since") {
                if (const auto version = annotation.field("version")) {
                    metadata.sinceVersion =
                        compat::parseVersion(*version);
                }
                if (const auto edition = annotation.field("edition")) {
                    metadata.sinceEdition = *edition;
                }
                if (const auto description =
                        annotation.field("description")) {
                    metadata.sinceDescription = *description;
                }
            } else if (annotation.name == "deprecated") {
                metadata.deprecated = true;
                if (const auto since = annotation.field("since")) {
                    metadata.deprecatedSince =
                        compat::parseVersion(*since);
                }
                if (const auto removed =
                        annotation.field("removed_in")) {
                    metadata.removedIn = compat::parseVersion(*removed);
                }
                if (const auto replacement =
                        annotation.field("replacement")) {
                    metadata.replacement = *replacement;
                }
                if (const auto description =
                        annotation.field("description")) {
                    metadata.deprecatedDescription = *description;
                }
            }
        }
        return metadata;
    }
    std::optional<std::string> documentation;
    SourceSpan documentationSpan;
};

struct FnParam {
    SourceSpan span;
    std::string name;
    std::unique_ptr<TypeNode> type;
    bool isSelf = false;
};

struct FnDecl : public Decl {
    std::string name;
    // Generic function type parameters, `fn f[T](...)` (PRD section
    // 22 point 1); empty for an ordinary function. Methods never
    // carry their own: a generic `implements` block supplies them.
    std::vector<std::string> typeParams;
    std::vector<TypeBound> bounds;
    // Declared inside `foreign c { ... }`: a body-less C signature
    // tracked by the frontend as a raw-only external contract.
    bool isForeignC = false;
    // The `new(...)` the parser generates for `@constructor`:
    // its signature/body name the shape itself, which is not a
    // user use of a `@since`/`@deprecated` shape (the call site
    // of `Name.new(...)` is, through the shape's metadata
    // copied onto this declaration).
    bool isGeneratedConstructor = false;
    std::vector<FnParam> params;
    std::unique_ptr<TypeNode> returnType;
    std::unique_ptr<BlockStmt> body;
};

// The source spelling of a parsed type, for `claw doc`
// signatures: canonical builtin names as the parser stored
// them, `ref`/`ref mut` (with scope) prefixes, bracket type
// arguments, tuple and `fn(...) -> R` forms.
inline std::string documentationTypeSpelling(const TypeNode& type) {
    std::string text;
    if (type.isRawForeign) {
        text += "raw ";
    }
    if (!type.viewKind.empty()) {
        text += type.viewKind;
        if (!type.viewScope.empty()) {
            text += "[" + type.viewScope + "]";
        }
        text += " ";
    }
    if (type.isFnType) {
        text += "fn(";
        for (size_t i = 0; i < type.params.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += documentationTypeSpelling(*type.params[i]);
        }
        text += ") -> ";
        text += type.fnReturnType
                    ? documentationTypeSpelling(*type.fnReturnType)
                    : "Unit";
        return text;
    }
    if (type.isTuple) {
        text += "(";
        for (size_t i = 0; i < type.params.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += documentationTypeSpelling(*type.params[i]);
        }
        if (type.params.size() == 1) {
            text += ",";
        }
        return text + ")";
    }
    text += type.name;
    if (!type.params.empty()) {
        text += "[";
        for (size_t i = 0; i < type.params.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += documentationTypeSpelling(*type.params[i]);
        }
        text += "]";
    }
    return text;
}

// The bound clause `claw doc` spells after a signature or an
// `implements` header: ` with T: Show, T: Default`, the one
// spelling the parser accepts (comma list, a parameter may
// repeat). Empty when there are no bounds.
inline std::string documentationBoundsSpelling(
    const std::vector<TypeBound>& bounds) {
    std::string text;
    for (size_t i = 0; i < bounds.size(); ++i) {
        text += i == 0 ? " with " : ", ";
        text += bounds[i].param + ": " + bounds[i].contract;
        if (!bounds[i].contractArgs.empty()) {
            text += "[";
            for (size_t j = 0; j < bounds[i].contractArgs.size();
                 ++j) {
                if (j != 0) {
                    text += ", ";
                }
                text += documentationTypeSpelling(
                    *bounds[i].contractArgs[j]);
            }
            text += "]";
        }
    }
    return text;
}

// The one-line signature `claw doc` renders for a method:
// `share fn name(self: ref mut, x: T) -> R`. The receiver
// keeps its written form (`self`, `self: ref`, `self: ref
// mut`); a missing return type stays missing (Unit), exactly
// as written. Shared by the doc renderer (own module) and the
// export summary (the spelling travels on the imported
// binding, so a gate re-export renders the identical line).
inline std::string documentationMethodSignature(const FnDecl& fn) {
    std::string text = fn.isShared ? "share fn " : "fn ";
    text += fn.name;
    if (!fn.typeParams.empty()) {
        text += "[";
        for (size_t i = 0; i < fn.typeParams.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += fn.typeParams[i];
        }
        text += "]";
    }
    text += "(";
    for (size_t i = 0; i < fn.params.size(); ++i) {
        if (i != 0) {
            text += ", ";
        }
        const FnParam& param = fn.params[i];
        if (param.isSelf) {
            text += "self";
            if (param.type && !param.type->viewKind.empty() &&
                param.type->name == "Self") {
                text += ": " + param.type->viewKind;
            } else if (param.type && param.type->name != "Self") {
                text += ": " + documentationTypeSpelling(*param.type);
            }
        } else {
            text += param.name + ": " +
                    (param.type
                         ? documentationTypeSpelling(*param.type)
                         : std::string{"Unit"});
        }
    }
    text += ")";
    if (fn.returnType) {
        text += " -> " + documentationTypeSpelling(*fn.returnType);
    }
    text += documentationBoundsSpelling(fn.bounds);
    return text;
}

struct ShapeField {
    SourceSpan span;
    bool isShared = false;
    std::string name;
    std::unique_ptr<TypeNode> type;
    // `///` directly above the field inside the shape body;
    // renders under a share shape when the field itself is
    // `share` (a private field is not public surface).
    std::optional<std::string> documentation;
    SourceSpan documentationSpan;
};

struct ShapeDecl : public Decl {
    std::string name;
    bool isViewShape = false;
    std::string scopeParamName;
    std::vector<std::string> typeParams;
    std::vector<ShapeField> fields;
};

struct ChoiceVariant {
    SourceSpan span;
    std::string tag;
    std::vector<FnParam> payloads;
    // `///` directly above the variant inside the choice
    // body; renders under a share choice (every variant of a
    // share choice is public surface).
    std::optional<std::string> documentation;
    SourceSpan documentationSpan;
};

struct ChoiceDecl : public Decl {
    std::string name;
    std::vector<std::string> typeParams;
    std::vector<ChoiceVariant> variants;
};

// Note: do not redeclare `span` here (or in ContractDecl/StaticDecl):
// a shadowing member would hide AstNode::span, so diagnostics reported
// through the base pointer would lose their source location.
struct ImplementsDecl : public Decl {
    std::string typeName;
    // Bare names written inside the target brackets, in source
    // order (`implements Box[T] ...` gives {"T"}). Semantic analysis
    // decides which of them are type parameters of this block and
    // which name a concrete type (`implements Box[Int32] ...`).
    std::vector<std::string> typeParams;
    // Full target type arguments as written, `Box[T]`, `Box[Int32]`,
    // `Pool[Node, 4]`; empty for a plain `implements Point`.
    std::vector<std::unique_ptr<TypeNode>> targetArgs;
    std::optional<std::string> contractName;
    std::vector<std::unique_ptr<TypeNode>> contractArgs;
    // Contract bounds of a generic block, written after the contract
    // name: `implements Box[T] with Show with T: Show` (PRD section
    // 22 point 2; the first `with` names the contract, the second is
    // the bound clause of point 1). An inherent block may carry the
    // bound clause alone: `implements Box[T] with T: Show`.
    std::vector<TypeBound> bounds;
    std::vector<std::unique_ptr<FnDecl>> methods;
};

struct ContractDecl : public Decl {
    std::string name;
    std::vector<std::string> typeParams;
    std::vector<std::unique_ptr<FnDecl>> methods;
};

// The owner header line `claw doc` spells above a member
// signature so generic parameters are never unexplained:
// `shape Box[T]`, `choice Mode`, `contract Greeter[T]`
// (with the `share` the reader must write to name it).
inline std::string documentationOwnerHeader(
    const std::string& kind, const std::string& name,
    const std::vector<std::string>& typeParams, bool isShared) {
    std::string text = isShared ? "share " : "";
    text += kind + " " + name;
    if (!typeParams.empty()) {
        text += "[";
        for (size_t i = 0; i < typeParams.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += typeParams[i];
        }
        text += "]";
    }
    return text;
}

// The `implements` header `claw doc` spells above a method
// whose block carries context the method line alone cannot
// say: a contract (`implements Widget with Greeter`), target
// arguments (`implements Box[T]`, `implements Box[Int32]`),
// and the generic bound clause (`with T: Greeter`).
inline std::string documentationImplementsHeader(
    const ImplementsDecl& impl) {
    std::string text = "implements " + impl.typeName;
    if (!impl.targetArgs.empty()) {
        text += "[";
        for (size_t i = 0; i < impl.targetArgs.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            text += documentationTypeSpelling(*impl.targetArgs[i]);
        }
        text += "]";
    }
    if (impl.contractName.has_value()) {
        text += " with " + *impl.contractName;
        if (!impl.contractArgs.empty()) {
            text += "[";
            for (size_t i = 0; i < impl.contractArgs.size(); ++i) {
                if (i != 0) {
                    text += ", ";
                }
                text +=
                    documentationTypeSpelling(*impl.contractArgs[i]);
            }
            text += "]";
        }
    }
    text += documentationBoundsSpelling(impl.bounds);
    return text;
}

// Whether an inherent method's block needs its header spelled
// (generic target, concrete instantiation, or bounds); a
// plain `implements Widget` header says nothing the owner
// heading does not.
inline bool documentationImplementsHeaderNeeded(
    const ImplementsDecl& impl) {
    return impl.contractName.has_value() ||
           !impl.targetArgs.empty() || !impl.bounds.empty();
}

// The field line `claw doc` renders: `share size: Int32`.
inline std::string documentationFieldSignature(
    const ShapeField& field) {
    std::string text = field.isShared ? "share " : "";
    text += field.name + ": " +
            (field.type ? documentationTypeSpelling(*field.type)
                        : std::string{"Unit"});
    return text;
}

// The variant line `claw doc` renders: `off(Int32)`, or the
// bare tag for a payload-less variant.
inline std::string documentationVariantSignature(
    const ChoiceVariant& variant) {
    std::string text = variant.tag;
    if (!variant.payloads.empty()) {
        text += "(";
        for (size_t i = 0; i < variant.payloads.size(); ++i) {
            if (i != 0) {
                text += ", ";
            }
            const FnParam& payload = variant.payloads[i];
            text += payload.type
                        ? documentationTypeSpelling(*payload.type)
                        : std::string{"Unit"};
        }
        text += ")";
    }
    return text;
}

struct StaticDecl : public Decl {
    std::string name;
    std::unique_ptr<TypeNode> type;
    std::unique_ptr<Expr> init;
};

struct ImportDecl {
    SourceSpan span;
    // Span of the dotted module path (`src.math`), so a module
    // resolution error points at the path, not at `import`.
    SourceSpan pathSpan;
    SourceSpan aliasSpan;
    std::string modulePath;
    std::string alias;
    std::vector<ImportItem> items;
    bool isSuper = false;
    // `share import ...`: re-export, legal only in a library
    // package root lib.cat (its public API gate).
    bool isShared = false;
    // `///` directly above a `share import`: documentation for
    // the re-export itself, rendered by `claw doc` ahead of the
    // re-exported items (which keep their origin `///`).
    std::optional<std::string> documentation;
    SourceSpan documentationSpan;
};

struct ModuleDecl : public AstNode {
    std::string name;
    std::vector<ImportDecl> imports;
    std::vector<std::unique_ptr<Decl>> declarations;
    std::vector<Diagnostic> warnings;
};

} // namespace claw::frontend
