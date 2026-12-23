#include "claw_ir/mir/mir_internal.h"

// Sealed MIR fallbacks: the named internal error every unhandled
// lowering path throws, the binary operator name table, and the
// call-target spelling. Split from mir_helpers.cpp so the seal
// surface stays in one auditable place.

namespace claw::frontend {

using namespace mir_detail;

namespace mir_detail {

[[noreturn]] void throwMirInternal(SourceSpan span, std::string_view what) {
    throw DiagnosticError(
        "internal error: unhandled MIR " + std::string(what),
        {Diagnostic("mir",
                    "internal error: MIR has no lowering for this " +
                        std::string(what) +
                        ". This is a compiler bug, not a problem "
                        "in your code; please report it with the source "
                        "that triggered it.",
                    span)});
}

std::string binaryOpName(const std::string& op, SourceSpan span) {
    if (op == "+") return "add";
    if (op == "-") return "sub";
    if (op == "*") return "mul";
    if (op == "/") return "div";
    if (op == "%") return "rem";
    if (op == "==") return "eq";
    if (op == "!=") return "neq";
    if (op == "<") return "lt";
    if (op == "<=") return "lte";
    if (op == ">") return "gt";
    if (op == ">=") return "gte";
    if (op == "&") return "bit_and";
    if (op == "|") return "bit_or";
    if (op == "^") return "bit_xor";
    if (op == "<<") return "shift_left";
    if (op == ">>") return "shift_right";
    if (op == "..") return "range_exclusive";
    if (op == "..=") return "range_inclusive";
    if (op == "in") return "in";
    // `and`/`or`/`is` lower before this point and compound
    // assignment strips to the operators above, so an unknown
    // spelling here is a lowering gap, not a user error. The old
    // "op" placeholder silently misnamed the instruction.
    throwMirInternal(span, "binary operator '" + op + "'");
}

namespace {

// Type-argument spelling inside an indexed callee: a type name, an
// integer size (`Pool[Node, 4]` arrives as a tuple index), or a
// tuple of those. Empty when the node is none of those.
std::string calleeIndexText(const Expr* expr) {
    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        return ident->name;
    }
    if (auto* integer = dynamic_cast<const IntExpr*>(expr)) {
        return integer->value;
    }
    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        // Nested parameterized type: `Arena[Array[Int32, 2]].new()`.
        const std::string args = calleeIndexText(index->index.get());
        if (!args.empty()) {
            return calleeText(index->object.get()) + "[" + args + "]";
        }
        return {};
    }
    if (auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        std::string text;
        for (const auto& element : tuple->elements) {
            const std::string part = calleeIndexText(element.get());
            if (part.empty()) {
                return {};
            }
            if (!text.empty()) {
                text += ", ";
            }
            text += part;
        }
        return text;
    }
    if (auto* call = dynamic_cast<const CallExpr*>(expr)) {
        // `fn(A, B) -> R` type argument encoded by the parser as
        // a __fn_type_args marker (parameters first, return last):
        // `Arena[fn(Int32) -> Int32].new()`.
        const auto* marker = dynamic_cast<const IdentExpr*>(call->callee.get());
        if (marker && marker->name == "__fn_type_args" &&
            !call->args.empty()) {
            std::string text = "fn(";
            for (std::size_t i = 0; i + 1 < call->args.size(); ++i) {
                const std::string part = calleeIndexText(call->args[i].get());
                if (part.empty()) {
                    return {};
                }
                if (i != 0) {
                    text += ", ";
                }
                text += part;
            }
            const std::string result =
                calleeIndexText(call->args.back().get());
            if (result.empty()) {
                return {};
            }
            return text + ") -> " + result;
        }
        return {};
    }
    if (auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        const std::string inner = calleeIndexText(borrow->target.get());
        if (!inner.empty()) {
            return std::string(borrow->isMutable ? "ref mut " : "ref ") +
                inner;
        }
        return {};
    }
    return {};
}

} // namespace

std::string calleeText(const Expr* expr) {
    if (auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        return ident->name;
    }
    if (auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        return calleeText(member->object.get()) + "." + member->member;
    }
    if (auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        // Parameterized associated call: `Arena[Node].new()` /
        // `Pool[Node, 4].new()` spelled "<callee>.new" before.
        const std::string args = calleeIndexText(index->index.get());
        if (!args.empty()) {
            return calleeText(index->object.get()) + "[" + args + "]";
        }
    }
    // Closure-valued callees lower through the closure path and
    // method callees through their signature, so a target with no
    // name here is a lowering gap, not a user error.
    throwMirInternal(expr ? expr->span : SourceSpan{}, "call target");
}

} // namespace mir_detail

} // namespace claw::frontend
