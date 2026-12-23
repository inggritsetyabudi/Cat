#include "claw_ir/mir/analysis/borrow_check/mir_borrow_check.h"

#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace claw::frontend::mir_analysis {

namespace {

struct Provenance {
    // Root owner binding key (a non-borrow place, or a borrow
    // parameter whose owner lives outside this function).
    std::string rootKey;
    std::string rootName;
    // Immediate source borrow key when created from another borrow.
    std::string parentKey;
    bool mut = false;
    std::string name;
    // Field/index path from the root to the borrowed place
    // (empty = the whole root). ownPath is this creation's
    // segment; path joins it under the parent borrow's path.
    std::string ownPath;
    std::string path;
};

struct Creation {
    std::string sourceKey;
    std::string sourceName;
    MirPlaceKind sourceKind = MirPlaceKind::Unknown;
    bool mut = false;
    std::string name;
    std::string path;
};

std::string joinPath(const std::string& parent, const std::string& child) {
    if (parent.empty()) {
        return child;
    }
    if (child.empty()) {
        return parent;
    }
    return parent + "." + child;
}

// Two paths into one root overlap when one is a prefix of the
// other (segment-wise, "*" matches any segment): borrowing
// holder.values conflicts with mutating holder or holder.values,
// never with mutating holder.other.
bool pathsOverlap(const std::string& a, const std::string& b) {
    size_t ai = 0;
    size_t bi = 0;
    while (ai < a.size() && bi < b.size()) {
        const size_t aEnd = a.find('.', ai);
        const size_t bEnd = b.find('.', bi);
        const std::string aSeg = a.substr(
            ai, aEnd == std::string::npos ? std::string::npos : aEnd - ai);
        const std::string bSeg = b.substr(
            bi, bEnd == std::string::npos ? std::string::npos : bEnd - bi);
        if (aSeg != "*" && bSeg != "*" && aSeg != bSeg) {
            return false;
        }
        ai = aEnd == std::string::npos ? a.size() : aEnd + 1;
        bi = bEnd == std::string::npos ? b.size() : bEnd + 1;
    }
    return true;
}

using EventList = std::vector<MirOperandEvent>;

std::string display(const std::string& name) {
    return name.empty() ? std::string("a binding") : "'" + name + "'";
}

} // namespace

MirBorrowCheckResult checkMirBorrows(
    const std::string& moduleName,
    const MirFunction& fn,
    const MirCfg& cfg,
    const MirSignatures& signatures) {
    MirBorrowCheckResult result;
    if (fn.blocks.empty()) {
        return result;
    }

    // Events per block/instruction, computed once.
    std::vector<std::vector<EventList>> blockEvents(fn.blocks.size());
    for (size_t b = 0; b < fn.blocks.size(); ++b) {
        for (const MirInst& inst : fn.blocks[b].insts) {
            blockEvents[b].push_back(mirInstEvents(inst, signatures));
        }
    }

    // --- Provenance collection -------------------------------------
    // Borrow creations keyed by created binding key, and by temp
    // slot name for borrows that land in a result slot first.
    std::unordered_map<std::string, Creation> byKey;
    std::unordered_map<std::string, Creation> byTemp;
    std::unordered_set<std::string> ambiguousTemp;
    std::unordered_map<std::string, std::string> bindingNames;
    std::unordered_set<std::string> borrowBindingKeys;
    std::unordered_set<std::string> definedInFunction;

    const auto noteCreation = [&](const MirOperandEvent& event) {
        Creation creation;
        creation.sourceKey = event.key;
        creation.sourceName = event.name;
        creation.sourceKind = event.placeKind;
        creation.mut = event.kind == MirEventKind::BorrowMut;
        creation.name = event.createsName;
        creation.path = event.path;
        // Binding init from a borrow temp (`val m = ref mut
        // holder.other`): the init event names only the temp, so
        // chain through the temp slot's creation (field-address
        // projection, call-returned borrow) instead of recording
        // an anonymous source.
        if (creation.sourceKey.empty() && !event.createsKey.empty() &&
            !ambiguousTemp.count(event.valueText)) {
            const auto temp = byTemp.find(event.valueText);
            if (temp != byTemp.end()) {
                const bool mut = creation.mut;
                creation = temp->second;
                creation.mut = mut;
                creation.name = event.createsName;
                creation.path = joinPath(temp->second.path, event.path);
            }
        }
        if (!event.createsKey.empty()) {
            byKey[event.createsKey] = creation;
            borrowBindingKeys.insert(event.createsKey);
        } else if (!event.createsName.empty()) {
            const auto existing = byTemp.find(event.createsName);
            if (existing != byTemp.end() &&
                (existing->second.sourceKey != creation.sourceKey ||
                 existing->second.mut != creation.mut ||
                 existing->second.path != creation.path)) {
                ambiguousTemp.insert(event.createsName);
            } else {
                byTemp[event.createsName] = creation;
            }
        }
    };

    for (const auto& events : blockEvents) {
        for (const EventList& instEvents : events) {
            for (const MirOperandEvent& event : instEvents) {
                if (!event.key.empty() && bindingNames[event.key].empty()) {
                    bindingNames[event.key] = event.name;
                }
                if ((event.kind == MirEventKind::Borrow ||
                     event.kind == MirEventKind::BorrowMut) &&
                    (!event.createsKey.empty() ||
                     !event.createsName.empty())) {
                    noteCreation(event);
                }
                if (event.kind == MirEventKind::Define && !event.key.empty()) {
                    if (!event.redefine) {
                        definedInFunction.insert(event.key);
                    }
                    if (event.placeKind == MirPlaceKind::Ref ||
                        event.placeKind == MirPlaceKind::RefMut) {
                        borrowBindingKeys.insert(event.key);
                        // Init from a temp slot that received a borrow
                        // (if/pick result, ref mut projection): adopt
                        // the temp's creation when it is unambiguous.
                        if (!byKey.count(event.key) &&
                            !ambiguousTemp.count(event.valueText)) {
                            const auto temp = byTemp.find(event.valueText);
                            if (temp != byTemp.end()) {
                                Creation creation = temp->second;
                                creation.name = event.name;
                                byKey[event.key] = creation;
                            }
                        }
                    }
                }
                // A use of a ref/ref mut place that is never defined
                // here is a borrow parameter: its own root.
                if ((event.placeKind == MirPlaceKind::Ref ||
                     event.placeKind == MirPlaceKind::RefMut) &&
                    !event.key.empty() &&
                    event.kind != MirEventKind::Define) {
                    borrowBindingKeys.insert(event.key);
                }
            }
        }
    }

    // Resolve roots through parent borrows (fixpoint; chains are
    // short and acyclic by construction, the bound is a guard).
    std::unordered_map<std::string, Provenance> provenance;
    for (const std::string& key : borrowBindingKeys) {
        Provenance prov;
        prov.name = bindingNames[key];
        const auto creation = byKey.find(key);
        if (creation != byKey.end()) {
            prov.mut = creation->second.mut;
            prov.ownPath = creation->second.path;
            prov.path = creation->second.path;
            prov.name = creation->second.name.empty() ? prov.name
                                                      : creation->second.name;
            const bool sourceIsBorrow =
                creation->second.sourceKind == MirPlaceKind::Ref ||
                creation->second.sourceKind == MirPlaceKind::RefMut ||
                borrowBindingKeys.count(creation->second.sourceKey);
            if (sourceIsBorrow && !creation->second.sourceKey.empty()) {
                prov.parentKey = creation->second.sourceKey;
                prov.rootKey = creation->second.sourceKey;
                prov.rootName = creation->second.sourceName;
            } else {
                prov.rootKey = creation->second.sourceKey;
                prov.rootName = creation->second.sourceName;
            }
        } else if (!definedInFunction.count(key)) {
            // Borrow parameter: owner is outside this function.
            prov.rootKey = key;
            prov.rootName = prov.name;
            prov.mut = true; // refined below from use kinds if shared
            for (const auto& events : blockEvents) {
                for (const EventList& instEvents : events) {
                    for (const MirOperandEvent& event : instEvents) {
                        if (event.key == key &&
                            event.placeKind == MirPlaceKind::Ref) {
                            prov.mut = false;
                        }
                    }
                }
            }
        } else {
            ++result.untrackedBorrowBindings;
            continue;
        }
        if (prov.rootKey.empty()) {
            ++result.untrackedBorrowBindings;
            continue;
        }
        provenance[key] = std::move(prov);
    }
    for (size_t round = 0; round < provenance.size() + 1; ++round) {
        bool changed = false;
        for (auto& [key, prov] : provenance) {
            if (prov.parentKey.empty()) {
                continue;
            }
            const auto parent = provenance.find(prov.parentKey);
            if (parent == provenance.end()) {
                continue;
            }
            if (parent->second.rootKey != prov.rootKey) {
                prov.rootKey = parent->second.rootKey;
                prov.rootName = parent->second.rootName;
                changed = true;
            }
            const std::string joined =
                joinPath(parent->second.path, prov.ownPath);
            if (joined != prov.path) {
                prov.path = joined;
                changed = true;
            }
        }
        if (!changed) {
            break;
        }
    }
    result.trackedBorrows = provenance.size();
    if (provenance.empty()) {
        return result;
    }

    const auto rootOf = [&](const std::string& key) {
        const auto found = provenance.find(key);
        return found == provenance.end() ? key : found->second.rootKey;
    };
    const auto isAncestor = [&](const std::string& maybeAncestor,
                                const std::string& key) {
        std::string current = key;
        for (size_t depth = 0; depth < provenance.size() + 1; ++depth) {
            const auto found = provenance.find(current);
            if (found == provenance.end() || found->second.parentKey.empty()) {
                return false;
            }
            current = found->second.parentKey;
            if (current == maybeAncestor) {
                return true;
            }
        }
        return false;
    };

    // --- Backward may-liveness of borrow bindings ------------------
    // A Define kills the binding's liveness, including a plain
    // store that rebinds a carrier (`r = ref x`): uses after the
    // store read the new borrow, so the old one is dead across an
    // owner mutation before the store. Writing through a borrow
    // is a Mutate event, not a Define, so `cell = 5` keeps the
    // carrier live. Events run in reverse within an instruction
    // so a right-hand-side use (`r = r`) stays live before the
    // store that kills it.
    const auto applyBackward = [&](
        std::unordered_set<std::string>& live, const EventList& events) {
        for (size_t ei = events.size(); ei-- > 0;) {
            const MirOperandEvent& event = events[ei];
            // A borrow creation defines its carrier: liveness of
            // the created binding does not flow before it. This
            // is the kill that keeps a scan item (redefined at
            // the scan header every iteration) from looking live
            // across an owner mutation after the scan, on the
            // loop path back into the next scan.
            if (!event.createsKey.empty() &&
                provenance.count(event.createsKey)) {
                live.erase(event.createsKey);
            }
            if (event.provenanceOnly || event.key.empty() ||
                !provenance.count(event.key)) {
                continue;
            }
            if (event.kind == MirEventKind::Define) {
                live.erase(event.key);
            } else {
                live.insert(event.key);
            }
        }
    };
    const size_t count = fn.blocks.size();
    std::vector<std::unordered_set<std::string>> liveIn(count), liveOut(count);
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t ri = cfg.reversePostOrder.size(); ri-- > 0;) {
            const size_t b = cfg.reversePostOrder[ri];
            std::unordered_set<std::string> out;
            for (const size_t edgeIndex : cfg.successors[b]) {
                const MirEdge& edge = cfg.edges[edgeIndex];
                if (edge.to.has_value() && cfg.reachable[*edge.to]) {
                    out.insert(liveIn[*edge.to].begin(),
                               liveIn[*edge.to].end());
                }
            }
            std::unordered_set<std::string> live = out;
            for (size_t ii = blockEvents[b].size(); ii-- > 0;) {
                applyBackward(live, blockEvents[b][ii]);
            }
            if (out != liveOut[b] || live != liveIn[b]) {
                liveOut[b] = std::move(out);
                liveIn[b] = std::move(live);
                changed = true;
            }
        }
    }

    // Effective path of an event into its root: the path of the
    // borrow it acts through, joined with the event's own field
    // segment. Whole-root events keep the empty path and overlap
    // every borrow of the root.
    const auto effectivePath = [&](const MirOperandEvent& event) {
        const auto found = provenance.find(event.key);
        return joinPath(
            found == provenance.end() ? std::string{}
                                      : found->second.path,
            event.path);
    };

    // --- Conflict scan ---------------------------------------------
    std::unordered_set<std::string> reported;
    const auto report = [&](const std::string& code, size_t blockIndex,
                            const MirOperandEvent& event,
                            const std::string& message) {
        const std::string dedup = code + "|" + event.key + "|" +
            std::to_string(event.span.line) + ":" +
            std::to_string(event.span.column) + "|" + message;
        if (!reported.insert(dedup).second) {
            return;
        }
        MirFinding finding;
        finding.severity = MirFindingSeverity::Definite;
        finding.code = code;
        finding.moduleName = moduleName;
        finding.functionName = fn.name;
        finding.blockLabel = fn.blocks[blockIndex].label;
        finding.span = event.span;
        finding.bindingKey = event.key;
        finding.message = message;
        result.findings.push_back(std::move(finding));
    };

    for (const size_t b : cfg.reversePostOrder) {
        // Live-after set per instruction, from the block live-out.
        std::vector<std::unordered_set<std::string>> liveAfter(
            blockEvents[b].size());
        std::unordered_set<std::string> live = liveOut[b];
        for (size_t ii = blockEvents[b].size(); ii-- > 0;) {
            liveAfter[ii] = live;
            applyBackward(live, blockEvents[b][ii]);
        }

        for (size_t ii = 0; ii < blockEvents[b].size(); ++ii) {
            const EventList& events = blockEvents[b][ii];
            const auto& liveBorrows = liveAfter[ii];

            // Intra-instruction conflicts (one call borrowing the
            // same owner twice, or borrowing and moving it).
            for (size_t i = 0; i < events.size(); ++i) {
                for (size_t j = i + 1; j < events.size(); ++j) {
                    const MirOperandEvent& a = events[i];
                    const MirOperandEvent& c = events[j];
                    if (a.provenanceOnly || c.provenanceOnly ||
                        a.key.empty() || c.key.empty() ||
                        rootOf(a.key) != rootOf(c.key) ||
                        !pathsOverlap(effectivePath(a), effectivePath(c))) {
                        continue;
                    }
                    const bool aMutBorrow =
                        a.kind == MirEventKind::BorrowMut;
                    const bool cMutBorrow =
                        c.kind == MirEventKind::BorrowMut;
                    const bool aBorrow = aMutBorrow ||
                        a.kind == MirEventKind::Borrow;
                    const bool cBorrow = cMutBorrow ||
                        c.kind == MirEventKind::Borrow;
                    const bool aDestroy = a.kind == MirEventKind::Move ||
                        a.kind == MirEventKind::Mutate ||
                        a.kind == MirEventKind::Drop;
                    const bool cDestroy = c.kind == MirEventKind::Move ||
                        c.kind == MirEventKind::Mutate ||
                        c.kind == MirEventKind::Drop;
                    if ((aMutBorrow && cBorrow) || (cMutBorrow && aBorrow) ||
                        (aBorrow && cDestroy) || (cBorrow && aDestroy)) {
                        // A reborrow of a borrow in the same call is
                        // still two live views of one owner.
                        report("conflicting-borrows", b, c,
                               display(rootOf(c.key) == c.key
                                           ? c.name
                                           : provenance.count(c.key)
                                                 ? provenance[c.key].rootName
                                                 : c.name) +
                                   " is borrowed and changed or borrowed "
                                   "again in the same call; split the call "
                                   "so one borrow finishes first");
                    }
                }
            }

            for (const MirOperandEvent& event : events) {
                if (event.provenanceOnly || event.key.empty()) {
                    continue;
                }
                // Redefining the owner destroys it for live
                // borrows; redefining a borrow carrier itself is
                // a rebind (the Borrow event beside it carries
                // any conflict with other live borrows).
                const bool destroys = event.kind == MirEventKind::Mutate ||
                    event.kind == MirEventKind::Move ||
                    event.kind == MirEventKind::Drop ||
                    (event.kind == MirEventKind::Define && event.redefine &&
                     !provenance.count(event.key));
                // A borrow landing in a temp slot (projection
                // step `ref mut local.db` on the way to
                // `local.db.port`) is not yet a borrow anyone
                // holds: the binding/call that adopts the temp
                // carries the conflict check at its full path.
                const bool createsBorrow =
                    (event.kind == MirEventKind::Borrow ||
                     event.kind == MirEventKind::BorrowMut) &&
                    !(event.createsKey.empty() &&
                      !event.createsName.empty());
                if (!destroys && !createsBorrow) {
                    continue;
                }
                for (const std::string& borrowKey : liveBorrows) {
                    if (borrowKey == event.key ||
                        borrowKey == event.createsKey) {
                        continue;
                    }
                    const Provenance& prov = provenance[borrowKey];
                    if (prov.rootKey != rootOf(event.key) ||
                        !pathsOverlap(prov.path, effectivePath(event))) {
                        continue;
                    }
                    // Mutation/borrow through a reborrow nested
                    // under the live borrow is exempt; the reverse
                    // (touching the parent while the child is live)
                    // is a conflict.
                    if (isAncestor(borrowKey, event.key)) {
                        continue;
                    }
                    if (destroys) {
                        const char* verb =
                            event.kind == MirEventKind::Move ? "moved"
                            : event.kind == MirEventKind::Drop ? "dropped"
                                                               : "changed";
                        const std::string code =
                            event.kind == MirEventKind::Move
                                ? "move-while-borrowed"
                            : event.kind == MirEventKind::Drop
                                ? "drop-while-borrowed"
                                : "mutate-while-borrowed";
                        report(code, b, event,
                               display(prov.rootName) + " is " + verb +
                                   " while " + display(prov.name) +
                                   " still borrows it; finish using " +
                                   display(prov.name) +
                                   " first, or copy the value it needs "
                                   "into its own variable");
                    } else if (event.kind == MirEventKind::BorrowMut ||
                               prov.mut) {
                        report("conflicting-borrows", b, event,
                               display(prov.rootName) +
                                   " is borrowed again while " +
                                   display(prov.name) +
                                   " still borrows it; finish using " +
                                   display(prov.name) +
                                   " before borrowing " +
                                   display(prov.rootName) + " again");
                    }
                }
            }
        }
    }
    return result;
}

} // namespace claw::frontend::mir_analysis
