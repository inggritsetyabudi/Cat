#include "claw_driver/driver_internal.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace claw::driver {

using namespace driver_detail;

namespace driver_detail {
namespace {

// `claw ast` is the parse-stage inspection verb, beside hir/mir/lir:
// it renders the parsed AST exactly as the parser produced it,
// before semantic analysis rewrites anything (pick patterns,
// closure captures). It is not a semantic check; `claw check` is.
// One dump tree feeds both renderings, so the colored terminal
// text, the plain pipe/file text, and the JSON can never disagree
// about the tree they describe -- only about presentation:
//   terminal (TTY, no NO_COLOR, color TERM)  colored text
//   pipe / redirect / NO_COLOR / dumb TERM   exact plain text
//   --json                                   JSON, never colored
//   [output] file                            plain text or JSON,
//                                            never colored
// The palette is the help palette (driver_cli.cpp), one role per
// color: node kind bold cyan, attribute name yellow, string value
// green, number/bool silver, child label and span dim silver.

using frontend::SourceSpan;

struct DumpValue {
    std::variant<std::string, bool, long long, std::vector<std::string>>
        value;
};

struct DumpNode {
    std::string kind;
    SourceSpan span;
    bool hasSpan = false;
    std::vector<std::pair<std::string, DumpValue>> attributes;
    struct Child {
        std::string label;
        bool isList = false;
        std::vector<DumpNode> nodes; // empty + !isList renders null
    };
    std::vector<Child> children;
};

DumpNode node(std::string kind, SourceSpan span) {
    DumpNode out;
    out.kind = std::move(kind);
    out.span = span;
    out.hasSpan = span.isValid();
    return out;
}

void attr(DumpNode& out, std::string name, std::string value) {
    out.attributes.emplace_back(std::move(name),
                                DumpValue{std::move(value)});
}
void attr(DumpNode& out, std::string name, bool value) {
    out.attributes.emplace_back(std::move(name), DumpValue{value});
}
void attr(DumpNode& out, std::string name, long long value) {
    out.attributes.emplace_back(std::move(name), DumpValue{value});
}
void attr(DumpNode& out, std::string name,
          std::vector<std::string> value) {
    out.attributes.emplace_back(std::move(name),
                                DumpValue{std::move(value)});
}

void child(DumpNode& out, std::string label, DumpNode value) {
    DumpNode::Child entry;
    entry.label = std::move(label);
    entry.nodes.push_back(std::move(value));
    out.children.push_back(std::move(entry));
}
void childOrNull(DumpNode& out, std::string label,
                 std::vector<DumpNode> value) {
    DumpNode::Child entry;
    entry.label = std::move(label);
    entry.nodes = std::move(value);
    out.children.push_back(std::move(entry));
}
void childList(DumpNode& out, std::string label,
               std::vector<DumpNode> value) {
    DumpNode::Child entry;
    entry.label = std::move(label);
    entry.isList = true;
    entry.nodes = std::move(value);
    out.children.push_back(std::move(entry));
}

using namespace claw::frontend;

DumpNode dumpType(const TypeNode* type);
DumpNode dumpExpr(const Expr* expr);
DumpNode dumpStmt(const Stmt* stmt);
DumpNode dumpDecl(const Decl* decl);

template <typename T, typename Dump>
std::vector<DumpNode> dumpEach(const std::vector<T>& items, Dump dump) {
    std::vector<DumpNode> out;
    out.reserve(items.size());
    for (const auto& item : items) out.push_back(dump(item));
    return out;
}

template <typename T, typename Dump>
std::vector<DumpNode> dumpPtrEach(
    const std::vector<std::unique_ptr<T>>& items, Dump dump) {
    std::vector<DumpNode> out;
    out.reserve(items.size());
    for (const auto& item : items) out.push_back(dump(item.get()));
    return out;
}

std::vector<DumpNode> maybeType(const TypeNode* type) {
    if (type == nullptr) return {};
    return {dumpType(type)};
}
std::vector<DumpNode> maybeExpr(const Expr* expr) {
    if (expr == nullptr) return {};
    return {dumpExpr(expr)};
}
std::vector<DumpNode> maybeStmt(const Stmt* stmt) {
    if (stmt == nullptr) return {};
    return {dumpStmt(stmt)};
}

DumpNode dumpType(const TypeNode* type) {
    DumpNode out = node("TypeNode", type->span);
    attr(out, "name", type->name);
    if (type->isIntegerConst) {
        attr(out, "isIntegerConst", true);
        attr(out, "integerConstValue", type->integerConstValue);
    }
    if (type->isTuple) attr(out, "isTuple", true);
    if (type->isRawForeign) attr(out, "isRawForeign", true);
    if (type->isFnType) attr(out, "isFnType", true);
    if (!type->viewKind.empty()) attr(out, "viewKind", type->viewKind);
    if (!type->scopeName.empty()) attr(out, "scopeName", type->scopeName);
    if (!type->viewScope.empty()) attr(out, "viewScope", type->viewScope);
    childList(out, "params", dumpPtrEach(type->params, dumpType));
    childOrNull(out, "fnReturnType", maybeType(type->fnReturnType.get()));
    return out;
}

DumpNode dumpPattern(const PickPattern* pattern) {
    DumpNode out = node("PickPattern", pattern->span);
    const char* kind = pattern->kind == PickPatternKind::Wildcard
                           ? "Wildcard"
                       : pattern->kind == PickPatternKind::Binding
                           ? "Binding"
                       : pattern->kind == PickPatternKind::Tuple
                           ? "Tuple"
                           : "Variant";
    attr(out, "patternKind", std::string(kind));
    attr(out, "name", pattern->name);
    childList(out, "elements", dumpPtrEach(pattern->elements, dumpPattern));
    return out;
}

DumpNode dumpBranch(const PickBranch& branch) {
    DumpNode out = node("PickBranch", branch.span);
    attr(out, "tag", branch.tag);
    attr(out, "bindings", branch.bindings);
    std::vector<DumpNode> pattern;
    if (branch.pattern) pattern.push_back(dumpPattern(branch.pattern.get()));
    childOrNull(out, "pattern", std::move(pattern));
    childOrNull(out, "body", maybeStmt(branch.body.get()));
    return out;
}

DumpNode dumpExpr(const Expr* expr) {
    if (const auto* e = dynamic_cast<const BoolExpr*>(expr)) {
        DumpNode out = node("BoolExpr", e->span);
        attr(out, "value", e->value);
        return out;
    }
    if (const auto* e = dynamic_cast<const IntExpr*>(expr)) {
        DumpNode out = node("IntExpr", e->span);
        attr(out, "value", e->value);
        return out;
    }
    if (const auto* e = dynamic_cast<const FloatExpr*>(expr)) {
        DumpNode out = node("FloatExpr", e->span);
        attr(out, "value", e->value);
        return out;
    }
    if (const auto* e = dynamic_cast<const StringExpr*>(expr)) {
        DumpNode out = node("StringExpr", e->span);
        attr(out, "value", e->value);
        return out;
    }
    if (const auto* e = dynamic_cast<const CharExpr*>(expr)) {
        DumpNode out = node("CharExpr", e->span);
        attr(out, "value", static_cast<long long>(e->value));
        return out;
    }
    if (const auto* e = dynamic_cast<const TupleExpr*>(expr)) {
        DumpNode out = node("TupleExpr", e->span);
        childList(out, "elements", dumpPtrEach(e->elements, dumpExpr));
        return out;
    }
    if (const auto* e = dynamic_cast<const ArrayExpr*>(expr)) {
        DumpNode out = node("ArrayExpr", e->span);
        attr(out, "isVec", e->isVec);
        attr(out, "isSet", e->isSet);
        attr(out, "isMap", e->isMap);
        childList(out, "elements", dumpPtrEach(e->elements, dumpExpr));
        return out;
    }
    if (const auto* e = dynamic_cast<const IdentExpr*>(expr)) {
        DumpNode out = node("IdentExpr", e->span);
        attr(out, "name", e->name);
        return out;
    }
    if (const auto* e = dynamic_cast<const BinaryExpr*>(expr)) {
        DumpNode out = node("BinaryExpr", e->span);
        attr(out, "op", e->op);
        childOrNull(out, "left", maybeExpr(e->left.get()));
        childOrNull(out, "right", maybeExpr(e->right.get()));
        return out;
    }
    if (const auto* e = dynamic_cast<const UnaryExpr*>(expr)) {
        DumpNode out = node("UnaryExpr", e->span);
        attr(out, "op", e->op);
        childOrNull(out, "operand", maybeExpr(e->operand.get()));
        childOrNull(out, "castTarget", maybeType(e->castTarget.get()));
        return out;
    }
    if (const auto* e = dynamic_cast<const CallExpr*>(expr)) {
        DumpNode out = node("CallExpr", e->span);
        childOrNull(out, "callee", maybeExpr(e->callee.get()));
        childList(out, "args", dumpPtrEach(e->args, dumpExpr));
        childList(out, "typeArgs", dumpPtrEach(e->typeArgs, dumpType));
        return out;
    }
    if (const auto* e = dynamic_cast<const MemberExpr*>(expr)) {
        DumpNode out = node("MemberExpr", e->span);
        attr(out, "member", e->member);
        childOrNull(out, "object", maybeExpr(e->object.get()));
        childList(out, "typeArgs", dumpPtrEach(e->typeArgs, dumpType));
        return out;
    }
    if (const auto* e = dynamic_cast<const IndexExpr*>(expr)) {
        DumpNode out = node("IndexExpr", e->span);
        childOrNull(out, "object", maybeExpr(e->object.get()));
        childOrNull(out, "index", maybeExpr(e->index.get()));
        return out;
    }
    if (const auto* e = dynamic_cast<const BorrowExpr*>(expr)) {
        DumpNode out = node("BorrowExpr", e->span);
        attr(out, "isMutable", e->isMutable);
        if (!e->scopeName.empty()) attr(out, "scopeName", e->scopeName);
        childOrNull(out, "target", maybeExpr(e->target.get()));
        return out;
    }
    if (const auto* e = dynamic_cast<const ClosureExpr*>(expr)) {
        DumpNode out = node("ClosureExpr", e->span);
        attr(out, "isMove", e->isMove);
        childList(out, "params",
                  dumpEach(e->params, [](const ClosureParam& param) {
                      DumpNode paramNode = node("ClosureParam", param.span);
                      attr(paramNode, "name", param.name);
                      childOrNull(paramNode, "type",
                                  maybeType(param.type.get()));
                      return paramNode;
                  }));
        childList(out, "captures",
                  dumpEach(e->captures, [](const ClosureCapture& capture) {
                      DumpNode captureNode = node("ClosureCapture", {});
                      captureNode.hasSpan = false;
                      attr(captureNode, "name", capture.name);
                      attr(captureNode, "type", capture.type);
                      attr(captureNode, "isMutable", capture.isMutable);
                      attr(captureNode, "isMutated", capture.isMutated);
                      return captureNode;
                  }));
        childOrNull(out, "bodyExpr", maybeExpr(e->bodyExpr.get()));
        childOrNull(out, "bodyBlock", maybeStmt(e->bodyBlock.get()));
        return out;
    }
    if (const auto* e = dynamic_cast<const FStringExpr*>(expr)) {
        DumpNode out = node("FStringExpr", e->span);
        childList(out, "parts",
                  dumpEach(e->parts, [](const FStringPart& part) {
                      DumpNode partNode = node("FStringPart", {});
                      partNode.hasSpan = false;
                      attr(partNode, "text", part.text);
                      childOrNull(partNode, "expr",
                                  maybeExpr(part.expr.get()));
                      return partNode;
                  }));
        return out;
    }
    if (const auto* e = dynamic_cast<const ShapeInitExpr*>(expr)) {
        DumpNode out = node("ShapeInitExpr", e->span);
        attr(out, "name", e->name);
        if (!e->scopeName.empty()) attr(out, "scopeName", e->scopeName);
        childList(out, "fields",
                  dumpEach(e->fields, [](const ShapeInitField& field) {
                      DumpNode fieldNode = node("ShapeInitField", field.span);
                      attr(fieldNode, "name", field.name);
                      childOrNull(fieldNode, "value",
                                  maybeExpr(field.value.get()));
                      return fieldNode;
                  }));
        return out;
    }
    if (const auto* e = dynamic_cast<const IfExpr*>(expr)) {
        DumpNode out = node("IfExpr", e->span);
        childOrNull(out, "condition", maybeExpr(e->condition.get()));
        childOrNull(out, "thenBlock", maybeStmt(e->thenBlock.get()));
        childOrNull(out, "elseBlock", maybeStmt(e->elseBlock.get()));
        return out;
    }
    if (const auto* e = dynamic_cast<const PickExpr*>(expr)) {
        DumpNode out = node("PickExpr", e->span);
        childOrNull(out, "value", maybeExpr(e->value.get()));
        childList(out, "branches", dumpEach(e->branches, dumpBranch));
        return out;
    }
    // No parser-produced expression reaches here; the kind name
    // says so instead of silently dropping the subtree.
    return node("UnknownExpr", expr->span);
}

DumpNode dumpStmt(const Stmt* stmt) {
    if (const auto* s = dynamic_cast<const BlockStmt*>(stmt)) {
        DumpNode out = node("BlockStmt", s->span);
        childList(out, "statements", dumpPtrEach(s->statements, dumpStmt));
        return out;
    }
    if (const auto* s = dynamic_cast<const ExprStmt*>(stmt)) {
        DumpNode out = node("ExprStmt", s->span);
        childOrNull(out, "expr", maybeExpr(s->expr.get()));
        return out;
    }
    if (const auto* s = dynamic_cast<const ReturnStmt*>(stmt)) {
        DumpNode out = node("ReturnStmt", s->span);
        childOrNull(out, "value", maybeExpr(s->value.get()));
        return out;
    }
    if (const auto* s = dynamic_cast<const AssignStmt*>(stmt)) {
        DumpNode out = node("AssignStmt", s->span);
        attr(out, "op", s->op);
        childOrNull(out, "target", maybeExpr(s->target.get()));
        childOrNull(out, "value", maybeExpr(s->value.get()));
        return out;
    }
    if (const auto* s = dynamic_cast<const BindingStmt*>(stmt)) {
        DumpNode out = node("BindingStmt", s->span);
        attr(out, "isMutable", s->isMutable);
        attr(out, "name", s->name);
        std::vector<DumpNode> pattern;
        if (s->tuplePattern) {
            pattern.push_back(dumpPattern(s->tuplePattern.get()));
        }
        childOrNull(out, "tuplePattern", std::move(pattern));
        childOrNull(out, "type", maybeType(s->type.get()));
        childOrNull(out, "value", maybeExpr(s->value.get()));
        return out;
    }
    if (const auto* s = dynamic_cast<const TryStmt*>(stmt)) {
        DumpNode out = node("TryStmt", s->span);
        attr(out, "isMutable", s->isMutable);
        attr(out, "name", s->name);
        attr(out, "autoPropagate", s->autoPropagate);
        attr(out, "failName", s->failName);
        childOrNull(out, "type", maybeType(s->type.get()));
        childOrNull(out, "expr", maybeExpr(s->expr.get()));
        childOrNull(out, "failBlock", maybeStmt(s->failBlock.get()));
        return out;
    }
    if (const auto* s = dynamic_cast<const IfStmt*>(stmt)) {
        DumpNode out = node("IfStmt", s->span);
        childOrNull(out, "condition", maybeExpr(s->condition.get()));
        childOrNull(out, "thenBlock", maybeStmt(s->thenBlock.get()));
        childOrNull(out, "elseBlock", maybeStmt(s->elseBlock.get()));
        return out;
    }
    if (const auto* s = dynamic_cast<const LoopStmt*>(stmt)) {
        DumpNode out = node("LoopStmt", s->span);
        childOrNull(out, "condition", maybeExpr(s->condition.get()));
        childOrNull(out, "body", maybeStmt(s->body.get()));
        return out;
    }
    if (const auto* s = dynamic_cast<const ScanStmt*>(stmt)) {
        DumpNode out = node("ScanStmt", s->span);
        attr(out, "itemName", s->itemName);
        attr(out, "indexName", s->indexName);
        childOrNull(out, "iterable", maybeExpr(s->iterable.get()));
        childOrNull(out, "body", maybeStmt(s->body.get()));
        return out;
    }
    if (const auto* s = dynamic_cast<const ScopeStmt*>(stmt)) {
        DumpNode out = node("ScopeStmt", s->span);
        attr(out, "name", s->name);
        childOrNull(out, "body", maybeStmt(s->body.get()));
        return out;
    }
    if (dynamic_cast<const StopStmt*>(stmt) != nullptr) {
        return node("StopStmt", stmt->span);
    }
    if (dynamic_cast<const SkipStmt*>(stmt) != nullptr) {
        return node("SkipStmt", stmt->span);
    }
    if (const auto* s = dynamic_cast<const PickStmt*>(stmt)) {
        DumpNode out = node("PickStmt", s->span);
        childOrNull(out, "value", maybeExpr(s->value.get()));
        childList(out, "branches", dumpEach(s->branches, dumpBranch));
        return out;
    }
    if (const auto* s = dynamic_cast<const RawStmt*>(stmt)) {
        DumpNode out = node("RawStmt", s->span);
        childOrNull(out, "body", maybeStmt(s->body.get()));
        return out;
    }
    return node("UnknownStmt", stmt->span);
}

void dumpDeclCommon(DumpNode& out, const Decl* decl) {
    attr(out, "shared", decl->isShared);
    childList(out, "annotations",
              dumpEach(decl->annotations, [](const Annotation& annotation) {
                  DumpNode annotationNode =
                      node("Annotation", annotation.span);
                  attr(annotationNode, "name", annotation.name);
                  attr(annotationNode, "args", annotation.args);
                  std::vector<std::string> namedArgs;
                  for (const auto& [field, value] :
                       annotation.namedArgs) {
                      namedArgs.push_back(field + "=" + value);
                  }
                  attr(annotationNode, "namedArgs", namedArgs);
                  return annotationNode;
              }));
    if (decl->documentation.has_value()) {
        attr(out, "documentation", *decl->documentation);
    }
}

DumpNode dumpBound(const TypeBound& bound) {
    DumpNode out = node("TypeBound", bound.span);
    attr(out, "param", bound.param);
    attr(out, "contract", bound.contract);
    childList(out, "contractArgs",
              dumpPtrEach(bound.contractArgs, dumpType));
    return out;
}

DumpNode dumpParam(const FnParam& param) {
    DumpNode out = node("FnParam", param.span);
    attr(out, "name", param.name);
    attr(out, "isSelf", param.isSelf);
    childOrNull(out, "type", maybeType(param.type.get()));
    return out;
}

DumpNode dumpFn(const FnDecl* fn) {
    DumpNode out = node("FnDecl", fn->span);
    dumpDeclCommon(out, fn);
    attr(out, "name", fn->name);
    attr(out, "typeParams", fn->typeParams);
    attr(out, "isForeignC", fn->isForeignC);
    childList(out, "bounds", dumpEach(fn->bounds, dumpBound));
    childList(out, "params", dumpEach(fn->params, dumpParam));
    childOrNull(out, "returnType", maybeType(fn->returnType.get()));
    childOrNull(out, "body", maybeStmt(fn->body.get()));
    return out;
}

DumpNode dumpDecl(const Decl* decl) {
    if (const auto* d = dynamic_cast<const FnDecl*>(decl)) {
        return dumpFn(d);
    }
    if (const auto* d = dynamic_cast<const ShapeDecl*>(decl)) {
        DumpNode out = node("ShapeDecl", d->span);
        dumpDeclCommon(out, d);
        attr(out, "name", d->name);
        attr(out, "isViewShape", d->isViewShape);
        if (!d->scopeParamName.empty()) {
            attr(out, "scopeParamName", d->scopeParamName);
        }
        attr(out, "typeParams", d->typeParams);
        childList(out, "fields",
                  dumpEach(d->fields, [](const ShapeField& field) {
                      DumpNode fieldNode = node("ShapeField", field.span);
                      attr(fieldNode, "shared", field.isShared);
                      attr(fieldNode, "name", field.name);
                      childOrNull(fieldNode, "type",
                                  maybeType(field.type.get()));
                      return fieldNode;
                  }));
        return out;
    }
    if (const auto* d = dynamic_cast<const ChoiceDecl*>(decl)) {
        DumpNode out = node("ChoiceDecl", d->span);
        dumpDeclCommon(out, d);
        attr(out, "name", d->name);
        attr(out, "typeParams", d->typeParams);
        childList(out, "variants",
                  dumpEach(d->variants, [](const ChoiceVariant& variant) {
                      DumpNode variantNode =
                          node("ChoiceVariant", variant.span);
                      attr(variantNode, "tag", variant.tag);
                      childList(variantNode, "payloads",
                                dumpEach(variant.payloads, dumpParam));
                      return variantNode;
                  }));
        return out;
    }
    if (const auto* d = dynamic_cast<const ImplementsDecl*>(decl)) {
        DumpNode out = node("ImplementsDecl", d->span);
        dumpDeclCommon(out, d);
        attr(out, "typeName", d->typeName);
        attr(out, "typeParams", d->typeParams);
        if (d->contractName.has_value()) {
            attr(out, "contractName", *d->contractName);
        }
        childList(out, "targetArgs", dumpPtrEach(d->targetArgs, dumpType));
        childList(out, "contractArgs",
                  dumpPtrEach(d->contractArgs, dumpType));
        childList(out, "bounds", dumpEach(d->bounds, dumpBound));
        childList(out, "methods",
                  dumpPtrEach(d->methods,
                              [](const FnDecl* method) {
                                  return dumpFn(method);
                              }));
        return out;
    }
    if (const auto* d = dynamic_cast<const ContractDecl*>(decl)) {
        DumpNode out = node("ContractDecl", d->span);
        dumpDeclCommon(out, d);
        attr(out, "name", d->name);
        attr(out, "typeParams", d->typeParams);
        childList(out, "methods",
                  dumpPtrEach(d->methods,
                              [](const FnDecl* method) {
                                  return dumpFn(method);
                              }));
        return out;
    }
    if (const auto* d = dynamic_cast<const StaticDecl*>(decl)) {
        DumpNode out = node("StaticDecl", d->span);
        dumpDeclCommon(out, d);
        attr(out, "name", d->name);
        childOrNull(out, "type", maybeType(d->type.get()));
        childOrNull(out, "init", maybeExpr(d->init.get()));
        return out;
    }
    DumpNode out = node("UnknownDecl", decl->span);
    dumpDeclCommon(out, decl);
    return out;
}

DumpNode dumpModule(const claw::workspace::LoadedUnit& unit) {
    const ModuleDecl& module = *unit.ast;
    DumpNode out = node("Module", module.span);
    attr(out, "name", module.name);
    attr(out, "path", unit.path.string());
    childList(out, "imports",
              dumpEach(module.imports, [](const ImportDecl& import) {
                  DumpNode importNode = node("ImportDecl", import.span);
                  attr(importNode, "modulePath", import.modulePath);
                  attr(importNode, "alias", import.alias);
                  attr(importNode, "isSuper", import.isSuper);
                  childList(importNode, "items",
                            dumpEach(import.items,
                                     [](const ImportItem& item) {
                                         DumpNode itemNode =
                                             node("ImportItem", item.span);
                                         attr(itemNode, "name", item.name);
                                         attr(itemNode, "alias", item.alias);
                                         return itemNode;
                                     }));
                  return importNode;
              }));
    childList(out, "declarations",
              dumpPtrEach(module.declarations, dumpDecl));
    return out;
}

// --- text rendering -------------------------------------------------

std::string paint(std::string_view text, std::string_view code,
                  bool color) {
    if (!color || text.empty()) return std::string(text);
    return "\033[" + std::string(code) + "m" + std::string(text) +
           "\033[0m";
}

std::string jsonEscape(std::string_view text) {
    std::string out = "\"";
    for (const unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) {
                    const char* hex = "0123456789abcdef";
                    out += "\\u00";
                    out += hex[c >> 4];
                    out += hex[c & 0xf];
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
    return out;
}

std::string textValue(const DumpValue& value, bool color) {
    if (const auto* text = std::get_if<std::string>(&value.value)) {
        return paint(jsonEscape(*text), "32", color);
    }
    if (const auto* flag = std::get_if<bool>(&value.value)) {
        return paint(*flag ? "true" : "false", "37", color);
    }
    if (const auto* number = std::get_if<long long>(&value.value)) {
        return paint(std::to_string(*number), "37", color);
    }
    const auto& list =
        std::get<std::vector<std::string>>(value.value);
    std::string out = paint("[", "2;37", color);
    for (size_t i = 0; i < list.size(); ++i) {
        if (i > 0) out += paint(", ", "2;37", color);
        out += paint(jsonEscape(list[i]), "32", color);
    }
    out += paint("]", "2;37", color);
    return out;
}

void renderText(const DumpNode& dump, size_t depth, bool color,
                std::string& out) {
    out += std::string(depth * 2, ' ');
    out += paint(dump.kind, "1;36", color);
    for (const auto& [name, value] : dump.attributes) {
        out += ' ';
        out += paint(name, "33", color);
        out += paint("=", "2;37", color);
        out += textValue(value, color);
    }
    if (dump.hasSpan) {
        out += ' ';
        out += paint("@" + std::to_string(dump.span.line) + ":" +
                         std::to_string(dump.span.column),
                     "2;37", color);
    }
    out += '\n';
    for (const auto& entry : dump.children) {
        out += std::string((depth + 1) * 2, ' ');
        out += paint(entry.label + ":", "2;37", color);
        if (!entry.isList && entry.nodes.empty()) {
            out += ' ';
            out += paint("null", "37", color);
            out += '\n';
            continue;
        }
        out += '\n';
        for (const auto& childNode : entry.nodes) {
            renderText(childNode, depth + 2, color, out);
        }
    }
}

// --- JSON rendering -------------------------------------------------

std::string jsonValue(const DumpValue& value) {
    if (const auto* text = std::get_if<std::string>(&value.value)) {
        return jsonEscape(*text);
    }
    if (const auto* flag = std::get_if<bool>(&value.value)) {
        return *flag ? "true" : "false";
    }
    if (const auto* number = std::get_if<long long>(&value.value)) {
        return std::to_string(*number);
    }
    const auto& list =
        std::get<std::vector<std::string>>(value.value);
    std::string out = "[";
    for (size_t i = 0; i < list.size(); ++i) {
        if (i > 0) out += ", ";
        out += jsonEscape(list[i]);
    }
    out += ']';
    return out;
}

void renderJson(const DumpNode& dump, size_t depth, std::string& out) {
    const std::string indent(depth * 2, ' ');
    const std::string inner((depth + 1) * 2, ' ');
    out += "{\n";
    out += inner + "\"kind\": " + jsonEscape(dump.kind);
    if (dump.hasSpan) {
        out += ",\n" + inner + "\"span\": {\"line\": " +
               std::to_string(dump.span.line) +
               ", \"column\": " + std::to_string(dump.span.column) +
               ", \"length\": " + std::to_string(dump.span.length) + "}";
    }
    for (const auto& [name, value] : dump.attributes) {
        out += ",\n" + inner + jsonEscape(name) + ": " + jsonValue(value);
    }
    for (const auto& entry : dump.children) {
        out += ",\n" + inner + jsonEscape(entry.label) + ": ";
        if (!entry.isList) {
            if (entry.nodes.empty()) {
                out += "null";
            } else {
                renderJson(entry.nodes.front(), depth + 1, out);
            }
            continue;
        }
        if (entry.nodes.empty()) {
            out += "[]";
            continue;
        }
        out += "[\n";
        for (size_t i = 0; i < entry.nodes.size(); ++i) {
            out += std::string((depth + 2) * 2, ' ');
            renderJson(entry.nodes[i], depth + 2, out);
            if (i + 1 < entry.nodes.size()) out += ',';
            out += '\n';
        }
        out += inner + "]";
    }
    out += "\n" + indent + "}";
}

bool sameFile(const std::filesystem::path& left,
              const std::filesystem::path& right) {
    std::error_code error;
    if (std::filesystem::exists(left, error) &&
        std::filesystem::exists(right, error)) {
        return std::filesystem::equivalent(left, right, error) && !error;
    }
    const auto canonical = [](const std::filesystem::path& path) {
        std::error_code innerError;
        auto absolute = std::filesystem::absolute(path, innerError);
        if (innerError) absolute = path;
        return absolute.lexically_normal();
    };
    return canonical(left) == canonical(right);
}

} // namespace

int runAstCommand(const claw::workspace::LoadedProject& project,
                  bool json, const std::string& outputArg,
                  const std::string& diagnosticPath,
                  const std::string& source) {
    // Parse warnings (doc comments) go to stderr exactly as `claw
    // doc` prints them, so stdout and the output file stay a clean
    // listing; they never fail the dump.
    std::vector<claw::frontend::Diagnostic> warnings;
    for (const auto& unit : project.units) {
        auto unitWarnings = attachPath(unit.ast->warnings, unit.path);
        warnings.insert(warnings.end(),
                        std::make_move_iterator(unitWarnings.begin()),
                        std::make_move_iterator(unitWarnings.end()));
    }
    if (!warnings.empty()) {
        std::cerr << formatDiagnosticsWithSources(warnings, diagnosticPath,
                                                  source)
                  << "\n";
    }

    // Same module selection as hir/mir/lir: a project entered
    // through its root main.cat dumps every loaded module; a
    // module file or standalone file dumps that one module.
    const bool dumpWholeProject = project.structuredPackage &&
        project.units[project.entryIndex].path.filename() == "main.cat" &&
        project.units[project.entryIndex].path.parent_path()
                .lexically_normal() ==
            project.packageRoot.lexically_normal();
    std::vector<DumpNode> modules;
    if (dumpWholeProject) {
        for (const auto& unit : project.units) {
            modules.push_back(dumpModule(unit));
        }
    } else {
        modules.push_back(dumpModule(project.units[project.entryIndex]));
    }

    const bool toFile = !outputArg.empty();
    // Color belongs to the terminal text form only: --json and an
    // [output] file are always plain, whatever stdout is.
    const bool color = !json && !toFile && streamColorEnabled(false);
    std::string rendered;
    if (json) {
        rendered = "{\n  \"modules\": [";
        if (modules.empty()) {
            rendered += "]\n}\n";
        } else {
            rendered += "\n";
            for (size_t i = 0; i < modules.size(); ++i) {
                rendered += "    ";
                renderJson(modules[i], 2, rendered);
                if (i + 1 < modules.size()) rendered += ',';
                rendered += '\n';
            }
            rendered += "  ]\n}\n";
        }
    } else {
        for (const auto& module : modules) {
            renderText(module, 0, color, rendered);
        }
    }

    if (!toFile) {
        std::cout << rendered;
        return 0;
    }

    // An explicit [output] may replace the regular file it names
    // (a symlink there is followed to its target, link preserved),
    // but never a source/input file -- the same rule `claw build`
    // states for its explicit output.
    const std::filesystem::path outputPath = resolveOutputPath(outputArg);
    std::vector<std::filesystem::path> protectedPaths;
    for (const auto& unit : project.units) {
        protectedPaths.push_back(unit.path);
    }
    if (project.configPath.has_value()) {
        protectedPaths.push_back(*project.configPath);
    }
    protectedPaths.push_back(project.inputPath);
    for (const auto& protectedPath : protectedPaths) {
        if (sameFile(outputPath, protectedPath)) {
            std::cerr << cliErrorPrefix() << "'claw ast' output '"
                      << outputArg
                      << "' is a source/input file; choose a different "
                         "output path\n"
                      << cliHelpPrefix()
                      << "the AST listing is never written over the "
                         "program it describes\n";
            return 1;
        }
    }
    std::error_code error;
    if (std::filesystem::is_directory(outputPath, error)) {
        std::cerr << cliErrorPrefix() << "cannot write AST output '"
                  << outputArg << "': it is a folder\n"
                  << cliHelpPrefix()
                  << "name a file for [output], or omit it to print to "
                     "stdout\n";
        return 1;
    }
    std::ofstream output(outputPath, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::cerr << cliErrorPrefix() << "cannot write AST output '"
                  << outputArg
                  << "': the file could not be opened for writing\n"
                  << cliHelpPrefix()
                  << "check the folder exists and is writable, or omit "
                     "[output] to print to stdout\n";
        return 1;
    }
    output << rendered;
    output.close();
    if (!output) {
        std::cerr << cliErrorPrefix() << "cannot write AST output '"
                  << outputArg << "': writing failed\n"
                  << cliHelpPrefix()
                  << "check the folder exists and is writable, or omit "
                     "[output] to print to stdout\n";
        return 1;
    }
    return 0;
}

} // namespace driver_detail

} // namespace claw::driver
