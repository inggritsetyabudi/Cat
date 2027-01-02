#include "claw_ir/mir/analysis/range_analysis/mir_range_analysis.h"

#include "claw_ir/mir/analysis/mir_cfg.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace claw::frontend::mir_analysis {
namespace {

using i128 = __int128;
constexpr i128 kInf = static_cast<i128>(1) << 122;

struct Interval {
    i128 lo = -kInf;
    i128 hi = kInf;
    bool known = false;
};

Interval full() { return Interval{}; }
Interval point(i128 v) { return Interval{v, v, true}; }
Interval hull(const Interval& a, const Interval& b) {
    if (!a.known) return b;
    if (!b.known) return a;
    return Interval{std::min(a.lo, b.lo), std::max(a.hi, b.hi), true};
}
Interval meet(const Interval& a, const Interval& b) {
    if (!a.known) return b;
    if (!b.known) return a;
    Interval r{std::max(a.lo, b.lo), std::min(a.hi, b.hi), true};
    if (r.lo > r.hi) return full();
    return r;
}
bool same(const Interval& a, const Interval& b) {
    return a.known == b.known && (!a.known || (a.lo == b.lo && a.hi == b.hi));
}
i128 satAdd(i128 a, i128 b) {
    i128 r = a + b;
    if (r > kInf) return kInf;
    if (r < -kInf) return -kInf;
    return r;
}
i128 satMul(i128 a, i128 b) {
    if (a == 0 || b == 0) return 0;
    i128 aa = a < 0 ? -a : a;
    i128 bb = b < 0 ? -b : b;
    if (aa > kInf / bb) return (a < 0) != (b < 0) ? -kInf : kInf;
    i128 r = a * b;
    if (r > kInf) return kInf;
    if (r < -kInf) return -kInf;
    return r;
}

std::string stripRef(std::string t) {
    if (t.rfind("ref mut ", 0) == 0) return t.substr(8);
    if (t.rfind("ref ", 0) == 0) return t.substr(4);
    return t;
}

std::optional<Interval> typeRange(const std::string& rawType) {
    const std::string t = stripRef(rawType);
    struct E { const char* name; int bits; bool sign; };
    static const E table[] = {
        {"Int8", 8, true}, {"Int16", 16, true}, {"Int32", 32, true},
        {"Int64", 64, true}, {"Int128", 128, true},
        {"UInt8", 8, false}, {"UInt16", 16, false}, {"UInt32", 32, false},
        {"UInt64", 64, false}, {"UInt128", 128, false}, {"USize", 64, false},
        {"Char", 32, false},
    };
    for (const auto& e : table) {
        if (t == e.name) {
            if (e.bits >= 127) return full();
            if (e.sign) {
                i128 half = static_cast<i128>(1) << (e.bits - 1);
                return Interval{-half, half - 1, true};
            }
            i128 max = (static_cast<i128>(1) << e.bits) - 1;
            if (t == "Char") max = 0x10FFFF;
            return Interval{0, max, true};
        }
    }
    return std::nullopt;
}

std::optional<i128> parseLiteral(const std::string& text) {
    if (text.empty()) return std::nullopt;
    size_t i = 0;
    bool neg = false;
    if (text[i] == '-' || text[i] == '+') { neg = text[i] == '-'; ++i; }
    if (i >= text.size() || !std::isdigit(static_cast<unsigned char>(text[i])))
        return std::nullopt;
    i128 v = 0;
    for (; i < text.size(); ++i) {
        char c = text[i];
        if (c == '_' && i + 1 < text.size() &&
            std::isalpha(static_cast<unsigned char>(text[i + 1])))
            break;
        if (c == '_') continue;
        if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
        v = v * 10 + (c - '0');
        if (v > kInf) return std::nullopt;
    }
    return neg ? -v : v;
}

std::string identityOf(const MirValue& v) {
    return v.bindingKey.empty() ? v.text : v.bindingKey;
}

struct Comparison {
    std::string op;
    MirValue left;
    MirValue right;
};
struct RangeFact {
    Interval start;
    Interval end;
    bool inclusive = false;
};
struct ContainerFact {
    Interval elem;
    std::optional<i128> maxLen;
    bool valid = false;
};

struct State {
    std::map<std::string, Interval> values;
    std::map<std::string, Comparison> comparisons;
    std::map<std::string, RangeFact> ranges;
    std::map<std::string, ContainerFact> containers;
    // Comparisons proven true on this path, and for a Bool
    // variable the comparisons that must hold when it is true
    // (short-circuit `and` materialization).
    std::vector<Comparison> trueComparisons;
    std::map<std::string, std::vector<Comparison>> boolProvenance;
    // Closure binding -> outlined function name + capture values.
    struct ClosureFact { std::string fnName; std::vector<MirValue> captures; };
    std::map<std::string, ClosureFact> closures;
};

Interval valueInterval(const State& s, const MirValue& v) {
    if (auto lit = parseLiteral(v.text)) return point(*lit);
    auto it = s.values.find(identityOf(v));
    Interval r = it == s.values.end() ? full() : it->second;
    if (auto tr = typeRange(v.type)) r = meet(r, *tr);
    return r;
}

Interval arithmetic(const std::string& op, const Interval& a, const Interval& b) {
    if (!a.known || !b.known) return full();
    if (op == "add") return Interval{satAdd(a.lo, b.lo), satAdd(a.hi, b.hi), true};
    if (op == "sub") return Interval{satAdd(a.lo, -b.hi), satAdd(a.hi, -b.lo), true};
    if (op == "mul") {
        i128 p[4] = {satMul(a.lo, b.lo), satMul(a.lo, b.hi),
                     satMul(a.hi, b.lo), satMul(a.hi, b.hi)};
        return Interval{*std::min_element(p, p + 4), *std::max_element(p, p + 4), true};
    }
    if (op == "div") {
        if (b.lo <= 0 && b.hi >= 0) return full();
        i128 p[4] = {a.lo / b.lo, a.lo / b.hi, a.hi / b.lo, a.hi / b.hi};
        Interval r{*std::min_element(p, p + 4) - 1, *std::max_element(p, p + 4) + 1, true};
        return r;
    }
    if (op == "rem") {
        // |result| < |divisor|, sign of dividend.
        if (!b.known) return full();
        i128 m = std::max(b.lo < 0 ? -b.lo : b.lo, b.hi < 0 ? -b.hi : b.hi);
        if (m == 0) return full();
        i128 lo = a.lo < 0 ? -(m - 1) : 0;
        i128 hi = a.hi > 0 ? (m - 1) : 0;
        return Interval{lo, hi, true};
    }
    if (op == "shift_left") {
        if (b.lo < 0 || b.hi > 126) return full();
        Interval r = a;
        for (i128 s = b.lo; s <= b.hi; ++s) {
            i128 f = static_cast<i128>(1) << static_cast<int>(s);
            r = hull(r, Interval{satMul(a.lo, f), satMul(a.hi, f), true});
            if (s > 130) break;
        }
        return r;
    }
    if (op == "shift_right") {
        if (b.lo < 0 || b.hi > 126) return full();
        Interval r = a;
        for (i128 s = b.lo; s <= b.hi; ++s) {
            i128 f = static_cast<i128>(1) << static_cast<int>(s);
            r = hull(r, Interval{a.lo / f - 1, a.hi / f + 1, true});
        }
        return r;
    }
    if (op == "bit_and") {
        if (a.lo >= 0 && b.lo >= 0)
            return Interval{0, std::min(a.hi, b.hi), true};
        return full();
    }
    return full();
}

bool fitsType(const Interval& v, const std::string& type) {
    auto tr = typeRange(type);
    return v.known && tr && tr->known && v.lo >= tr->lo && v.hi <= tr->hi;
}

// Accumulator cap proven by the static pre-pass: at the scan
// header, `var` stays inside `bound` on every arrival.
struct AccumCap {
    std::string headerLabel;
    std::string var;
    Interval bound;
};

struct ScanContext {
    std::string bodyLabel;
    std::string headerLabel;
    std::string itemId;
    Interval item;
    std::optional<i128> iterations;
    std::string iterableId;
};

// Static pre-pass in emission order: container construction facts
// and scan contexts, then accumulator caps. Emission order is
// execution order for the straight-line construction patterns
// this proves; anything else invalidates the fact.
struct PrePass {
    std::map<std::string, ContainerFact> containers;
    std::map<std::string, RangeFact> ranges;
    std::map<std::string, Interval> values;
    std::vector<ScanContext> scans;
    std::vector<AccumCap> caps;

    Interval val(const MirValue& v) {
        if (auto lit = parseLiteral(v.text)) return point(*lit);
        auto it = values.find(identityOf(v));
        Interval r = it == values.end() ? full() : it->second;
        if (auto tr = typeRange(v.type)) r = meet(r, *tr);
        return r;
    }
};

void invalidateContainer(PrePass& p, const std::string& id) {
    auto it = p.containers.find(id);
    if (it != p.containers.end()) it->second.valid = false;
}

PrePass runPrePass(const MirFunction& fn) {
    PrePass p;
    for (const auto& param : fn.params) {
        if (auto tr = typeRange(param.type))
            p.values[param.bindingKey.empty() ? param.name : param.bindingKey] = *tr;
    }
    // First collect scan contexts keyed by body label.
    std::map<std::string, ScanContext> scanByBody;
    std::map<std::string, std::string> headerOfBody;
    for (const auto& block : fn.blocks) {
        for (const auto& inst : block.insts) {
            if (const auto* scan = std::get_if<MirScanInst>(&inst)) {
                ScanContext ctx;
                ctx.bodyLabel = scan->bodyLabel;
                ctx.headerLabel = block.label;
                ctx.itemId = scan->itemBindingKey.empty() ? scan->itemName
                                                          : scan->itemBindingKey;
                ctx.iterableId = identityOf(scan->iterable);
                scanByBody[scan->bodyLabel] = ctx;
                headerOfBody[scan->bodyLabel] = block.label;
            }
        }
    }
    std::map<std::string, Interval> accumInit;
    for (const auto& block : fn.blocks) {
        auto scanIt = scanByBody.find(block.label);
        const ScanContext* ctx = scanIt == scanByBody.end() ? nullptr : &scanIt->second;
        for (const auto& inst : block.insts) {
            if (const auto* bind = std::get_if<MirBindingInst>(&inst)) {
                std::string id = bind->bindingKey.empty() ? bind->name : bind->bindingKey;
                if (bind->init) p.values[id] = p.val(*bind->init);
                if (bind->type.rfind("Vec[", 0) == 0) {
                    ContainerFact f;
                    f.valid = bind->init && bind->init->text.rfind("%t", 0) == 0;
                    f.maxLen = 0;
                    p.containers[id] = f;
                }
            } else if (const auto* store = std::get_if<MirStoreInst>(&inst)) {
                std::string id = store->targetBindingKey.empty()
                    ? store->target : store->targetBindingKey;
                // Accumulator pattern inside a scan body:
                // total <- %t where %t = add/sub total, expr.
                if (ctx && ctx->iterations) {
                    // resolved below via temp definitions map
                }
                p.values[id] = p.val(store->value);
            } else if (const auto* bin = std::get_if<MirBinaryInst>(&inst)) {
                if (bin->op == "range_exclusive" || bin->op == "range_inclusive") {
                    p.ranges[bin->result] = RangeFact{p.val(bin->left), p.val(bin->right),
                                                      bin->op == "range_inclusive"};
                } else {
                    p.values[bin->result] =
                        arithmetic(bin->op, p.val(bin->left), p.val(bin->right));
                }
            } else if (const auto* un = std::get_if<MirUnaryInst>(&inst)) {
                Interval a = p.val(un->operand);
                if (un->op == "-" && a.known)
                    p.values[un->result] = Interval{-a.hi, -a.lo, true};
                else if (un->op.rfind("as:", 0) == 0)
                    p.values[un->result] = a;
                else if (auto tr = typeRange(un->type))
                    p.values[un->result] = *tr;
            } else if (const auto* call = std::get_if<MirCallInst>(&inst)) {
                const std::string tag = call->builtinTag.value_or("");
                if (tag == "Vec.push" && call->builtinReceiver && !call->args.empty()) {
                    std::string id = identityOf(*call->builtinReceiver);
                    auto it = p.containers.find(id);
                    if (it != p.containers.end() && it->second.valid) {
                        it->second.elem = hull(it->second.elem, p.val(call->args[0]));
                        if (ctx && ctx->iterations && it->second.maxLen)
                            *it->second.maxLen += *ctx->iterations;
                        else if (!ctx && it->second.maxLen)
                            *it->second.maxLen += 1;
                        else
                            it->second.valid = false;
                    }
                } else if (call->builtinReceiver &&
                           (tag.rfind("Vec.", 0) == 0 || tag.rfind("Map.", 0) == 0 ||
                            tag.rfind("Set.", 0) == 0 || tag.rfind("Queue.", 0) == 0) &&
                           tag.find(".len") == std::string::npos &&
                           tag.find(".capacity") == std::string::npos &&
                           tag.find(".is_empty") == std::string::npos &&
                           tag.find(".get") == std::string::npos &&
                           tag.find(".contains") == std::string::npos) {
                    invalidateContainer(p, identityOf(*call->builtinReceiver));
                }
                // Any non-builtin call may mutate a container passed
                // by ref mut / owned: invalidate those arguments.
                if (!call->builtinTag) {
                    for (size_t i = 0; i < call->args.size(); ++i) {
                        if (i < call->argParamKinds.size() &&
                            call->argParamKinds[i] == MirPlaceKind::Ref)
                            continue;
                        invalidateContainer(p, identityOf(call->args[i]));
                    }
                }
                if (call->result) {
                    if (tag.find(".len") != std::string::npos ||
                        tag.find("chars_count") != std::string::npos)
                        p.values[*call->result] = Interval{0, kInf, true};
                    else if (auto tr = typeRange(call->type))
                        p.values[*call->result] = *tr;
                }
            } else if (const auto* scanInit = std::get_if<MirScanInitInst>(&inst)) {
                // Resolve the matching scan context facts now that
                // ranges/containers before the scan are known.
                for (auto& [body, c] : scanByBody) {
                    if (c.iterableId != identityOf(scanInit->iterable)) continue;
                    auto rit = p.ranges.find(c.iterableId);
                    if (rit != p.ranges.end() && rit->second.start.known &&
                        rit->second.end.known) {
                        i128 lo = rit->second.start.lo;
                        i128 hi = rit->second.end.hi + (rit->second.inclusive ? 1 : 0);
                        c.item = Interval{lo, hi - 1, true};
                        if (rit->second.start.lo == rit->second.start.hi &&
                            rit->second.end.lo == rit->second.end.hi)
                            c.iterations = hi > lo ? hi - lo : 0;
                    } else {
                        auto cit = p.containers.find(c.iterableId);
                        if (cit != p.containers.end() && cit->second.valid) {
                            c.item = cit->second.elem;
                            c.iterations = cit->second.maxLen;
                        }
                    }
                    p.values[c.itemId] = c.item;
                }
            }
        }
        // Accumulator caps for this scan body: find
        // store total <- %t, %t = add total, expr (or mirrored),
        // with total's pre-scan value recorded in p.values before
        // the body widened it. We recompute init from the binding
        // by scanning earlier blocks is complex; instead the cap
        // uses the value interval of total at scan_init time,
        // captured in accumInit when the scan_init was seen.
        (void)accumInit;
    }
    for (auto& [body, c] : scanByBody) p.scans.push_back(c);
    return p;
}

// Second pre-pass for accumulator caps. A cap is an invariant
// claim: at the scan header the accumulator stays inside `bound`
// on every arrival, in mathematical integers, with no wrap.
// That claim is only made when every part is proven:
//   * the binding init is a compile-time constant interval;
//   * the accumulator store in the scan body is the ONLY store
//     to the variable in the function, and nothing else mutates
//     it (no ref-mut call argument/receiver, no field/index
//     store through it) -- a reassignment before the scan or a
//     second increment in the body would falsify the bound;
//   * the scan itself cannot be re-entered (its scan_init is
//     not inside another scan body or a loop), so the iteration
//     count bounds the total number of increments;
//   * the per-iteration increment interval is proven from
//     literals, the scan item, container element facts, or
//     never-mutated constant bindings -- never from a value
//     that could itself grow across iterations;
//   * `bound` fits the accumulator type. A bound outside the
//     type is not an invariant at all: once the running value
//     would cross the type boundary the checked add must trap,
//     and clamping the bound to the type range would invent a
//     proof for neighbouring operations.
// Anything unproven yields no cap; the ordinary widening
// dataflow then keeps every guard it cannot prove.
std::vector<AccumCap> accumulatorCaps(const MirFunction& fn, const PrePass& pre) {
    std::vector<AccumCap> caps;
    std::map<std::string, const ScanContext*> byBody;
    std::set<std::string> scanBodies;
    for (const auto& c : pre.scans) {
        byBody[c.bodyLabel] = &c;
        scanBodies.insert(c.bodyLabel);
    }
    // Temp definitions across the function (SSA names; a name
    // defined twice is ambiguous and proves nothing).
    std::map<std::string, const MirBinaryInst*> allDefs;
    std::map<std::string, const MirUnaryInst*> allUdefs;
    std::map<std::string, const MirIndexInst*> allIdefs;
    std::set<std::string> ambiguousTemps;
    auto noteTemp = [&](const std::string& name) {
        if (allDefs.count(name) || allUdefs.count(name) ||
            allIdefs.count(name))
            ambiguousTemps.insert(name);
    };
    std::map<std::string, int> bindingCount;
    std::map<std::string, std::string> bindingType;
    std::map<std::string, const MirBindingInst*> bindings;
    std::map<std::string, int> storeCount;
    std::set<std::string> otherMutated;
    std::map<std::string, std::vector<size_t>> scanInitBlocks;
    std::map<std::string, size_t> blockIndex;
    for (size_t i = 0; i < fn.blocks.size(); ++i)
        blockIndex[fn.blocks[i].label] = i;
    // Blocks that are the target of a backward branch/goto are
    // loop headers: code there can execute more than once.
    std::set<std::string> loopTargets;
    std::set<std::string> branchTargets;
    for (size_t i = 0; i < fn.blocks.size(); ++i) {
        for (const auto& inst : fn.blocks[i].insts) {
            std::vector<std::string> targets;
            if (const auto* go = std::get_if<MirGotoInst>(&inst))
                targets.push_back(go->targetLabel);
            if (const auto* br = std::get_if<MirBranchInst>(&inst)) {
                targets.push_back(br->trueLabel);
                targets.push_back(br->falseLabel);
            }
            for (const auto& t : targets) {
                branchTargets.insert(t);
                auto it = blockIndex.find(t);
                if (it != blockIndex.end() && it->second <= i)
                    loopTargets.insert(t);
            }
        }
    }
    for (size_t bi = 0; bi < fn.blocks.size(); ++bi) {
        const auto& block = fn.blocks[bi];
        for (const auto& inst : block.insts) {
            if (const auto* bin = std::get_if<MirBinaryInst>(&inst)) {
                noteTemp(bin->result);
                allDefs[bin->result] = bin;
            } else if (const auto* un = std::get_if<MirUnaryInst>(&inst)) {
                noteTemp(un->result);
                allUdefs[un->result] = un;
            } else if (const auto* idx = std::get_if<MirIndexInst>(&inst)) {
                noteTemp(idx->result);
                allIdefs[idx->result] = idx;
            } else if (const auto* bind = std::get_if<MirBindingInst>(&inst)) {
                std::string id = bind->bindingKey.empty() ? bind->name
                                                          : bind->bindingKey;
                ++bindingCount[id];
                bindingType[id] = bind->type;
                bindings[id] = bind;
            } else if (const auto* store = std::get_if<MirStoreInst>(&inst)) {
                std::string id = store->targetBindingKey.empty()
                    ? store->target : store->targetBindingKey;
                ++storeCount[id];
            } else if (const auto* sf = std::get_if<MirStoreFieldInst>(&inst)) {
                otherMutated.insert(identityOf(sf->object));
            } else if (const auto* si = std::get_if<MirStoreIndexInst>(&inst)) {
                otherMutated.insert(identityOf(si->object));
            } else if (const auto* call = std::get_if<MirCallInst>(&inst)) {
                for (size_t i = 0; i < call->args.size(); ++i) {
                    bool refMut = call->args[i].placeKind == MirPlaceKind::RefMut ||
                        (i < call->argParamKinds.size() &&
                         call->argParamKinds[i] == MirPlaceKind::RefMut);
                    if (refMut) otherMutated.insert(identityOf(call->args[i]));
                }
                if (call->builtinReceiver &&
                    call->builtinReceiver->placeKind == MirPlaceKind::RefMut)
                    otherMutated.insert(identityOf(*call->builtinReceiver));
            } else if (const auto* scanInit = std::get_if<MirScanInitInst>(&inst)) {
                scanInitBlocks[identityOf(scanInit->iterable)].push_back(bi);
            }
        }
    }
    // Compile-time constant interval of a value: literals and
    // arithmetic/casts over literals only. Variables never
    // qualify here; constant bindings are handled separately.
    std::function<Interval(const MirValue&, int)> constInterval =
        [&](const MirValue& v, int depth) -> Interval {
        if (auto lit = parseLiteral(v.text)) return point(*lit);
        if (depth > 8 || ambiguousTemps.count(identityOf(v))) return full();
        auto dit = allDefs.find(identityOf(v));
        if (dit != allDefs.end()) {
            Interval a = constInterval(dit->second->left, depth + 1);
            Interval b = constInterval(dit->second->right, depth + 1);
            if (!a.known || !b.known) return full();
            Interval r = arithmetic(dit->second->op, a, b);
            if (auto tr = typeRange(dit->second->type)) r = meet(r, *tr);
            return r;
        }
        auto uit = allUdefs.find(identityOf(v));
        if (uit != allUdefs.end()) {
            Interval a = constInterval(uit->second->operand, depth + 1);
            if (!a.known) return full();
            if (uit->second->op == "-") return Interval{-a.hi, -a.lo, true};
            if (uit->second->op.rfind("as:", 0) == 0) {
                if (auto tr = typeRange(uit->second->type))
                    return meet(a, *tr);
                return a;
            }
        }
        return full();
    };
    std::map<std::string, Interval> bindingInit;
    for (const auto& [id, bind] : bindings) {
        if (bind->init) {
            Interval v = constInterval(*bind->init, 0);
            if (v.known) bindingInit[id] = v;
        }
    }
    for (const auto& block : fn.blocks) {
        auto cit = byBody.find(block.label);
        if (cit == byBody.end() || !cit->second->iterations) continue;
        const ScanContext& ctx = *cit->second;
        // The scan must run at most once, and its body must be
        // entered only from the scan header (no branch/goto
        // re-entry that would run the store extra times).
        auto siit = scanInitBlocks.find(ctx.iterableId);
        if (siit == scanInitBlocks.end() || siit->second.size() != 1)
            continue;
        const std::string& initLabel = fn.blocks[siit->second[0]].label;
        if (scanBodies.count(initLabel) || loopTargets.count(initLabel))
            continue;
        if (branchTargets.count(block.label)) continue;
        std::function<Interval(const MirValue&, const std::string&, int)>
            exprInterval = [&](const MirValue& v, const std::string& totalId,
                               int depth) -> Interval {
            if (auto lit = parseLiteral(v.text)) return point(*lit);
            std::string id = identityOf(v);
            if (id == totalId) return full();
            if (id == ctx.itemId) return ctx.item;
            if (depth > 8 || ambiguousTemps.count(id)) return full();
            auto dit = allDefs.find(id);
            if (dit != allDefs.end()) {
                Interval a = exprInterval(dit->second->left, totalId, depth + 1);
                Interval b = exprInterval(dit->second->right, totalId, depth + 1);
                if (!a.known || !b.known) return full();
                Interval r = arithmetic(dit->second->op, a, b);
                if (auto tr = typeRange(dit->second->type)) r = meet(r, *tr);
                return r;
            }
            auto uit = allUdefs.find(id);
            if (uit != allUdefs.end()) {
                Interval a = exprInterval(uit->second->operand, totalId, depth + 1);
                if (!a.known) return full();
                if (uit->second->op == "-")
                    return Interval{-a.hi, -a.lo, true};
                if (uit->second->op.rfind("as:", 0) == 0) {
                    if (auto tr = typeRange(uit->second->type))
                        return meet(a, *tr);
                    return a;
                }
                return full();
            }
            auto iit = allIdefs.find(id);
            if (iit != allIdefs.end()) {
                auto cont = pre.containers.find(identityOf(iit->second->object));
                if (cont != pre.containers.end() && cont->second.valid)
                    return cont->second.elem;
                return full();
            }
            // A never-mutated constant binding.
            auto bit = bindingInit.find(id);
            if (bit != bindingInit.end() && bindingCount[id] == 1 &&
                storeCount[id] == 0 && !otherMutated.count(id))
                return bit->second;
            return full();
        };
        for (const auto& inst : block.insts) {
            const auto* store = std::get_if<MirStoreInst>(&inst);
            if (!store) continue;
            std::string totalId = store->targetBindingKey.empty()
                ? store->target : store->targetBindingKey;
            // The pattern store must be the variable's only
            // mutation in the whole function.
            if (storeCount[totalId] != 1 || otherMutated.count(totalId) ||
                bindingCount[totalId] != 1)
                continue;
            auto dit = allDefs.find(identityOf(store->value));
            if (dit == allDefs.end() || ambiguousTemps.count(dit->first))
                continue;
            const MirBinaryInst& bin = *dit->second;
            if (bin.op != "add" && bin.op != "sub") continue;
            const MirValue* expr = nullptr;
            bool negated = false;
            if (identityOf(bin.left) == totalId) {
                expr = &bin.right;
                negated = bin.op == "sub";
            } else if (bin.op == "add" && identityOf(bin.right) == totalId) {
                expr = &bin.left;
            } else {
                continue;
            }
            Interval e = exprInterval(*expr, totalId, 0);
            if (!e.known) continue;
            if (negated) e = Interval{-e.hi, -e.lo, true};
            auto iit = bindingInit.find(totalId);
            if (iit == bindingInit.end() || !iit->second.known) continue;
            i128 n = *ctx.iterations;
            Interval bound{
                satAdd(iit->second.lo, e.lo < 0 ? satMul(n, e.lo) : 0),
                satAdd(iit->second.hi, e.hi > 0 ? satMul(n, e.hi) : 0),
                true};
            bound = hull(bound, iit->second);
            if (!fitsType(bound, bin.type)) continue;
            auto tit = bindingType.find(totalId);
            if (tit != bindingType.end() && !fitsType(bound, tit->second))
                continue;
            caps.push_back(AccumCap{ctx.headerLabel, totalId, bound});
        }
    }
    return caps;
}

State joinStates(const State& a, const State& b) {
    State r = a;
    for (const auto& [k, v] : b.values) {
        auto it = r.values.find(k);
        r.values[k] = it == r.values.end() ? v : hull(it->second, v);
    }
    for (const auto& [k, v] : b.comparisons) r.comparisons.try_emplace(k, v);
    for (const auto& [k, v] : b.boolProvenance) r.boolProvenance.try_emplace(k, v);
    for (const auto& [k, v] : b.closures) r.closures.try_emplace(k, v);
    for (const auto& [k, v] : b.ranges) r.ranges.try_emplace(k, v);
    for (const auto& [k, v] : b.containers) {
        auto it = r.containers.find(k);
        if (it == r.containers.end()) r.containers[k] = v;
        else {
            it->second.elem = hull(it->second.elem, v.elem);
            if (it->second.maxLen && v.maxLen)
                it->second.maxLen = std::max(*it->second.maxLen, *v.maxLen);
            else
                it->second.maxLen = std::nullopt;
            it->second.valid = it->second.valid && v.valid;
        }
    }
    return r;
}

bool statesEqual(const State& a, const State& b) {
    if (a.values.size() != b.values.size()) return false;
    for (const auto& [k, v] : a.values) {
        auto it = b.values.find(k);
        if (it == b.values.end() || !same(v, it->second)) return false;
    }
    return true;
}

void refineBranch(State& s, const Comparison& cmp, bool truth) {
    // Refine one side when the other is a known interval.
    auto refine = [&](const MirValue& var, const Interval& other, bool varIsLeft) {
        if (!other.known) return;
        std::string id = identityOf(var);
        if (parseLiteral(var.text)) return;
        Interval cur = valueInterval(s, var);
        if (!cur.known) cur = typeRange(var.type).value_or(full());
        Interval bound = cur;
        std::string op = cmp.op;
        if (!varIsLeft) {
            if (op == "lt") op = "gt";
            else if (op == "gt") op = "lt";
            else if (op == "lte") op = "gte";
            else if (op == "gte") op = "lte";
        }
        if (!truth) {
            if (op == "lt") op = "gte";
            else if (op == "gte") op = "lt";
            else if (op == "lte") op = "gt";
            else if (op == "gt") op = "lte";
            else if (op == "eq") op = "neq";
            else if (op == "neq") op = "eq";
        }
        if (op == "lt") bound.hi = std::min(bound.hi, other.hi - 1);
        else if (op == "lte") bound.hi = std::min(bound.hi, other.hi);
        else if (op == "gt") bound.lo = std::max(bound.lo, other.lo + 1);
        else if (op == "gte") bound.lo = std::max(bound.lo, other.lo);
        else if (op == "eq") bound = meet(bound, other);
        else return;
        bound.known = true;
        if (bound.lo <= bound.hi) s.values[id] = bound;
    };
    refine(cmp.left, valueInterval(s, cmp.right), true);
    refine(cmp.right, valueInterval(s, cmp.left), false);
}

struct Analyzer {
    MirFunction& fn;
    PrePass pre;
    std::vector<AccumCap> caps;
    std::map<std::string, const ScanContext*> scanByHeader;
    bool marking = false;
    bool markingAllowed = true;
    int depth = 0;
    std::set<std::string> callStack;
    std::map<std::string, MirFunction*>* moduleFns = nullptr;
    std::vector<Interval> entryParams;
    Interval returnInterval;
    // temp -> closure fact from Closure.create, consumed by binding
    std::map<std::string, State::ClosureFact> pendingClosures;

    Interval transferBlock(const MirBlock& block, State& s) {
        for (auto& inst : const_cast<MirBlock&>(block).insts) {
            transferInst(inst, s);
        }
        return full();
    }

    void transferInst(MirInst& inst, State& s) {
        if (auto* bind = std::get_if<MirBindingInst>(&inst)) {
            std::string id = bind->bindingKey.empty() ? bind->name : bind->bindingKey;
            if (bind->init) s.values[id] = valueInterval(s, *bind->init);
            else if (auto tr = typeRange(bind->type)) s.values[id] = *tr;
            auto cit = pre.containers.find(id);
            if (cit != pre.containers.end()) s.containers[id] = cit->second;
            if (bind->init) {
                auto pit = pendingClosures.find(identityOf(*bind->init));
                if (pit != pendingClosures.end()) { s.closures[id] = pit->second; s.closures[bind->name] = pit->second; }
            }
        } else if (auto* store = std::get_if<MirStoreInst>(&inst)) {
            std::string id = store->targetBindingKey.empty()
                ? store->target : store->targetBindingKey;
            s.values[id] = valueInterval(s, store->value);
            auto cit = s.comparisons.find(identityOf(store->value));
            if (cit != s.comparisons.end()) {
                auto prov = s.trueComparisons;
                prov.push_back(cit->second);
                s.boolProvenance[id] = prov;
            }
        } else if (auto* bin = std::get_if<MirBinaryInst>(&inst)) {
            Interval a = valueInterval(s, bin->left);
            Interval b = valueInterval(s, bin->right);
            if (bin->op == "range_exclusive" || bin->op == "range_inclusive") {
                s.ranges[bin->result] = RangeFact{a, b, bin->op == "range_inclusive"};
                return;
            }
            if (bin->op == "eq" || bin->op == "neq" || bin->op == "lt" ||
                bin->op == "lte" || bin->op == "gt" || bin->op == "gte") {
                s.comparisons[bin->result] = Comparison{bin->op, bin->left, bin->right};
                s.values[bin->result] = Interval{0, 1, true};
                return;
            }
            Interval r = arithmetic(bin->op, a, b);
            if (marking && markingAllowed && bin->overflow == OverflowCheck::Panic) {
                bool proven = false;
                if (bin->op == "div" || bin->op == "rem") {
                    // Overflow only MIN / -1 (rem result always fits;
                    // zero divisor is a separate guard the backend
                    // keeps regardless of this tag).
                    auto tr = typeRange(bin->type);
                    proven = bin->op == "rem" ||
                        (tr && a.known && b.known &&
                         !(a.lo <= tr->lo && a.hi >= tr->lo && b.lo <= -1 && b.hi >= -1));
                } else {
                    proven = fitsType(r, bin->type);
                }
                if (proven) bin->overflow = OverflowCheck::None;
            }
            if (auto tr = typeRange(bin->type)) r = meet(r, *tr);
            s.values[bin->result] = r;
        } else if (auto* un = std::get_if<MirUnaryInst>(&inst)) {
            Interval a = valueInterval(s, un->operand);
            Interval r = full();
            if (un->op == "-") {
                if (a.known) r = Interval{-a.hi, -a.lo, true};
                if (marking && markingAllowed && un->overflow == OverflowCheck::Panic &&
                    fitsType(r, un->type))
                    un->overflow = OverflowCheck::None;
            } else if (un->op.rfind("as:", 0) == 0) {
                r = a;
                if (marking && markingAllowed && un->overflow == OverflowCheck::Panic &&
                    fitsType(a, un->type))
                    un->overflow = OverflowCheck::None;
            } else if (auto tr = typeRange(un->type)) {
                r = *tr;
            }
            if (auto tr = typeRange(un->type)) r = meet(r, *tr);
            s.values[un->result] = r;
        } else if (auto* call = std::get_if<MirCallInst>(&inst)) {
            const std::string tag = call->builtinTag.value_or("");
            if (tag == "Closure.create" && call->result) {
                pendingClosures[*call->result] =
                    State::ClosureFact{call->callee, call->args};
            }
            std::optional<Interval> summary;
            if (moduleFns && depth < 4) {
                std::string targetName;
                std::vector<Interval> argIntervals;
                if (tag == "Closure.call") {
                    auto cit = s.closures.find(call->callee);
                    if (cit != s.closures.end()) {
                        targetName = cit->second.fnName;
                        for (const auto& cap : cit->second.captures)
                            argIntervals.push_back(valueInterval(s, cap));
                        for (const auto& a : call->args)
                            argIntervals.push_back(valueInterval(s, a));
                    }
                } else if (!call->builtinTag && !call->externalInfo) {
                    targetName = call->calleeSymbol.empty() ? call->callee
                                                            : call->calleeSymbol;
                    for (const auto& a : call->args)
                        argIntervals.push_back(valueInterval(s, a));
                }
                auto fit = targetName.empty() ? moduleFns->end()
                                              : moduleFns->find(targetName);
                if (fit != moduleFns->end() && fit->second->typeParams.empty() &&
                    !callStack.contains(fit->second->name)) {
                    Analyzer sub{*fit->second};
                    sub.markingAllowed = false;
                    sub.depth = depth + 1;
                    sub.callStack = callStack;
                    sub.callStack.insert(fit->second->name);
                    sub.moduleFns = moduleFns;
                    sub.entryParams = argIntervals;
                    sub.run();
                    if (sub.returnInterval.known) summary = sub.returnInterval;
                }
            }
            if (call->result) {
                Interval r = summary.value_or(full());
                if (summary) {
                    // keep summary interval
                } else if (tag.find(".len") != std::string::npos ||
                    tag.find(".capacity") != std::string::npos ||
                    tag.find("chars_count") != std::string::npos ||
                    tag.find(".size") != std::string::npos) {
                    r = Interval{0, kInf, true};
                    // Container len bound from construction facts.
                    if (call->builtinReceiver) {
                        auto cit = s.containers.find(identityOf(*call->builtinReceiver));
                        if (cit != s.containers.end() && cit->second.valid &&
                            cit->second.maxLen)
                            r.hi = *cit->second.maxLen;
                    }
                } else if (auto tr = typeRange(call->type)) {
                    r = *tr;
                }
                if (auto tr = typeRange(call->type)) r = meet(r, *tr);
                s.values[*call->result] = r;
            }
            // A ref mut argument may be mutated by the callee:
            // its interval and container fact die here.
            if (!call->builtinTag) {
                for (size_t i = 0; i < call->args.size(); ++i) {
                    if (i < call->argParamKinds.size() &&
                        call->argParamKinds[i] == MirPlaceKind::RefMut) {
                        std::string id = identityOf(call->args[i]);
                        if (auto tr = typeRange(call->args[i].type))
                            s.values[id] = *tr;
                        auto cit = s.containers.find(id);
                        if (cit != s.containers.end()) cit->second.valid = false;
                    }
                }
            }
        } else if (auto* scan = std::get_if<MirScanInst>(&inst)) {
            std::string itemId = scan->itemBindingKey.empty()
                ? scan->itemName : scan->itemBindingKey;
            Interval item = full();
            auto rit = s.ranges.find(identityOf(scan->iterable));
            if (rit != s.ranges.end() && rit->second.start.known &&
                rit->second.end.known) {
                i128 hi = rit->second.end.hi + (rit->second.inclusive ? 0 : -1);
                item = Interval{rit->second.start.lo, hi, true};
            } else {
                auto cit = s.containers.find(identityOf(scan->iterable));
                if (cit != s.containers.end() && cit->second.valid)
                    item = cit->second.elem;
                else if (auto tr = typeRange(scan->itemType))
                    item = *tr;
            }
            if (auto tr = typeRange(scan->itemType)) item = meet(item, *tr);
            s.values[itemId] = item;
            if (!scan->indexName.empty()) {
                std::string idxId = scan->indexBindingKey.empty()
                    ? scan->indexName : scan->indexBindingKey;
                s.values[idxId] = Interval{0, kInf, true};
            }
        } else if (auto* ret = std::get_if<MirReturnInst>(&inst)) {
            returnInterval = hull(returnInterval, valueInterval(s, ret->value));
        } else if (auto* field = std::get_if<MirFieldInst>(&inst)) {
            if (auto tr = typeRange(field->type)) s.values[field->result] = *tr;
        } else if (auto* index = std::get_if<MirIndexInst>(&inst)) {
            Interval r = full();
            auto cit = s.containers.find(identityOf(index->object));
            if (cit != s.containers.end() && cit->second.valid)
                r = cit->second.elem;
            else if (auto tr = typeRange(index->type))
                r = *tr;
            if (auto tr = typeRange(index->type)) r = meet(r, *tr);
            s.values[index->result] = r;
        } else if (auto* pick = std::get_if<MirPickInst>(&inst)) {
            for (const auto& c : pick->cases)
                for (size_t i = 0; i < c.bindings.size(); ++i) {
                    std::string id = i < c.bindingKeys.size() && !c.bindingKeys[i].empty()
                        ? c.bindingKeys[i] : c.bindings[i];
                    s.values[id] = full();
                }
        } else if (auto* tryInst = std::get_if<MirTryInst>(&inst)) {
            s.values[tryInst->okBindingKey.empty() ? tryInst->okName
                                                   : tryInst->okBindingKey] = full();
            s.values[tryInst->failBindingKey.empty() ? tryInst->failName
                                                     : tryInst->failBindingKey] = full();
        }
    }

    void run() {
        // Compile-time budget: deeply nested scans make the
        // interval dataflow superlinear; skipping is
        // conservative (every guard stays).
        size_t scanCount = 0;
        for (const auto& block : fn.blocks)
            for (const auto& inst : block.insts)
                if (std::get_if<MirScanInst>(&inst)) ++scanCount;
        if (scanCount > 24 || fn.blocks.size() > 160) return;
        pre = runPrePass(fn);
        caps = accumulatorCaps(fn, pre);
        MirCfg cfg = buildMirCfg(fn);
        const size_t n = fn.blocks.size();
        if (n == 0) return;
        std::vector<State> in(n), out(n);
        std::vector<bool> seen(n, false);
        State entry;
        for (size_t i = 0; i < fn.params.size(); ++i) {
            const auto& param = fn.params[i];
            Interval v = i < entryParams.size() ? entryParams[i] : full();
            if (auto tr = typeRange(param.type)) v = meet(v, *tr);
            entry.values[param.bindingKey.empty() ? param.name
                                                  : param.bindingKey] = v;
        }
        in[0] = entry;
        seen[0] = true;
        // Loop headers: blocks with a predecessor later in RPO.
        std::map<size_t, size_t> rpoPos;
        for (size_t i = 0; i < cfg.reversePostOrder.size(); ++i)
            rpoPos[cfg.reversePostOrder[i]] = i;
        std::set<size_t> headers;
        for (const auto& e : cfg.edges) {
            if (e.to && rpoPos.count(e.from) && rpoPos.count(*e.to) &&
                rpoPos[e.from] > rpoPos[*e.to])
                headers.insert(*e.to);
        }
        std::map<std::pair<size_t, std::string>, int> widenCount;
        bool converged = false;
        for (int iter = 0; iter < 64; ++iter) {
            bool changed = false;
            for (size_t bi : cfg.reversePostOrder) {
                State s = in[bi];
                // Accumulator caps at scan headers.
                for (const auto& cap : caps) {
                    if (fn.blocks[bi].label == cap.headerLabel) {
                        auto it = s.values.find(cap.var);
                        if (it != s.values.end() && it->second.known)
                            it->second = meet(it->second, cap.bound);
                    }
                }
                transferBlock(fn.blocks[bi], s);
                if (!statesEqual(s, out[bi])) {
                    out[bi] = s;
                    changed = true;
                }
                for (size_t ei : cfg.successors[bi]) {
                    const MirEdge& e = cfg.edges[ei];
                    if (!e.to) continue;
                    State edgeState = out[bi];
                    if (e.kind == MirEdgeKind::BranchTrue ||
                        e.kind == MirEdgeKind::BranchFalse) {
                        const auto& inst = fn.blocks[bi].insts[e.instIndex];
                        if (const auto* branch = std::get_if<MirBranchInst>(&inst)) {
                            std::string condId = identityOf(branch->condition);
                            auto cit = edgeState.comparisons.find(condId);
                            if (cit != edgeState.comparisons.end()) {
                                refineBranch(edgeState, cit->second,
                                             e.kind == MirEdgeKind::BranchTrue);
                                if (e.kind == MirEdgeKind::BranchTrue)
                                    edgeState.trueComparisons.push_back(cit->second);
                            } else if (e.kind == MirEdgeKind::BranchTrue) {
                                auto pit = edgeState.boolProvenance.find(condId);
                                if (pit != edgeState.boolProvenance.end())
                                    for (const auto& c : pit->second)
                                        refineBranch(edgeState, c, true);
                            }
                        }
                    }
                    if (!seen[*e.to]) {
                        in[*e.to] = edgeState;
                        seen[*e.to] = true;
                        changed = true;
                    } else {
                        State joined = joinStates(in[*e.to], edgeState);
                        if (headers.count(*e.to)) {
                            // Widen expanding bounds to full, except
                            // accumulator-capped variables.
                            for (auto& [k, v] : joined.values) {
                                auto old = in[*e.to].values.find(k);
                                if (old == in[*e.to].values.end() ||
                                    !old->second.known || !v.known)
                                    continue;
                                bool capped = false;
                                for (const auto& cap : caps)
                                    if (cap.var == k &&
                                        fn.blocks[*e.to].label == cap.headerLabel)
                                        capped = true;
                                if (capped) {
                                    // Widen straight to the proven
                                    // cap bound. Meeting the
                                    // growing value with the bound
                                    // instead would advance the
                                    // header interval one increment
                                    // per dataflow iteration, so a
                                    // long scan exhausts the
                                    // iteration budget long before
                                    // the true bound is reached and
                                    // marking would run on an
                                    // unconverged, too-narrow state.
                                    for (const auto& cap : caps)
                                        if (cap.var == k &&
                                            fn.blocks[*e.to].label ==
                                                cap.headerLabel)
                                            v = cap.bound;
                                    continue;
                                }
                                // Delayed widening: bounds that
                                // converge in a step or two (modulo
                                // accumulators) keep their proof;
                                // only repeated expansion widens.
                                int& wc = widenCount[{*e.to, k}];
                                if (v.lo < old->second.lo || v.hi > old->second.hi)
                                    ++wc;
                                if (wc > 2) {
                                    if (v.lo < old->second.lo) v.lo = -kInf;
                                    if (v.hi > old->second.hi) v.hi = kInf;
                                }
                            }
                        }
                        if (!statesEqual(joined, in[*e.to])) {
                            in[*e.to] = joined;
                            changed = true;
                        }
                    }
                }
            }
            if (!changed) {
                converged = true;
                break;
            }
        }
        if (!converged) {
            // An unconverged state is a too-narrow
            // under-approximation of the values that can arrive:
            // marking from it could drop a guard that a later
            // iteration would have proven necessary, and a
            // return summary from it would poison callers the
            // same way. Keep every guard and report no summary.
            returnInterval = full();
            return;
        }
        // Marking pass with final in-states.
        marking = true;
        for (size_t bi : cfg.reversePostOrder) {
            State s = in[bi];
            for (const auto& cap : caps) {
                if (fn.blocks[bi].label == cap.headerLabel) {
                    auto it = s.values.find(cap.var);
                    if (it != s.values.end() && it->second.known)
                        it->second = meet(it->second, cap.bound);
                }
            }
            transferBlock(fn.blocks[bi], s);
        }
        marking = false;
    }
};

} // namespace

void relaxProvenOverflowChecks(MirProgram& program) {
    // Return summaries are module-local: a callee in another
    // module keeps the full type range (conservative).
    for (auto& module : program.modules) {
        std::map<std::string, MirFunction*> fns;
        for (auto& decl : module.decls) {
            if (auto* fn = std::get_if<MirFunction>(&decl)) {
                fns[fn->name] = fn;
                fns[module.name + "::" + fn->name] = fn;
            }
        }
        for (auto& decl : module.decls) {
            if (auto* fn = std::get_if<MirFunction>(&decl)) {
                if (!fn->typeParams.empty()) continue;
                Analyzer analyzer{*fn};
                analyzer.moduleFns = &fns;
                analyzer.callStack.insert(fn->name);
                analyzer.run();
            }
        }
    }
}

} // namespace claw::frontend::mir_analysis
