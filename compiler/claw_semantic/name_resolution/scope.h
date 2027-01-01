#pragma once

#include "claw_semantic/type_checking/types.h"

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace claw::frontend {

// Where a binding was introduced, for diagnostics that tutor
// the mutable form: a `val` local can be redeclared `var` and
// a local `ref` view can be taken `ref mut`, but a pattern,
// scan, or `try` binding has no `var`/`ref mut` spelling at
// all, and a parameter's mutability lives in the signature.
// Tutoring those bindings to "declare it with `var`" or
// "declare it `ref mut` at the source" points at a form the
// user cannot write.
enum class BindingOrigin {
    Local,
    Parameter,
    Pattern,
    Scan,
    Try,
};

struct Symbol {
    BindingOrigin origin = BindingOrigin::Local;
    std::string name;
    std::string backendBindingKey;
    SymbolKind kind = SymbolKind::Variable;
    bool isMutable = false;
    bool isExternal = false;
    bool isBuiltin = false;
    bool isStatic = false;
    // `@since`/`@deprecated` dating metadata of a static
    // declaration: reading the static gates on these facts.
    compat::CompatMetadata compat;
    ResolvedType type;
    const BindingStmt* bindingDecl = nullptr;
    // Borrow-source expression of this binding's value in
    // the defining body: which parameters it may borrow
    // from (see ViewSourceExpr). Nullopt when the value's
    // provenance is not tracked (an owned local, a plain
    // value); a known empty expression is static/payload-less.
    // A conditional assignment unions into it, an
    // unconditional one replaces it.
    std::optional<ViewSourceExpr> viewSources;
    std::vector<std::string> declaredNamedScopes;
    int lexicalDepth = 0;
    std::shared_ptr<ModuleInfo> moduleInfo;
};

class Scope {
public:
    Scope* parent;
    std::unordered_map<std::string, std::shared_ptr<Symbol>> symbols;

    explicit Scope(Scope* parent = nullptr);

    bool define(const std::string& name, std::shared_ptr<Symbol> sym);
    std::shared_ptr<Symbol> lookup(const std::string& name);
    std::shared_ptr<Symbol> lookupLocal(const std::string& name);
};

class ScopeTree {
public:
    Scope* currentScope();
    void enterScope();
    void exitScope();
    // Re-enter a scope captured earlier (deferred bare-case
    // branch tails resolve after their sibling branches, in the
    // scope their own branch statements defined). The scope
    // stays owned by allScopes; this only moves the cursor.
    void restoreScope(Scope* scope);

    bool define(const std::string& name, std::shared_ptr<Symbol> sym);
    std::shared_ptr<Symbol> lookup(const std::string& name);

private:
    std::vector<std::unique_ptr<Scope>> allScopes;
    Scope* current = nullptr;
};

} // namespace claw::frontend
