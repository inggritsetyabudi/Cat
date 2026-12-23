#include "claw_ownership/ownership_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"


namespace claw::frontend {

using namespace ownership_detail;

void OwnershipChecker::checkCallExpr(CallExpr* call) {
    if (isArenaStaticCall(call->callee.get())) {
        // Arena[T].new() takes no value arguments; the encoded type
        // argument is not a value expression to ownership-check.
        return;
    }
    const auto methodSignature = resolveMethodSignature(call->callee.get());
    // An owned receiver is checked below in its consuming context. Traversing
    // the callee here as well would evaluate a temporary receiver's arguments
    // twice, spuriously consuming an owned argument for a second time.
    if (!methodSignature.has_value() || !methodSignature->receiverType.isOwned()) {
        checkExpr(call->callee.get(), false);
    }

    if (semantic != nullptr) {
        const auto constructorIt = semantic->result().choiceConstructors.find(call);
        if (constructorIt != semantic->result().choiceConstructors.end()) {
            for (auto& arg : call->args) {
                if (arg) {
                    const ResolvedType argType = typeOfExpr(arg.get());
                    checkExpr(arg.get(), argType.isOwned());
                }
            }
            return;
        }
    }

    if (isAnchorStaticConstructorCall(call->callee.get())) {
        for (auto& arg : call->args) {
            checkExpr(arg.get(), true);
        }
        return;
    }

    const FunctionSignature* signature = resolveCallSignature(call->callee.get());
    if (!signature && !methodSignature.has_value()) {
        // Calling a closure / fn-typed value: owned parameters
        // consume their arguments, borrowed parameters do not.
        const ResolvedType calleeType = typeOfExpr(call->callee.get());
        for (size_t i = 0; i < call->args.size(); ++i) {
            const bool consume = calleeType.name == "Fn" &&
                i + 1 < calleeType.params.size() &&
                calleeType.params[i].isOwned();
            checkExpr(call->args[i].get(), consume);
        }
        return;
    }

    struct BorrowedArg {
        Expr* expr;
        ResolvedType type;
        bool spanReceiver = false;
    };
    std::vector<BorrowedArg> borrowedArgs;
    if (methodSignature.has_value()) {
        if (auto* member = dynamic_cast<MemberExpr*>(call->callee.get())) {
            if (methodSignature->receiverType.isView()) {
                const bool spanReceiver = methodSignature->isBuiltin &&
                    (methodSignature->name == "span" ||
                     methodSignature->name == "try_span");
                if (spanReceiver) {
                    acquireView(member->object.get(), methodSignature->receiverType, spanReceiver);
                } else {
                    acquireReceiverView(member->object.get(), methodSignature->receiverType);
                }
                borrowedArgs.push_back({member->object.get(), methodSignature->receiverType, spanReceiver});
            } else if (methodSignature->receiverType.isOwned()) {
                // An owned receiver is passed by value. Consume the complete
                // receiver binding; do not attempt field-level bookkeeping
                // (partial moves remain unsupported by the MemberExpr guard).
                checkExpr(member->object.get(), true);
            }
        }
        signature = &methodSignature->function;
    }

    for (size_t i = 0; i < call->args.size(); ++i) {
        const ResolvedType paramType = i < signature->paramTypes.size() ? signature->paramTypes[i] : makeUnknownType();
        Expr* arg = call->args[i].get();

        if (isBorrowCarrierType(paramType)) {
            // Evaluate the argument first, then acquire its
            // borrow: the argument value (and the borrow it
            // carries) only exists once evaluation finishes.
            // A downgrade temporary nested in this call
            // (`read_all(downgrade(ref mut other))`) therefore
            // ends its inner `ref mut` source borrow before
            // the result `ref` token is acquired, instead of
            // conflicting with itself. The acquired token is
            // still held across the remaining arguments and
            // the call, so a later argument borrowing or
            // mutating the same owner still conflicts, and a
            // downgrade evaluated under an already-live shared
            // argument still conflicts inside its own call.
            checkExpr(arg, false);
            acquireView(arg, paramType);
            borrowedArgs.push_back({arg, paramType});
        } else {
            checkExpr(arg, paramType.isOwned());
        }
    }

    for (auto it = borrowedArgs.rbegin(); it != borrowedArgs.rend(); ++it) {
        if (it->spanReceiver) {
            releaseView(it->expr, it->type, it->spanReceiver);
        } else {
            releaseReceiverView(it->expr, it->type);
        }
    }
}

} // namespace claw::frontend
