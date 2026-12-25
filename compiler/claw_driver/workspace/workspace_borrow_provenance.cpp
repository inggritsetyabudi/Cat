#include "claw_driver/workspace/workspace_internal.h"

#include "claw_frontend/ast/ast.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <set>
#include <unordered_set>
#include <utility>

namespace claw::workspace {

using namespace claw::frontend;

namespace workspace_detail {

namespace {

// Borrow provenance of a value inside a defining body: the set
// of parameter indices (counting `self` as 0 for a method) the
// value may borrow from. An empty known set is a static value
// borrowing no owner; `unknown` means the walk cannot prove
// the source and the caller must stay conservative.
struct Provenance {
    bool unknown = false;
    std::set<size_t> sources;
};

Provenance joinProvenance(Provenance left, const Provenance& right) {
    left.unknown = left.unknown || right.unknown;
    left.sources.insert(right.sources.begin(), right.sources.end());
    return left;
}

Provenance unknownProvenance() {
    Provenance value;
    value.unknown = true;
    return value;
}

// One tracked binding: its provenance plus the nominal type
// head (and first type argument head) when the walk knows it.
// The type head decides whose method a call resolves to: a
// same-named method on an imported or generic receiver must
// never be proven from a local sibling's body.
struct EnvValue {
    Provenance prov;
    std::string typeHead;
    std::string elemHead;
};

using ProvenanceEnv = std::unordered_map<std::string, EnvValue>;

// Builtin type names are case-insensitive on the surface;
// canonicalize so `vec[Int32]` and `Vec[Int32]` agree.
std::string canonicalHead(std::string name) {
    static const char* builtins[] = {
        "Vec", "Array", "Span", "String", "Str", "Arena", "Pool",
        "Id", "Maybe", "Result", "ArenaError", "Set", "Map",
        "Queue", "Anchor", "Range", "Bool", "Char", "Unit",
    };
    std::string lowered = name;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    for (const char* builtin : builtins) {
        std::string candidate = builtin;
        std::transform(candidate.begin(), candidate.end(),
                       candidate.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        if (lowered == candidate) {
            return builtin;
        }
    }
    return name;
}

std::pair<std::string, std::string> typeHeadsOfNode(
    const TypeNode* node, const std::string& selfType) {
    if (!node) {
        return {};
    }
    std::string head = node->name == "Self" ? selfType
                                            : canonicalHead(node->name);
    std::string elem;
    if (!node->params.empty() && node->params.front()) {
        const auto inner = typeHeadsOfNode(node->params.front().get(), selfType);
        elem = inner.first;
    }
    return {head, elem};
}

// Syntactic body walk proving which parameters a carrier
// return may borrow from, so an exported signature can
// carry the exact may-set (`view_of` borrows its argument,
// a branch merge borrows both parameters, `label` borrows
// nothing) instead of the conservative signature derivation
// that keeps every borrow-typed input borrowed. Anything the
// walk cannot classify is `unknown` and falls back to that
// conservative derivation; it never guesses a source. In
// particular a method call is only proven from a sibling body
// when the receiver's nominal type is known to be that
// sibling's impl type, and a builtin view constructor is only
// receiver-sourced when the receiver type is the builtin one;
// every other call joins all candidate owners.
class BodyProvenance {
public:
    BodyProvenance(const std::unordered_set<std::string>& statics,
                   const BorrowSiblingRegistry& methods,
                   const BorrowSiblingRegistry& functions,
                   const BorrowShapeFields& shapeFields)
        : statics(statics), methods(methods), functions(functions),
          shapeFields(shapeFields) {}

    // The proven return may-set: every parameter index
    // (counting `self` as 0) the returned carrier may
    // borrow from; an empty set is a proven static return.
    // Nullopt when the walk cannot prove the set. A
    // recursive sibling contributes the previous
    // iteration's set (least fixpoint from empty), so a
    // parameter no base return can reach stays out; the
    // set is claimed only once an iteration reproduces it.
    std::optional<std::set<size_t>> proveReturnSources(
        const FnDecl& fn, const std::string& selfType) {
        if (provingDepth > 0) {
            // A sibling call inside a walk: compute directly
            // against the current cycle seeds; the outermost
            // loop repeats until the top set stabilizes.
            return computeReturnSources(fn, selfType);
        }
        ++provingDepth;
        std::optional<std::set<size_t>> result;
        for (int iteration = 0; iteration < 256; ++iteration) {
            visiting.clear();
            result = computeReturnSources(fn, selfType);
            if (!result.has_value()) {
                break;
            }
            const auto cached = cycleCache.find(&fn);
            if (cached != cycleCache.end() &&
                cached->second == *result) {
                --provingDepth;
                return result;
            }
            cycleCache[&fn] = *result;
            result = std::nullopt; // not yet stable
        }
        --provingDepth;
        return result; // nullopt: unknown or not stabilized
    }

private:
    std::optional<std::set<size_t>> computeReturnSources(
        const FnDecl& fn, const std::string& selfType) {
        if (!fn.body) {
            return std::nullopt;
        }
        if (visiting.contains(&fn)) {
            const auto cached = cycleCache.find(&fn);
            return cached != cycleCache.end()
                ? std::optional<std::set<size_t>>(cached->second)
                : std::optional<std::set<size_t>>(std::set<size_t>{});
        }
        visiting.insert(&fn);
        ProvenanceEnv env;
        for (size_t i = 0; i < fn.params.size(); ++i) {
            EnvValue param;
            param.prov.sources.insert(i);
            if (fn.params[i].isSelf) {
                param.typeHead = selfType;
            } else {
                const auto heads =
                    typeHeadsOfNode(fn.params[i].type.get(), selfType);
                param.typeHead = heads.first;
                param.elemHead = heads.second;
            }
            env[fn.params[i].name] = param;
        }
        std::vector<Provenance> returns;
        const auto tail = processBlock(fn.body.get(), env, returns, selfType);
        Provenance joined;
        for (const auto& value : returns) {
            joined = joinProvenance(joined, value);
        }
        if (tail.has_value()) {
            joined = joinProvenance(joined, *tail);
        } else if (returns.empty()) {
            visiting.erase(&fn);
            return std::nullopt;
        }
        visiting.erase(&fn);
        if (joined.unknown) {
            return std::nullopt;
        }
        return joined.sources;
    }

private:
    const std::unordered_set<std::string>& statics;
    const BorrowSiblingRegistry& methods;
    const BorrowSiblingRegistry& functions;
    const BorrowShapeFields& shapeFields;
    std::unordered_set<const FnDecl*> visiting;
    // Previous fixpoint iteration's set per declaration,
    // read when a recursive sibling call closes a cycle.
    std::unordered_map<const FnDecl*, std::set<size_t>> cycleCache;
    int provingDepth = 0;

    // Maps a sibling callable's proven may-set back into
    // this body's provenance: each source index selects
    // the receiver (a method's source 0) or an explicit
    // argument (source k > 0 is argument k - 1; a free
    // function's source k is argument k), and the result
    // joins them all. An unproven sibling joins every
    // candidate instead.
    Provenance mapSiblingSource(
        const BorrowSibling& sibling, bool isMethod,
        const Provenance& receiver,
        const std::vector<Provenance>& args) {
        const auto proven =
            proveReturnSources(*sibling.fn, sibling.implType);
        if (!proven.has_value()) {
            Provenance joined = receiver;
            for (const auto& arg : args) {
                joined = joinProvenance(joined, arg);
            }
            return joined;
        }
        Provenance joined;
        for (const size_t source : *proven) {
            if (isMethod && source == 0) {
                joined = joinProvenance(joined, receiver);
                continue;
            }
            const size_t argIndex = isMethod ? source - 1 : source;
            if (argIndex >= args.size()) {
                return unknownProvenance();
            }
            joined = joinProvenance(joined, args[argIndex]);
        }
        return joined;
    }

    static bool siblingHasSelf(const BorrowSibling& sibling) {
        return !sibling.fn->params.empty() &&
               sibling.fn->params.front().isSelf;
    }

    // Nominal type head (and element head) of an expression,
    // when syntax alone proves it. Empty means unknown: the
    // caller must stay conservative.
    std::pair<std::string, std::string> inferType(
        const Expr* expr, const ProvenanceEnv& env,
        const std::string& selfType) {
        if (!expr) {
            return {};
        }
        if (dynamic_cast<const StringExpr*>(expr) ||
            dynamic_cast<const FStringExpr*>(expr)) {
            return {"Str", {}};
        }
        if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
            const auto found = env.find(ident->name);
            if (found != env.end()) {
                return {found->second.typeHead, found->second.elemHead};
            }
            if (ident->name == "None") {
                return {"Maybe", {}};
            }
            return {};
        }
        if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
            const auto object = inferType(member->object.get(), env, selfType);
            const auto shape = shapeFields.find(object.first);
            if (shape != shapeFields.end()) {
                const auto field = shape->second.find(member->member);
                if (field != shape->second.end()) {
                    return {canonicalHead(field->second.first),
                            canonicalHead(field->second.second)};
                }
            }
            return {};
        }
        if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
            const auto object = inferType(index->object.get(), env, selfType);
            return {object.second, {}};
        }
        if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
            return inferType(borrow->target.get(), env, selfType);
        }
        if (const auto* shape = dynamic_cast<const ShapeInitExpr*>(expr)) {
            return {canonicalHead(shape->name), {}};
        }
        if (const auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
            (void)tuple;
            return {"Tuple", {}};
        }
        if (const auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
            std::string elem;
            if (!array->elements.empty()) {
                elem = inferType(array->elements.front().get(), env,
                                 selfType)
                           .first;
            }
            return {array->isVec ? "Vec"
                    : array->isSet ? "Set"
                    : array->isMap ? "Map"
                                   : "Array",
                    elem};
        }
        if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
            const BlockStmt* branch = ifExpr->thenBlock.get();
            if (branch && !branch->statements.empty()) {
                if (const auto* tail = dynamic_cast<const ExprStmt*>(
                        branch->statements.back().get())) {
                    return inferType(tail->expr.get(), env, selfType);
                }
            }
            return {};
        }
        if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
            if (const auto* callee =
                    dynamic_cast<const IdentExpr*>(call->callee.get())) {
                if (callee->name == "Some" && call->args.size() == 1) {
                    return {"Maybe",
                            inferType(call->args.front().get(), env,
                                      selfType)
                                .first};
                }
                if (callee->name == "Ok" || callee->name == "Fail") {
                    return {"Result", {}};
                }
                const auto siblings = functions.find(callee->name);
                if (siblings != functions.end() &&
                    siblings->second.size() == 1) {
                    return typeHeadsOfNode(
                        siblings->second.front().fn->returnType.get(),
                        selfType);
                }
                return {};
            }
            if (const auto* member =
                    dynamic_cast<const MemberExpr*>(call->callee.get())) {
                const auto receiver =
                    inferType(member->object.get(), env, selfType);
                const auto siblings =
                    methods.find(receiver.first + "." + member->member);
                if (!receiver.first.empty() &&
                    siblings != methods.end() &&
                    siblings->second.size() == 1) {
                    return typeHeadsOfNode(
                        siblings->second.front().fn->returnType.get(),
                        siblings->second.front().implType);
                }
                if (member->member == "span" ||
                    member->member == "try_span") {
                    return {member->member == "span" ? "Span" : "Maybe",
                            receiver.second};
                }
                if (member->member == "as_str") {
                    return {"Str", {}};
                }
                if (member->member == "clone" ||
                    member->member == "to_string") {
                    return {member->member == "clone" ? receiver.first
                                                      : "String",
                            receiver.second};
                }
                if (member->member == "get" ||
                    member->member == "get_mut" ||
                    member->member == "try_get" ||
                    member->member == "try_get_mut") {
                    return {receiver.second, {}};
                }
            }
            return {};
        }
        return {};
    }

    static void mergeEnv(ProvenanceEnv& base, const ProvenanceEnv& branch) {
        for (const auto& [name, value] : branch) {
            const auto found = base.find(name);
            if (found == base.end()) {
                base[name] = value;
            } else {
                found->second.prov =
                    joinProvenance(found->second.prov, value.prov);
                if (found->second.typeHead != value.typeHead) {
                    found->second.typeHead.clear();
                    found->second.elemHead.clear();
                }
            }
        }
    }

    Provenance classify(const Expr* expr, ProvenanceEnv& env,
                        std::vector<Provenance>& returns,
                        const std::string& selfType) {
        if (!expr) {
            return unknownProvenance();
        }
        if (dynamic_cast<const StringExpr*>(expr) ||
            dynamic_cast<const FStringExpr*>(expr)) {
            return Provenance{};
        }
        if (dynamic_cast<const ClosureExpr*>(expr)) {
            // A closure body may assign a captured carrier when
            // called later; nothing it captures stays proven.
            for (auto& [name, value] : env) {
                (void)name;
                value.prov = unknownProvenance();
            }
            return unknownProvenance();
        }
        if (const auto* ident = dynamic_cast<const IdentExpr*>(expr)) {
            const auto found = env.find(ident->name);
            if (found != env.end()) {
                return found->second.prov;
            }
            if (statics.contains(ident->name) || ident->name == "None") {
                return Provenance{};
            }
            return unknownProvenance();
        }
        if (const auto* member = dynamic_cast<const MemberExpr*>(expr)) {
            return classify(member->object.get(), env, returns, selfType);
        }
        if (const auto* index = dynamic_cast<const IndexExpr*>(expr)) {
            const Provenance object =
                classify(index->object.get(), env, returns, selfType);
            classify(index->index.get(), env, returns, selfType);
            return object;
        }
        if (const auto* borrow = dynamic_cast<const BorrowExpr*>(expr)) {
            return classify(borrow->target.get(), env, returns, selfType);
        }
        if (const auto* ifExpr = dynamic_cast<const IfExpr*>(expr)) {
            classify(ifExpr->condition.get(), env, returns, selfType);
            const ProvenanceEnv base = env;
            Provenance joined;
            bool any = false;
            bool tailMissing = false;
            for (const BlockStmt* branch :
                 {ifExpr->thenBlock.get(), ifExpr->elseBlock.get()}) {
                if (!branch) {
                    // No else: the not-taken path keeps the
                    // pre-branch provenance, and assignments in
                    // the taken branch merge into it.
                    continue;
                }
                ProvenanceEnv branchEnv = base;
                const auto tail =
                    processBlock(branch, branchEnv, returns, selfType);
                // Assignments to outer carriers inside the
                // branch survive it on that path. Every branch
                // must be walked before the unknown verdict: an
                // `if` statement is an expression statement
                // whose branches assign a carrier and have no
                // tail value, and returning unknown at the
                // first tail-less branch dropped the other
                // branch's assignment from the environment, so
                // a merged carrier return proved the
                // first-branch source alone and the caller left
                // the second owner unguarded (audit i26).
                mergeEnv(env, branchEnv);
                if (!tail.has_value()) {
                    tailMissing = true;
                    continue;
                }
                joined = joinProvenance(joined, *tail);
                any = true;
            }
            return any && !tailMissing ? joined
                                        : unknownProvenance();
        }
        if (const auto* pick = dynamic_cast<const PickExpr*>(expr)) {
            const Provenance scrutinee =
                classify(pick->value.get(), env, returns, selfType);
            const auto scrutineeType =
                inferType(pick->value.get(), env, selfType);
            const ProvenanceEnv base = env;
            Provenance joined;
            bool tailMissing = false;
            for (const auto& branch : pick->branches) {
                if (!branch.body) {
                    tailMissing = true;
                    continue;
                }
                ProvenanceEnv branchEnv = base;
                for (const auto& binding : branch.bindings) {
                    EnvValue bound;
                    bound.prov = scrutinee;
                    bound.typeHead = scrutineeType.second;
                    branchEnv[binding] = bound;
                }
                const auto tail =
                    processBlock(branch.body.get(), branchEnv, returns,
                                 selfType);
                for (const auto& binding : branch.bindings) {
                    branchEnv.erase(binding);
                }
                // Same all-branches rule as the `if` walk
                // above: a tail-less branch assignment must
                // not hide later branches' assignments.
                mergeEnv(env, branchEnv);
                if (!tail.has_value()) {
                    tailMissing = true;
                    continue;
                }
                joined = joinProvenance(joined, *tail);
            }
            return pick->branches.empty() || tailMissing
                ? unknownProvenance()
                : joined;
        }
        if (const auto* call = dynamic_cast<const CallExpr*>(expr)) {
            return classifyCall(call, env, returns, selfType);
        }
        if (const auto* tuple = dynamic_cast<const TupleExpr*>(expr)) {
            Provenance joined;
            for (const auto& element : tuple->elements) {
                joined = joinProvenance(
                    joined, classify(element.get(), env, returns, selfType));
            }
            return joined;
        }
        if (const auto* array = dynamic_cast<const ArrayExpr*>(expr)) {
            Provenance joined;
            for (const auto& element : array->elements) {
                joined = joinProvenance(
                    joined, classify(element.get(), env, returns, selfType));
            }
            return joined;
        }
        if (const auto* shape = dynamic_cast<const ShapeInitExpr*>(expr)) {
            Provenance joined;
            for (const auto& field : shape->fields) {
                joined = joinProvenance(
                    joined,
                    classify(field.value.get(), env, returns, selfType));
            }
            return joined;
        }
        if (const auto* binary = dynamic_cast<const BinaryExpr*>(expr)) {
            Provenance left =
                classify(binary->left.get(), env, returns, selfType);
            if (binary->op == "and" || binary->op == "or") {
                // The right operand may not execute; its
                // assignments merge with the pre-operand state.
                ProvenanceEnv rightEnv = env;
                const Provenance right =
                    classify(binary->right.get(), rightEnv, returns,
                             selfType);
                mergeEnv(env, rightEnv);
                return joinProvenance(left, right);
            }
            return joinProvenance(
                left, classify(binary->right.get(), env, returns, selfType));
        }
        if (const auto* unary = dynamic_cast<const UnaryExpr*>(expr)) {
            return classify(unary->operand.get(), env, returns, selfType);
        }
        return unknownProvenance();
    }

    Provenance classifyCall(const CallExpr* call, ProvenanceEnv& env,
                            std::vector<Provenance>& returns,
                            const std::string& selfType) {
        if (const auto* callee =
                dynamic_cast<const IdentExpr*>(call->callee.get())) {
            if ((callee->name == "Some" || callee->name == "Ok") &&
                call->args.size() == 1) {
                return classify(call->args.front().get(), env, returns,
                                selfType);
            }
            if (callee->name == "Fail") {
                for (const auto& arg : call->args) {
                    classify(arg.get(), env, returns, selfType);
                }
                return Provenance{};
            }
            if (env.contains(callee->name)) {
                for (const auto& arg : call->args) {
                    classify(arg.get(), env, returns, selfType);
                }
                return unknownProvenance(); // closure captures
            }
        }
        std::vector<Provenance> args;
        for (const auto& arg : call->args) {
            args.push_back(classify(arg.get(), env, returns, selfType));
            // A `ref mut` carrier argument may be retargeted by
            // the callee; it proves nothing afterwards.
            if (const auto* borrow =
                    dynamic_cast<const BorrowExpr*>(arg.get());
                borrow && borrow->isMutable) {
                if (const auto* target =
                        dynamic_cast<const IdentExpr*>(borrow->target.get());
                    target && env.contains(target->name)) {
                    env[target->name].prov = unknownProvenance();
                }
            }
        }
        if (const auto* callee =
                dynamic_cast<const IdentExpr*>(call->callee.get())) {
            const auto siblings = functions.find(callee->name);
            if (siblings != functions.end()) {
                Provenance joined;
                for (const BorrowSibling& sibling : siblings->second) {
                    joined = joinProvenance(
                        joined,
                        mapSiblingSource(sibling, false, Provenance{}, args));
                }
                return joined;
            }
            // Any other call may hand back a borrow of any
            // argument, so the result's provenance joins them.
            Provenance joined;
            for (const auto& arg : args) {
                joined = joinProvenance(joined, arg);
            }
            return joined;
        }
        if (const auto* member =
                dynamic_cast<const MemberExpr*>(call->callee.get())) {
            const auto* objectIdent =
                dynamic_cast<const IdentExpr*>(member->object.get());
            const bool objectIsValue =
                !objectIdent || env.contains(objectIdent->name) ||
                statics.contains(objectIdent->name);
            const Provenance receiver = objectIsValue
                ? classify(member->object.get(), env, returns, selfType)
                : Provenance{};
            const std::string receiverType = objectIsValue
                ? inferType(member->object.get(), env, selfType).first
                : canonicalHead(objectIdent->name);
            // Only a receiver of the sibling's own impl type
            // may be proven from that sibling's body. A
            // same-named method on an imported, generic, or
            // unknown receiver joins every candidate instead.
            const auto siblings =
                methods.find(receiverType + "." + member->member);
            if (!receiverType.empty() && siblings != methods.end()) {
                Provenance joined;
                for (const BorrowSibling& sibling : siblings->second) {
                    joined = joinProvenance(
                        joined,
                        mapSiblingSource(sibling,
                                         objectIsValue &&
                                             siblingHasSelf(sibling),
                                         receiver, args));
                }
                return joined;
            }
            // Builtin view constructors borrow the receiver
            // only, and only on the builtin receiver type; a
            // user method spelled `span`/`get`/`as_str` on any
            // other type may borrow an argument instead.
            const bool builtinReceiver =
                (member->member == "span" ||
                 member->member == "try_span")
                    ? (receiverType == "Vec" || receiverType == "Array" ||
                       receiverType == "String" || receiverType == "Str")
                : member->member == "as_str"
                    ? (receiverType == "String" || receiverType == "Str")
                : (member->member == "get" ||
                   member->member == "get_mut" ||
                   member->member == "try_get" ||
                   member->member == "try_get_mut")
                    ? (receiverType == "Arena" || receiverType == "Pool" ||
                       receiverType == "Vec" || receiverType == "Array" ||
                       receiverType == "Span")
                    : false;
            if (builtinReceiver && objectIsValue) {
                return receiver;
            }
            Provenance joined = receiver;
            for (const auto& arg : args) {
                joined = joinProvenance(joined, arg);
            }
            return joined;
        }
        return unknownProvenance();
    }

    // Processes one block, appending explicit returns, and
    // yields the tail expression's provenance (the implicit
    // return) computed before block-local bindings go out of
    // scope. Bindings made in this block are restored on exit
    // so a shadow cannot rewrite an outer variable's source;
    // assignments to outer variables persist.
    std::optional<Provenance> processBlock(const BlockStmt* block,
                                           ProvenanceEnv& env,
                                           std::vector<Provenance>& returns,
                                           const std::string& selfType) {
        if (!block) {
            return std::nullopt;
        }
        const ProvenanceEnv snapshot = env;
        std::unordered_set<std::string> boundHere;
        std::optional<Provenance> tail;
        for (size_t i = 0; i < block->statements.size(); ++i) {
            const Stmt* stmt = block->statements[i].get();
            const bool isLast = i + 1 == block->statements.size();
            if (const auto* bind = dynamic_cast<const BindingStmt*>(stmt)) {
                boundHere.insert(bind->name);
                EnvValue value;
                value.prov = bind->value && !bind->tuplePattern
                    ? classify(bind->value.get(), env, returns, selfType)
                    : unknownProvenance();
                const auto heads = bind->type
                    ? typeHeadsOfNode(bind->type.get(), selfType)
                    : (bind->value ? inferType(bind->value.get(), env,
                                               selfType)
                                   : std::pair<std::string, std::string>{});
                value.typeHead = heads.first;
                value.elemHead = heads.second;
                env[bind->name] = value;
            } else if (const auto* tryStmt =
                           dynamic_cast<const TryStmt*>(stmt)) {
                boundHere.insert(tryStmt->name);
                EnvValue value;
                value.prov =
                    classify(tryStmt->expr.get(), env, returns, selfType);
                const auto heads = tryStmt->type
                    ? typeHeadsOfNode(tryStmt->type.get(), selfType)
                    : std::pair<std::string, std::string>{
                          inferType(tryStmt->expr.get(), env, selfType)
                              .second,
                          {}};
                value.typeHead = heads.first;
                value.elemHead = heads.second;
                env[tryStmt->name] = value;
                if (tryStmt->failBlock) {
                    ProvenanceEnv failEnv = env;
                    processBlock(tryStmt->failBlock.get(), failEnv, returns,
                                 selfType);
                    mergeEnv(env, failEnv);
                }
            } else if (const auto* assign =
                           dynamic_cast<const AssignStmt*>(stmt)) {
                const Provenance value =
                    classify(assign->value.get(), env, returns, selfType);
                if (const auto* target =
                        dynamic_cast<const IdentExpr*>(assign->target.get())) {
                    const bool knownTarget = env.contains(target->name);
                    EnvValue& slot = env[target->name];
                    slot.prov = assign->op == "="
                        ? value
                        : knownTarget
                            ? joinProvenance(slot.prov, value)
                            : unknownProvenance();
                    if (assign->op == "=") {
                        const auto heads =
                            inferType(assign->value.get(), env, selfType);
                        if (!heads.first.empty()) {
                            slot.typeHead = heads.first;
                            slot.elemHead = heads.second;
                        }
                    }
                } else {
                    // A field/index write may replace what a
                    // later view of the root borrows from.
                    const Expr* root = assign->target.get();
                    while (true) {
                        if (const auto* member =
                                dynamic_cast<const MemberExpr*>(root)) {
                            root = member->object.get();
                        } else if (const auto* index =
                                       dynamic_cast<const IndexExpr*>(root)) {
                            root = index->object.get();
                        } else if (const auto* borrow =
                                       dynamic_cast<const BorrowExpr*>(root)) {
                            root = borrow->target.get();
                        } else {
                            break;
                        }
                    }
                    if (const auto* rootIdent =
                            dynamic_cast<const IdentExpr*>(root)) {
                        if (env.contains(rootIdent->name)) {
                            env[rootIdent->name].prov =
                                unknownProvenance();
                        }
                    }
                }
            } else if (const auto* ret =
                           dynamic_cast<const ReturnStmt*>(stmt)) {
                returns.push_back(ret->value
                    ? classify(ret->value.get(), env, returns, selfType)
                    : Provenance{});
            } else if (const auto* ifStmt =
                           dynamic_cast<const IfStmt*>(stmt)) {
                classify(ifStmt->condition.get(), env, returns, selfType);
                const ProvenanceEnv base = env;
                ProvenanceEnv thenEnv = base;
                processBlock(ifStmt->thenBlock.get(), thenEnv, returns,
                             selfType);
                mergeEnv(env, thenEnv);
                if (ifStmt->elseBlock) {
                    ProvenanceEnv elseEnv = base;
                    processBlock(ifStmt->elseBlock.get(), elseEnv, returns,
                                 selfType);
                    mergeEnv(env, elseEnv);
                }
            } else if (const auto* loop =
                           dynamic_cast<const LoopStmt*>(stmt)) {
                if (loop->condition) {
                    classify(loop->condition.get(), env, returns, selfType);
                }
                // Two passes so a source assigned late in the
                // body is visible to a return early in the
                // next iteration.
                for (int pass = 0; pass < 2; ++pass) {
                    ProvenanceEnv bodyEnv = env;
                    processBlock(loop->body.get(), bodyEnv, returns,
                                 selfType);
                    mergeEnv(env, bodyEnv);
                }
            } else if (const auto* scan =
                           dynamic_cast<const ScanStmt*>(stmt)) {
                const Provenance item =
                    classify(scan->iterable.get(), env, returns, selfType);
                const auto iterableType =
                    inferType(scan->iterable.get(), env, selfType);
                for (int pass = 0; pass < 2; ++pass) {
                    ProvenanceEnv bodyEnv = env;
                    EnvValue itemValue;
                    itemValue.prov = item;
                    itemValue.typeHead = iterableType.second;
                    bodyEnv[scan->itemName] = itemValue;
                    if (!scan->indexName.empty()) {
                        bodyEnv[scan->indexName] = EnvValue{};
                    }
                    processBlock(scan->body.get(), bodyEnv, returns,
                                 selfType);
                    bodyEnv.erase(scan->itemName);
                    bodyEnv.erase(scan->indexName);
                    mergeEnv(env, bodyEnv);
                }
            } else if (const auto* pick =
                           dynamic_cast<const PickStmt*>(stmt)) {
                const Provenance scrutinee =
                    classify(pick->value.get(), env, returns, selfType);
                const auto scrutineeType =
                    inferType(pick->value.get(), env, selfType);
                const ProvenanceEnv base = env;
                for (const auto& branch : pick->branches) {
                    ProvenanceEnv branchEnv = base;
                    for (const auto& binding : branch.bindings) {
                        EnvValue bound;
                        bound.prov = scrutinee;
                        bound.typeHead = scrutineeType.second;
                        branchEnv[binding] = bound;
                    }
                    processBlock(branch.body.get(), branchEnv, returns,
                                 selfType);
                    for (const auto& binding : branch.bindings) {
                        branchEnv.erase(binding);
                    }
                    mergeEnv(env, branchEnv);
                }
            } else if (const auto* scope =
                           dynamic_cast<const ScopeStmt*>(stmt)) {
                processBlock(scope->body.get(), env, returns, selfType);
            } else if (dynamic_cast<const RawStmt*>(stmt)) {
                // Raw code may retarget any carrier it can name.
                for (auto& [name, value] : env) {
                    (void)name;
                    value.prov = unknownProvenance();
                }
                returns.push_back(unknownProvenance());
            } else if (const auto* exprStmt =
                           dynamic_cast<const ExprStmt*>(stmt)) {
                const Provenance value =
                    classify(exprStmt->expr.get(), env, returns, selfType);
                if (isLast) {
                    tail = value;
                }
            } else if (const auto* nested =
                           dynamic_cast<const BlockStmt*>(stmt)) {
                processBlock(nested, env, returns, selfType);
            }
        }
        for (auto it = env.begin(); it != env.end();) {
            if (!snapshot.contains(it->first) ||
                boundHere.contains(it->first)) {
                const auto saved = snapshot.find(it->first);
                if (saved == snapshot.end()) {
                    it = env.erase(it);
                    continue;
                }
                it->second = saved->second;
            }
            ++it;
        }
        return tail;
    }
};

} // namespace

// The export summary is built from the defining module's AST,
// before its bodies are analyzed, so it cannot copy the
// body-proven borrow source local semantic analysis derives.
// Leaving it unset made a borrowed result of a cross-module
// method ownerless at the call site: the caller could mutate
// or replace the receiver while the view was live
// (use-after-free, borrow re-audit 2026-12-24). Walk the body
// syntactically for the exact source first; only when that
// cannot prove one source fall back to the conservative
// signature derivation, which keeps every candidate owner
// borrowed at the call site.
void deriveExportedViewReturnSource(
    FunctionSignature& signature, const FnDecl* fn,
    const std::string& selfType,
    const std::unordered_set<std::string>& statics,
    const BorrowSiblingRegistry& methods,
    const BorrowSiblingRegistry& functions,
    const BorrowShapeFields& shapeFields) {
    if (!typeCarriesBorrow(signature.returnType) ||
        signature.hasViewReturnSourceSummary()) {
        return;
    }
    if (fn && fn->body) {
        BodyProvenance walk(statics, methods, functions, shapeFields);
        if (const auto proven = walk.proveReturnSources(*fn, selfType)) {
            signature.setViewReturnSources(*proven, true);
            return;
        }
    }
    deriveConservativeViewReturnSource(signature);
}

} // namespace workspace_detail

} // namespace claw::workspace
