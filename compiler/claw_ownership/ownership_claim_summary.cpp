#include "claw_ownership/ownership_claim_internal.h"

#include "claw_semantic/type_checking/sema.h"
#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cstdint>

namespace claw::frontend {

using namespace ownership_detail;

Summary OwnershipChecker::claimSummaryIn(const Expr* expr,
                                         const ClaimEnv& env,
                                         size_t depth) const {
    if (!expr || depth > 512) {
        return unknownClaimSummary();
    }
    const ResolvedType type = typeOfExpr(expr);
    if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
        if (const auto* found = env.values.find(ident->name);
            found) {
            return found->has_value() ? **found
                                             : unknownClaimSummary();
        }
        if (!ident->backendBindingKey.empty()) {
            if (const auto found = claimSummaryByKey.find(
                    ident->backendBindingKey);
                found != claimSummaryByKey.end()) {
                return found->second;
            }
            if (claimSummaryUnknownKeys.contains(
                    ident->backendBindingKey)) {
                return unknownClaimSummary();
            }
        }
        if (const auto found = claimSummaryByName.find(ident->name);
            found != claimSummaryByName.end()) {
            return found->second;
        }
        // A named function is only called, never a value;
        // a plain owned value holds no closure claim.
        return typeContainsFnDeep(type) ? unknownClaimSummary()
                                        : Summary{};
    }
    if (const auto* closure =
            dynamic_cast<const ClosureExpr*>(expr)) {
        ClaimEnv bodyEnv = env;
        std::set<std::string> ownPlaceholderIds;
        for (size_t i = 0; i < closure->params.size(); ++i) {
            const ClosureParam& param = closure->params[i];
            // A closure parameter is symbolic, not
            // unknown: calling it records a call
            // dependency on this closure's argument at
            // that index, composed at the call site
            // with the actual closure handed over.
            Summary symbolic;
            Summary::ClaimDep seed;
            seed.input = i;
            seed.identityPlaceholder = true;
            seed.placeholderId =
                "closure-param:" +
                std::to_string(reinterpret_cast<uintptr_t>(
                    closure)) +
                ":" + param.name;
            ownPlaceholderIds.insert(seed.placeholderId);
            symbolic.callDeps[""][1].insert(std::move(seed));
            bodyEnv.values[param.name] = std::move(symbolic);
            bodyEnv.views[param.name] = std::nullopt;
        }
        // Claim events the body itself makes when this
        // closure is called, whatever it returns: a
        // scalar-returning claimer (`|| claim_len()`,
        // a block that takes and returns a length)
        // claims at depth 1 exactly as a
        // handle-returning one does. Nested closure
        // bodies are not walked -- their claim happens
        // when they are called, named by their own
        // summary -- except an immediately called
        // literal, whose call event names it.
        std::function<void(const BlockStmt*, Summary&)> collectBlock;
        const std::function<void(const Expr*, Summary&)> collectExpr =
            [&](const Expr* expr, Summary& out) {
            if (!expr || out.unknown) {
                return;
            }
            if (const auto* call =
                    dynamic_cast<const CallExpr*>(expr)) {
                const Summary event = claimEventSummaryIn(
                    call, bodyEnv, depth + 1);
                // A builtin method (`len`, `push`) makes
                // no static claim of its own; its
                // unproven summary must not poison the
                // closure summary, or every scalar
                // claimer ending in `.len()` stays
                // unknown and unseeded. The claim routes
                // a builtin does have (`take`, extraction)
                // name their root in the event above.
                const auto method =
                    resolveMethodSignature(call->callee.get());
                if (!event.unknown ||
                    !(method.has_value() && method->isBuiltin)) {
                    unionClaimSummary(out, event);
                }
                if (!dynamic_cast<const ClosureExpr*>(
                        call->callee.get())) {
                    collectExpr(call->callee.get(), out);
                }
                for (const auto& arg : call->args) {
                    collectExpr(arg.get(), out);
                }
                return;
            }
            if (dynamic_cast<const ClosureExpr*>(expr)) {
                return;
            }
            if (const auto* binary =
                    dynamic_cast<const BinaryExpr*>(expr)) {
                collectExpr(binary->left.get(), out);
                collectExpr(binary->right.get(), out);
            } else if (const auto* unary =
                           dynamic_cast<const UnaryExpr*>(expr)) {
                collectExpr(unary->operand.get(), out);
            } else if (const auto* member =
                           dynamic_cast<const MemberExpr*>(expr)) {
                collectExpr(member->object.get(), out);
            } else if (const auto* index =
                           dynamic_cast<const IndexExpr*>(expr)) {
                collectExpr(index->object.get(), out);
                collectExpr(index->index.get(), out);
            } else if (const auto* borrow =
                           dynamic_cast<const BorrowExpr*>(expr)) {
                collectExpr(borrow->target.get(), out);
            } else if (const auto* tuple =
                           dynamic_cast<const TupleExpr*>(expr)) {
                for (const auto& element : tuple->elements) {
                    collectExpr(element.get(), out);
                }
            } else if (const auto* array =
                           dynamic_cast<const ArrayExpr*>(expr)) {
                for (const auto& element : array->elements) {
                    collectExpr(element.get(), out);
                }
            } else if (const auto* shape =
                           dynamic_cast<const ShapeInitExpr*>(expr)) {
                for (const auto& field : shape->fields) {
                    collectExpr(field.value.get(), out);
                }
            } else if (const auto* fstring =
                           dynamic_cast<const FStringExpr*>(expr)) {
                for (const auto& part : fstring->parts) {
                    collectExpr(part.expr.get(), out);
                }
            } else if (const auto* ifExpr =
                           dynamic_cast<const IfExpr*>(expr)) {
                collectExpr(ifExpr->condition.get(), out);
                collectBlock(ifExpr->thenBlock.get(), out);
                collectBlock(ifExpr->elseBlock.get(), out);
            } else if (const auto* pick =
                           dynamic_cast<const PickExpr*>(expr)) {
                collectExpr(pick->value.get(), out);
                for (const PickBranch& branch : pick->branches) {
                    collectBlock(branch.body.get(), out);
                }
            }
        };
        collectBlock = [&](const BlockStmt* block, Summary& out) {
            if (!block || out.unknown) {
                return;
            }
            for (const auto& stmtPtr : block->statements) {
                const Stmt* stmt = stmtPtr.get();
                if (const auto* binding =
                        dynamic_cast<const BindingStmt*>(stmt)) {
                    collectExpr(binding->value.get(), out);
                } else if (const auto* assign =
                               dynamic_cast<const AssignStmt*>(stmt)) {
                    collectExpr(assign->target.get(), out);
                    collectExpr(assign->value.get(), out);
                } else if (const auto* ret =
                               dynamic_cast<const ReturnStmt*>(stmt)) {
                    collectExpr(ret->value.get(), out);
                } else if (const auto* exprStmt =
                               dynamic_cast<const ExprStmt*>(stmt)) {
                    collectExpr(exprStmt->expr.get(), out);
                } else if (const auto* nested =
                               dynamic_cast<const BlockStmt*>(stmt)) {
                    collectBlock(nested, out);
                } else if (const auto* scope =
                               dynamic_cast<const ScopeStmt*>(stmt)) {
                    collectBlock(scope->body.get(), out);
                } else if (const auto* ifStmt =
                               dynamic_cast<const IfStmt*>(stmt)) {
                    collectExpr(ifStmt->condition.get(), out);
                    collectBlock(ifStmt->thenBlock.get(), out);
                    collectBlock(ifStmt->elseBlock.get(), out);
                } else if (const auto* loop =
                               dynamic_cast<const LoopStmt*>(stmt)) {
                    collectExpr(loop->condition.get(), out);
                    collectBlock(loop->body.get(), out);
                } else if (const auto* scan =
                               dynamic_cast<const ScanStmt*>(stmt)) {
                    collectExpr(scan->iterable.get(), out);
                    collectBlock(scan->body.get(), out);
                } else if (const auto* tryStmt =
                               dynamic_cast<const TryStmt*>(stmt)) {
                    collectExpr(tryStmt->expr.get(), out);
                    collectBlock(tryStmt->failBlock.get(), out);
                } else if (const auto* pick =
                               dynamic_cast<const PickStmt*>(stmt)) {
                    collectExpr(pick->value.get(), out);
                    for (const PickBranch& branch : pick->branches) {
                        collectBlock(branch.body.get(), out);
                    }
                }
                if (out.unknown) {
                    return;
                }
            }
        };
        std::vector<Summary> returns;
        if (closure->bodyExpr) {
            const ResolvedType resultType =
                typeOfExpr(closure->bodyExpr.get());
            Summary summary;
            if (typeContainsFnDeep(resultType) ||
                resultType.isGeneric) {
                summary = shiftedUpClaimSummary(claimSummaryIn(
                    closure->bodyExpr.get(), bodyEnv, depth + 1));
            } else if (resultType.isView() ||
                       isBorrowCarrierType(resultType)) {
                summary = claimEventSummaryIn(
                    closure->bodyExpr.get(), bodyEnv, depth + 1);
                // A view result carries the viewed
                // value's claim summary (`|x| ref x`
                // returning `ref Holder`): the body's
                // own-parameter dependency at depth 1
                // (calling the parameter claims) becomes
                // a depth-0 dependency of the result
                // value, composed with the actual
                // argument at the call site. Without it
                // a generic accessor returning
                // `ref Holder` lost the holder's
                // claiming field and a loop claiming
                // through it passed `check` to abort
                // `already taken`.
                Summary viewed = claimSummaryIn(
                    closure->bodyExpr.get(), bodyEnv,
                    depth + 1);
                for (auto& [path, byDepth] :
                     viewed.callDeps) {
                    const auto depthIt =
                        byDepth.find(1);
                    if (depthIt == byDepth.end()) {
                        continue;
                    }
                    std::set<Summary::ClaimDep> own;
                    for (const Summary::ClaimDep& dep :
                         depthIt->second) {
                        if (ownPlaceholderIds.contains(
                                dep.placeholderId)) {
                            own.insert(dep);
                        }
                    }
                    if (!own.empty()) {
                        summary.callDeps[path][0].insert(
                            own.begin(), own.end());
                    }
                }
                summary.unknown =
                    summary.unknown || viewed.unknown;
            }
            Summary events;
            collectExpr(closure->bodyExpr.get(), events);
            unionClaimSummary(summary, events);
            returns.push_back(std::move(summary));
        } else if (closure->bodyBlock) {
            claimEnvBlock(closure->bodyBlock.get(), bodyEnv,
                          returns, depth + 1, true);
            Summary events;
            collectBlock(closure->bodyBlock.get(), events);
            returns.push_back(std::move(events));
        } else {
            return unknownClaimSummary();
        }
        if (returns.empty()) {
            return unknownClaimSummary();
        }
        Summary merged;
        for (const Summary& part : returns) {
            unionClaimSummary(merged, part);
        }
        routeClosureClaimDeps(merged, ownPlaceholderIds);
        merged.closureOrigins = {std::to_string(
            reinterpret_cast<uintptr_t>(closure))};
        return merged;
    }
    if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
        // A recorded place summary (`holder.f` stored
        // through a field assignment) wins over deriving
        // from the root value.
        const Expr* root = expr;
        std::string path;
        while (const auto* inner =
                   dynamic_cast<const MemberExpr*>(root)) {
            path = "." + inner->member + path;
            root = inner->object.get();
        }
        if (const auto* rootIdent =
                dynamic_cast<const IdentExpr*>(root);
            rootIdent && !rootIdent->backendBindingKey.empty()) {
            const std::string key =
                rootIdent->backendBindingKey + "|" + path;
            if (const auto found = claimSummaryByKey.find(key);
                found != claimSummaryByKey.end()) {
                return found->second;
            }
            if (claimSummaryUnknownKeys.contains(key)) {
                return unknownClaimSummary();
            }
        }
        return claimSummaryAtPath(
            claimSummaryIn(member->object.get(), env, depth + 1),
            "." + member->member);
    }
    if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
        std::optional<size_t> literalIndex;
        if (const auto* literal =
                dynamic_cast<const IntExpr*>(index->index.get());
            literal && !literal->value.empty() &&
            std::all_of(literal->value.begin(),
                        literal->value.end(),
                        [](char c) { return c >= '0' && c <= '9'; })) {
            literalIndex = static_cast<size_t>(
                std::stoull(literal->value));
        }
        return claimSummaryAtElement(
            claimSummaryIn(index->object.get(), env, depth + 1),
            literalIndex);
    }
    if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
        return claimSummaryIn(borrow->target.get(), env, depth + 1);
    }
    if (const auto* shape = dynamic_cast<const ShapeInitExpr*>(expr)) {
        Summary merged;
        for (const ShapeInitField& field : shape->fields) {
            if (!field.value ||
                !typeMayCarryClaim(
                    typeOfExpr(field.value.get()))) {
                continue;
            }
            unionClaimSummary(merged,
                      prefixedClaimSummary(claimSummaryIn(field.value.get(), env,
                                              depth + 1),
                               "." + field.name));
        }
        return merged;
    }
    if (const auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
        Summary merged;
        for (size_t i = 0; i < tuple->elements.size(); ++i) {
            if (!typeMayCarryClaim(
                    typeOfExpr(tuple->elements[i].get()))) {
                continue;
            }
            unionClaimSummary(merged,
                      prefixedClaimSummary(claimSummaryIn(
                                   tuple->elements[i].get(), env,
                                   depth + 1),
                               "." + std::to_string(i)));
        }
        return merged;
    }
    if (const auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
        Summary merged;
        for (size_t i = 0; i < array->elements.size(); ++i) {
            const auto& element = array->elements[i];
            if (!typeMayCarryClaim(typeOfExpr(element.get()))) {
                continue;
            }
            // A vec/array literal knows each element's
            // index; a set/map literal does not name the
            // slot a later extraction reads.
            const std::string prefix =
                array->isSet || array->isMap
                    ? "[]"
                    : "[]" + std::to_string(i);
            unionClaimSummary(merged,
                      prefixedClaimSummary(claimSummaryIn(element.get(), env,
                                              depth + 1),
                               prefix));
        }
        return merged;
    }
    if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
        Summary merged;
        for (const BlockStmt* branch :
             {ifExpr->thenBlock.get(), ifExpr->elseBlock.get()}) {
            const Expr* tail = claimBranchTail(branch);
            if (!tail) {
                return unknownClaimSummary();
            }
            // Walk the branch so locals it builds (and
            // stores into) are in the env its tail reads:
            // `if c { var q = Queue.default(); q.push(m);
            // q }` keeps the element claim.
            ClaimEnv branchEnv = env;
            std::vector<Summary> discarded;
            claimEnvBlock(branch, branchEnv, discarded,
                          depth + 1, false);
            unionClaimSummary(
                merged,
                claimSummaryIn(tail, branchEnv, depth + 1));
        }
        return merged;
    }
    if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
        if (pick->branches.empty()) {
            return unknownClaimSummary();
        }
        const Summary scrutinee = claimSummaryIn(
            pick->value.get(), env, depth + 1);
        Summary merged;
        for (const PickBranch& branch : pick->branches) {
            const Expr* tail = claimBranchTail(branch.body.get());
            if (!tail) {
                return unknownClaimSummary();
            }
            ClaimEnv branchEnv = env;
            for (const std::string& name : branch.bindings) {
                Summary payload =
                    claimSummaryAtPath(scrutinee, "[]");
                branchEnv.values[name] = std::move(payload);
            }
            std::vector<Summary> discarded;
            claimEnvBlock(branch.body.get(), branchEnv,
                          discarded, depth + 1, false);
            unionClaimSummary(
                merged,
                claimSummaryIn(tail, branchEnv, depth + 1));
        }
        return merged;
    }
    if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
        // Carrier constructors pass the payload summary
        // through under the element path.
        if (semantic) {
            const auto ctor =
                semantic->result().choiceConstructors.find(expr);
            if (ctor != semantic->result().choiceConstructors.end() &&
                !call->args.empty()) {
                Summary merged;
                for (size_t i = 0; i < call->args.size(); ++i) {
                    if (!typeMayCarryClaim(
                            typeOfExpr(call->args[i].get()))) {
                        continue;
                    }
                    unionClaimSummary(
                        merged,
                        prefixedClaimSummary(
                            claimSummaryIn(call->args[i].get(),
                                           env, depth + 1),
                            call->args.size() == 1
                                ? std::string("[]")
                                : "[]." + std::to_string(i)));
                }
                return merged;
            }
        }
        // Builtin container extraction: the element/payload
        // claim summary rides the receiver summary at the
        // element path, rebased to wherever the result
        // spells it. A builtin has no signature summary, so
        // without this every extraction (`span()`, `pop()`,
        // `get`/`get_mut`/`try_get`, `replace`, `remove`,
        // an `insert` handing the old value back) read as
        // unknown/empty and a second live claim through
        // the extracted closure passed `check` to panic
        // `already taken` at runtime. Only the builtin
        // receiver types take this path; a user method
        // spelled `pop` on another type keeps its own
        // signature summary below.
        if (const auto* member = dynamic_cast<const MemberExpr*>(
                call->callee.get())) {
            const std::string& method = member->member;
            const ResolvedType receiverType =
                typeOfExpr(member->object.get());
            const std::string& receiver = receiverType.name;
            const bool containerReceiver =
                receiver == "Vec" || receiver == "Array" ||
                receiver == "Span" || receiver == "Queue" ||
                receiver == "Map" || receiver == "Set" ||
                receiver == "Arena" || receiver == "Pool" ||
                receiver == "Anchor";
            // Associated constructors of an empty container
            // hold no closure yet: proven empty, not unknown
            // (an unknown here poisoned the binding, so a
            // later `push`/`alloc` store could never stamp
            // the element claim). `Anchor.new(value)` wraps
            // its payload at the element path.
            if (const auto* objectIdent =
                    dynamic_cast<const IdentExpr*>(
                        member->object.get());
                objectIdent &&
                !env.values.contains(objectIdent->name) &&
                objectIdent->backendBindingKey.empty() &&
                (method == "default" || method == "new") &&
                (objectIdent->name == "Vec" ||
                 objectIdent->name == "Array" ||
                 objectIdent->name == "Queue" ||
                 objectIdent->name == "Map" ||
                 objectIdent->name == "Set" ||
                 objectIdent->name == "Arena" ||
                 objectIdent->name == "Pool" ||
                 objectIdent->name == "Anchor")) {
                if (objectIdent->name == "Anchor" &&
                    call->args.size() == 1) {
                    return prefixedClaimSummary(
                        claimSummaryIn(call->args.front().get(),
                                       env, depth + 1),
                        "[]");
                }
                return Summary{};
            }
            if (containerReceiver) {
                if ((method == "insert" ||
                     method == "replace") &&
                    env.values.empty()) {
                    const auto snapshot =
                        claimOldValueSummary.find(call);
                    if (snapshot !=
                        claimOldValueSummary.end()) {
                        return snapshot->second;
                    }
                }
                const Summary receiverSummary = claimSummaryIn(
                    member->object.get(), env, depth + 1);
                // Result spells the element at its own root:
                // `get`/`get_mut` on Arena/Pool/Anchor hand
                // back `ref T`, `replace` the old element.
                if ((method == "get" || method == "get_mut") &&
                    (receiver == "Arena" || receiver == "Pool" ||
                     receiver == "Anchor")) {
                    return claimSummaryAtPath(receiverSummary,
                                              "[]");
                }
                if (method == "replace" &&
                    (receiver == "Vec" || receiver == "Array")) {
                    std::optional<size_t> literalIndex;
                    if (!call->args.empty()) {
                        if (const auto* literal =
                                dynamic_cast<const IntExpr*>(
                                    call->args.front().get());
                            literal &&
                            !literal->value.empty() &&
                            std::all_of(
                                literal->value.begin(),
                                literal->value.end(),
                                [](char c) {
                                    return c >= '0' && c <= '9';
                                })) {
                            literalIndex =
                                static_cast<size_t>(std::stoull(
                                    literal->value));
                        }
                    }
                    return claimSummaryAtElement(receiverSummary,
                                                 literalIndex);
                }
                // Result spells the element under its payload
                // path, exactly where the receiver summary
                // already keeps it: `pop`/`remove`/`insert`
                // (old value) and Map `get`/`get_mut` return
                // `Maybe[...]`, Arena/Pool `try_get` returns
                // `Result[ref T, ...]`, and `span()` keeps
                // the element path for indexing.
                if (method == "span" &&
                    (receiver == "Vec" || receiver == "Array" ||
                     receiver == "Span")) {
                    return receiverSummary;
                }
                if (method == "try_span" &&
                    (receiver == "Vec" || receiver == "Array" ||
                     receiver == "Span")) {
                    return prefixedClaimSummary(receiverSummary,
                                                "[]");
                }
                if (method == "pop" &&
                    (receiver == "Vec" || receiver == "Queue")) {
                    return receiverSummary;
                }
                if ((method == "get" || method == "get_mut" ||
                     method == "remove" || method == "insert") &&
                    receiver == "Map") {
                    return receiverSummary;
                }
                if ((method == "try_get" ||
                     method == "try_get_mut") &&
                    (receiver == "Arena" || receiver == "Pool")) {
                    return receiverSummary;
                }
                // `try_push` hands the argument back under
                // the payload path when it cannot store it.
                if (method == "try_push" &&
                    (receiver == "Vec" || receiver == "Queue") &&
                    call->args.size() == 1) {
                    return prefixedClaimSummary(
                        claimSummaryIn(call->args.front().get(),
                                       env, depth + 1),
                        "[]");
                }
                if (method == "clone") {
                    return receiverSummary;
                }
                // Storing/scalar builtin results hold no
                // closure claim of their own; the store
                // itself is recorded on the receiver place
                // by the statement/call walks.
                if (method == "push" || method == "alloc" ||
                    method == "try_alloc" || method == "reset" ||
                    method == "len" || method == "chars_count" || method == "is_empty" ||
                    method == "capacity" ||
                    method == "contains" ||
                    (method == "insert" && receiver == "Set") ||
                    (method == "remove" && receiver == "Set") ||
                    method == "truncate" || method == "clear" ||
                    method == "reserve" || method == "try_reserve" ||
                    method == "shrink_to_fit" ||
                    method == "take") {
                    return Summary{};
                }
            }
        }
        const FunctionSignature* signature =
            resolveCallSignature(call->callee.get());
        const auto methodSignature =
            resolveMethodSignature(call->callee.get());
        const FunctionSignature* sig =
            methodSignature.has_value() ? &methodSignature->function
                                        : signature;
        if (sig) {
            const std::vector<Summary> inputs = claimCallInputs(
                call, methodSignature, env, depth + 1);
            const auto bindings =
                claimCallTypeBindings(call, sig, methodSignature);
            if (const auto summary =
                    claimSummaryForSignature(sig)) {
                return applyClaimSummary(*summary, inputs,
                                         &bindings);
            }
            // A bound dispatch (`x.make()` on a generic
            // receiver) names the contract, method, and
            // receiver pattern; the instantiation
            // resolves the one admitted implementation.
            if (const auto* member = dynamic_cast<const MemberExpr*>(
                    call->callee.get())) {
                if (const auto dispatch = dispatchSummaryForCall(
                        call, sig, methodSignature, inputs,
                        typeOfExpr(member->object.get()))) {
                    return substituteClaimSummaryTypes(
                        *dispatch, claimTypeBindings);
                }
            }
            // An imported maker without a summary, or a
            // builtin: unknown provenance, never guessed.
            return typeContainsFnDeep(type) || type.isGeneric
                ? unknownClaimSummary()
                : Summary{};
        }
        // Calling a closure value that returns a closure:
        // shift its summary down one depth. The identity
        // dependency on the callee itself (a `fn`
        // parameter seed) records this call's arguments,
        // exactly as the claim event of the same call
        // does: a generic accessor returning what its
        // extractor parameter returns
        // (`get_any[T, U](h: ref T, get: fn(ref T) -> U)
        // -> U { return get(ref h) }`) otherwise lost
        // which holder the extractor was invoked on, so
        // the returned claimer/holder carried no claim
        // root and a second live claim through it passed
        // `check` to abort `already taken`, while the
        // direct extractor call was CAT0202.
        const Summary calleeSummary = claimSummaryIn(
            call->callee.get(), env, depth + 1);
        Summary result =
            shiftedDownClaimSummary(calleeSummary);
        // Depth-0 own-closure dependencies name the
        // viewed result value itself (`|x| ref x`):
        // the result summary is the actual argument
        // subvalue's summary.
        for (const auto& [path, byDepth] :
             calleeSummary.callDeps) {
            const auto depthIt = byDepth.find(0);
            if (depthIt == byDepth.end()) {
                continue;
            }
            for (const Summary::ClaimDep& dep :
                 depthIt->second) {
                const bool ownClosureDep =
                    dep.placeholderId.starts_with(
                        "closure-param:") &&
                    [&]() {
                        const std::string rest =
                            dep.placeholderId.substr(14);
                        const size_t colon =
                            rest.find(':');
                        return colon !=
                                   std::string::npos &&
                               calleeSummary
                                   .closureOrigins
                                   .contains(rest.substr(
                                       0, colon));
                    }();
                if (!ownClosureDep ||
                    dep.input >= call->args.size()) {
                    continue;
                }
                unionClaimSummary(
                    result,
                    prefixedClaimSummary(
                        claimSummaryAtPath(
                            claimSummaryIn(
                                call->args[dep.input]
                                    .get(),
                                env, depth + 1),
                            dep.path),
                        path));
            }
        }
        if (const auto pathIt = result.paramDeps.find("");
            pathIt != result.paramDeps.end()) {
            if (const auto depthIt = pathIt->second.find(0);
                depthIt != pathIt->second.end()) {
                std::vector<Summary> argSummaries;
                for (const auto& arg : call->args) {
                    argSummaries.push_back(claimSummaryIn(
                        arg.get(), env, depth + 1));
                }
                std::set<Summary::ClaimDep> recorded;
                for (auto dep : depthIt->second) {
                    if (dep.identityPlaceholder &&
                        dep.args.empty()) {
                        dep.identityPlaceholder = false;
                        dep.args = argSummaries;
                    }
                    recorded.insert(std::move(dep));
                }
                depthIt->second = std::move(recorded);
            }
        }
        // A concrete callee's call dependencies name
        // this call's arguments (`get(ref h)` where the
        // seeded extractor `|x| x.f` claims through its
        // argument's field when the result is called):
        // compose them with the actual argument
        // summaries now, at the depth the result claims
        // at. Leaving them for the outer call composed
        // them with that call's arguments instead, the
        // dependency input fell out of range, and the
        // claim vanished into an unknown event with no
        // root -- a loop/scan repeating the extractor
        // claim, and two live extractor claims, passed
        // `check` and aborted `already taken`.
        if (!result.callDeps.empty()) {
            std::vector<Summary> argSummaries;
            for (const auto& arg : call->args) {
                argSummaries.push_back(claimSummaryIn(
                    arg.get(), env, depth + 1));
            }
            Summary composed;
            composed.unknown = result.unknown;
            composed.claims = result.claims;
            composed.paramDeps = result.paramDeps;
            composed.dispatches = result.dispatches;
            composed.closureOrigins =
                result.closureOrigins;
            for (const auto& [path, byDepth] :
                 result.callDeps) {
                for (const auto& [depDepth, deps] :
                     byDepth) {
                    std::set<Summary::ClaimDep> concrete;
                    for (const Summary::ClaimDep& dep :
                         deps) {
                        // A closure-parameter placeholder
                        // naming a literal this callee may
                        // be (`|x| x`, `|x| x.f` seeded as
                        // the extractor) is bound by this
                        // call's arguments and composes
                        // now. One naming a nested literal
                        // (`|| |f| apply(f)`) is bound by
                        // the next call of the returned
                        // value; composing it here lost
                        // its claim or invented an
                        // unknown. An enclosing
                        // fn-parameter placeholder stays
                        // for that namespace.
                        const bool ownClosureDep =
                            dep.placeholderId.starts_with(
                                "closure-param:") &&
                            [&]() {
                                const std::string rest =
                                    dep.placeholderId.substr(
                                        14);
                                const size_t colon =
                                    rest.find(':');
                                return colon !=
                                           std::string::
                                               npos &&
                                       result
                                           .closureOrigins
                                           .contains(
                                               rest.substr(
                                                   0,
                                                   colon));
                            }();
                        if (depDepth >= 1 &&
                            ownClosureDep &&
                            dep.input <
                                argSummaries.size()) {
                            // The result value is the
                            // argument subvalue itself
                            // (`|x| x.f`, `|x| ref x`):
                            // its whole summary rides the
                            // result, shifted to the depth
                            // this dependency claims at.
                            // Composing only the root
                            // claim lost a viewed Holder's
                            // claiming field.
                            Summary subvalue =
                                claimSummaryAtPath(
                                    argSummaries[dep.input],
                                    dep.path);
                            for (size_t shift = 1;
                                 shift < depDepth;
                                 ++shift) {
                                subvalue =
                                    shiftedUpClaimSummary(
                                        subvalue);
                            }
                            unionClaimSummary(
                                composed,
                                prefixedClaimSummary(
                                    subvalue, path));
                        } else if (depDepth >= 1 &&
                                   dep.placeholderId
                                       .empty()) {
                            concrete.insert(dep);
                        } else {
                            composed.callDeps[path]
                                             [depDepth]
                                .insert(dep);
                        }
                    }
                    if (!concrete.empty()) {
                        unionClaimSummary(
                            composed,
                            prefixedClaimSummary(
                                applyClaimCallDeps(
                                    concrete,
                                    argSummaries,
                                    depDepth),
                                path));
                    }
                }
            }
            result = std::move(composed);
        }
        return result;
    }
    if (const auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
        const FunctionSignature* signature =
            resolveOperatorSignature(binary);
        if (signature) {
            if (const auto summary =
                    claimSummaryForSignature(signature)) {
                return applyClaimSummary(
                    *summary,
                    {claimSummaryIn(binary->left.get(), env,
                                    depth + 1),
                     claimSummaryIn(binary->right.get(), env,
                                    depth + 1)});
            }
        }
        return typeContainsFnDeep(type) ? unknownClaimSummary()
                                        : Summary{};
    }
    return typeContainsFnDeep(type) ? unknownClaimSummary() : Summary{};
}

namespace ownership_detail {

// The stored argument of a builtin container store call,
// or nullptr when the call is not one. `insert`/`replace`
// store their second argument (the value/new element);
// the rest store the first.
const Expr* containerStoreArg(const CallExpr* call,
                              const MemberExpr*& memberOut) {
    memberOut = dynamic_cast<const MemberExpr*>(
        call->callee.get());
    if (!memberOut) {
        return nullptr;
    }
    const std::string& method = memberOut->member;
    const bool store = method == "push" ||
        method == "try_push" || method == "alloc" ||
        method == "try_alloc" || method == "insert" ||
        method == "replace";
    if (!store || call->args.empty()) {
        return nullptr;
    }
    if ((method == "insert" || method == "replace") &&
        call->args.size() > 1) {
        return call->args[1].get();
    }
    return call->args.front().get();
}

bool isContainerReceiverName(const std::string& name) {
    return name == "Vec" || name == "Array" ||
        name == "Span" || name == "Queue" || name == "Map" ||
        name == "Set" || name == "Arena" || name == "Pool";
}

// Root binding name and claim place path of a receiver
// place (`holder.fs`, `rows[0]`, `ref mut queue`).
bool receiverPlace(const Expr* expr, std::string& rootName,
                   std::string& path,
                   const IdentExpr*& rootIdent) {
    path.clear();
    const Expr* root = expr;
    while (root) {
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(root)) {
            path = "." + member->member + path;
            root = member->object.get();
        } else if (const auto* index =
                       dynamic_cast<const IndexExpr*>(root)) {
            path = "[]" + path;
            root = index->object.get();
        } else if (const auto* borrow =
                       dynamic_cast<const BorrowExpr*>(root)) {
            root = borrow->target.get();
        } else {
            break;
        }
    }
    rootIdent = dynamic_cast<const IdentExpr*>(root);
    if (!rootIdent) {
        return false;
    }
    rootName = rootIdent->name;
    return true;
}

} // namespace ownership_detail

} // namespace claw::frontend
