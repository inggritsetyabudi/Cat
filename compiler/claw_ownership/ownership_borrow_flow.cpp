#include "claw_ownership/ownership_internal.h"

#include <algorithm>
#include <limits>

// Structured may-live proof for last-use borrow release: see
// ownership_liveness.cpp for the walker that records the
// event stream and the release guards around this proof.

namespace claw::frontend {

namespace {

// Structured may-live proof over one carrier's event stream.
// `live` means some path reaching the current point still
// holds the old borrow without passing a kill; `stopLive` /
// `skipLive` are paths that left through stop/skip with the
// old borrow live and have not yet crossed the repeat they
// target. A segment transform only depends on the incoming
// `live` bit, and a dead fallthrough ends the segment: every
// later item is either unreachable or reads the new borrow.
struct BorrowFlowProof {
    struct Entry {
        size_t sequence = 0;
        CarrierEventKind kind = CarrierEventKind::Use;
        bool isExit = false;
        CarrierExitKind exitKind = CarrierExitKind::Return;
        std::string bindingKey;
        std::vector<const void*> context;
    };
    struct Segment {
        bool mayUse = false;
        bool outgoingLive = false;
        bool stopLive = false;
        bool skipLive = false;
    };

    std::vector<Entry> entries;
    const std::unordered_map<const void*, CarrierContextInfo>& contexts;
    const std::unordered_map<const void*, CarrierAltGroup>& altGroups;
    std::string bindingKey;

    BorrowFlowProof(const std::vector<CarrierLivenessEvent>& events,
                    const std::vector<CarrierExitEvent>& exits,
                    const std::unordered_map<const void*, CarrierContextInfo>& contextMap,
                    const std::unordered_map<const void*, CarrierAltGroup>& groupMap,
                    std::string key)
        : contexts(contextMap), altGroups(groupMap),
          bindingKey(std::move(key)) {
        entries.reserve(events.size() + exits.size());
        for (const auto& event : events) {
            entries.push_back(Entry{event.sequence, event.kind, false,
                                    CarrierExitKind::Return,
                                    event.bindingKey, event.context});
        }
        for (const auto& exit : exits) {
            entries.push_back(Entry{exit.sequence, CarrierEventKind::Use,
                                    true, exit.kind, {}, exit.context});
        }
        std::sort(entries.begin(), entries.end(),
                  [](const Entry& left, const Entry& right) {
                      return left.sequence < right.sequence;
                  });
    }

    const CarrierContextInfo* contextInfo(const void* id) const {
        const auto it = contexts.find(id);
        return it == contexts.end() ? nullptr : &it->second;
    }

    // Evaluate the entries in [lo, hi) that sit directly in
    // `prefix` or in a structured child of it, with the old
    // borrow live on entry. The sequence range is one
    // contiguous textual region inside `prefix`, so every
    // entry in it belongs to the segment.
    Segment segment(const std::vector<const void*>& prefix, size_t lo,
                    size_t hi) {
        Segment result;
        result.outgoingLive = true;
        const auto first = std::lower_bound(
            entries.begin(), entries.end(), lo,
            [](const Entry& entry, size_t value) {
                return entry.sequence < value;
            });
        size_t index = static_cast<size_t>(first - entries.begin());
        while (index < entries.size() && entries[index].sequence < hi) {
            const Entry& entry = entries[index];
            if (entry.context.size() == prefix.size()) {
                // A leaf use/kill/exit with the borrow live.
                if (entry.isExit) {
                    if (entry.exitKind == CarrierExitKind::Stop) {
                        result.stopLive = true;
                    } else if (entry.exitKind == CarrierExitKind::Skip) {
                        result.skipLive = true;
                    }
                    result.outgoingLive = false;
                    return result;
                }
                if (entry.kind == CarrierEventKind::Use) {
                    result.mayUse = true;
                    return result;
                }
                if (entry.bindingKey == bindingKey) {
                    result.outgoingLive = false;
                    return result;
                }
                // A shadowed same-name kill: the outer carrier
                // is still live, keep evaluating.
                ++index;
                continue;
            }
            if (entry.context.size() < prefix.size()) {
                // Outside the segment's context: the walker
                // never produces this inside a contiguous
                // region, so fail closed.
                result.mayUse = true;
                return result;
            }
            const void* child = entry.context[prefix.size()];
            const CarrierContextInfo* info = contextInfo(child);
            if (!info) {
                result.mayUse = true;
                return result;
            }
            size_t itemEnd = info->endSequence;
            Segment item;
            bool itemLive = true;
            switch (info->kind) {
            case CarrierContextKind::AltBranch: {
                const auto groupIt = altGroups.find(info->group);
                if (groupIt == altGroups.end()) {
                    result.mayUse = true;
                    return result;
                }
                const CarrierAltGroup& group = groupIt->second;
                itemEnd = group.endSequence;
                itemLive = false;
                for (size_t branch = 0; branch < group.branches.size();
                     ++branch) {
                    if (group.literal.has_value() &&
                        branch != (*group.literal ? 0u : 1u)) {
                        continue;
                    }
                    const void* branchId = group.branches[branch];
                    if (!branchId) {
                        // A missing else keeps the borrow live.
                        itemLive = true;
                        continue;
                    }
                    const CarrierContextInfo* branchInfo =
                        contextInfo(branchId);
                    if (!branchInfo) {
                        result.mayUse = true;
                        return result;
                    }
                    std::vector<const void*> branchPrefix = prefix;
                    branchPrefix.push_back(branchId);
                    const Segment branchResult = segment(
                        branchPrefix, branchInfo->startSequence,
                        branchInfo->endSequence);
                    item.mayUse = item.mayUse || branchResult.mayUse;
                    itemLive = itemLive || branchResult.outgoingLive;
                    item.stopLive = item.stopLive || branchResult.stopLive;
                    item.skipLive = item.skipLive || branchResult.skipLive;
                    if (item.mayUse) {
                        result.mayUse = true;
                        return result;
                    }
                }
                break;
            }
            case CarrierContextKind::Repeat: {
                if (info->neverEnters) {
                    itemLive = true;
                    break;
                }
                std::vector<const void*> bodyPrefix = prefix;
                bodyPrefix.push_back(child);
                const Segment body = segment(bodyPrefix, info->startSequence,
                                             info->endSequence);
                item.mayUse = body.mayUse;
                itemLive = body.stopLive || info->maySkip;
                if (info->fallthroughExits) {
                    itemLive = itemLive || body.outgoingLive || body.skipLive;
                }
                // Stop/skip are consumed by this repeat.
                break;
            }
            case CarrierContextKind::TryFail: {
                std::vector<const void*> failPrefix = prefix;
                failPrefix.push_back(child);
                const Segment fail = segment(failPrefix, info->startSequence,
                                             info->endSequence);
                item.mayUse = fail.mayUse;
                item.stopLive = fail.stopLive;
                item.skipLive = fail.skipLive;
                // The success path skips the fail block and
                // keeps the borrow live; the fail path
                // diverges, so its outgoing state is dropped.
                itemLive = true;
                break;
            }
            case CarrierContextKind::Optional: {
                if (info->neverEnters) {
                    itemLive = true;
                    break;
                }
                std::vector<const void*> rightPrefix = prefix;
                rightPrefix.push_back(child);
                const Segment right = segment(
                    rightPrefix, info->startSequence, info->endSequence);
                item.mayUse = right.mayUse;
                item.stopLive = right.stopLive;
                item.skipLive = right.skipLive;
                // Skipping the right operand keeps the borrow
                // live unless a literal left operand forced it.
                itemLive = info->maySkip || right.outgoingLive;
                break;
            }
            case CarrierContextKind::Closure:
                // The closure guard blocks release for every
                // mentioned carrier before the proof runs; an
                // entry here means that guard was bypassed, so
                // fail closed.
                result.mayUse = true;
                return result;
            }
            result.stopLive = result.stopLive || item.stopLive;
            result.skipLive = result.skipLive || item.skipLive;
            if (item.mayUse) {
                result.mayUse = true;
                return result;
            }
            const size_t itemIndex = index;
            while (index < entries.size() &&
                   entries[index].sequence < itemEnd) {
                ++index;
            }
            if (index == itemIndex) {
                ++index;
            }
            if (!itemLive) {
                result.outgoingLive = false;
                return result;
            }
        }
        return result;
    }

    // No path from just after `stmtSequence`, inside
    // `stmtContext`, reads the carrier before a kill.
    bool noUseBeforeKill(size_t stmtSequence,
                         const std::vector<const void*>& stmtContext) {
        bool live = true;
        bool stopLive = false;
        bool skipLive = false;
        size_t pos = stmtSequence + 1;
        std::vector<const void*> context = stmtContext;
        while (true) {
            if (context.empty()) {
                if (!live && !stopLive && !skipLive) {
                    return true;
                }
                // Pending exits at the top have no repeat to
                // cross (sema rejects stop/skip there); treat
                // them as live paths into the rest.
                const Segment rest = segment(
                    context, pos, std::numeric_limits<size_t>::max());
                return !rest.mayUse;
            }
            const void* child = context.back();
            const CarrierContextInfo* info = contextInfo(child);
            if (!info) {
                return false;
            }
            if (live) {
                const Segment rest = segment(context, pos, info->endSequence);
                if (rest.mayUse) {
                    return false;
                }
                live = rest.outgoingLive;
                stopLive = stopLive || rest.stopLive;
                skipLive = skipLive || rest.skipLive;
            }
            // Cross the innermost context outward. Only the
            // path through this context matters: sibling
            // branches never run on it.
            pos = info->endSequence;
            context.pop_back();
            switch (info->kind) {
            case CarrierContextKind::AltBranch: {
                const auto groupIt = altGroups.find(info->group);
                if (groupIt == altGroups.end()) {
                    return false;
                }
                // A statement inside the branch a literal
                // condition proves dead never runs, so the
                // borrow may release there even though a use
                // after the group (the write-through store
                // the value feeds) keeps it live on every
                // path that does run: `cell = if false {
                // pool.reset(); None } else { ... }` stays
                // legal exactly as definite assignment trusts
                // the same literal.
                if (groupIt->second.literal.has_value()) {
                    const size_t liveBranch =
                        *groupIt->second.literal ? 0u : 1u;
                    if (liveBranch < groupIt->second.branches.size() &&
                        groupIt->second.branches[liveBranch] != child) {
                        return true;
                    }
                }
                pos = groupIt->second.endSequence;
                break;
            }
            case CarrierContextKind::TryFail:
                // The fail path diverges; only pending exits
                // that target an outer repeat continue.
                live = false;
                break;
            case CarrierContextKind::Optional:
                // A statement in a short-circuit operand a
                // literal left side proves never evaluates is
                // on a dead path: releasing there cannot hide
                // a live borrow, exactly as in a dead branch.
                if (info->neverEnters) {
                    return true;
                }
                break;
            case CarrierContextKind::Closure:
                return false;
            case CarrierContextKind::Repeat: {
                if (info->neverEnters) {
                    // The statement sits in a body that never
                    // runs (`loop false { pool.reset() }` in a
                    // value branch): a dead path, so the
                    // borrow may release there.
                    return true;
                }
                bool exitLive = stopLive;
                if (info->fallthroughExits) {
                    exitLive = exitLive || live || skipLive;
                }
                // Later iterations re-enter with the fallthrough
                // or skip state; evaluating the body once with
                // the borrow live covers them, because the
                // may-live bit cannot grow past live.
                if (live || skipLive) {
                    std::vector<const void*> bodyPrefix = context;
                    bodyPrefix.push_back(child);
                    const Segment body = segment(
                        bodyPrefix, info->startSequence, info->endSequence);
                    if (body.mayUse) {
                        return false;
                    }
                    exitLive = exitLive || body.stopLive;
                    if (info->fallthroughExits) {
                        exitLive = exitLive || body.outgoingLive ||
                                   body.skipLive;
                    }
                }
                live = exitLive;
                stopLive = false;
                skipLive = false;
                break;
            }
            }
        }
    }
};

} // namespace

namespace ownership_detail {

bool carrierNoUseBeforeKill(
    const std::vector<CarrierLivenessEvent>& events,
    const std::vector<CarrierExitEvent>& exits,
    const std::unordered_map<const void*, CarrierContextInfo>& contexts,
    const std::unordered_map<const void*, CarrierAltGroup>& altGroups,
    const std::string& bindingKey, size_t stmtSequence,
    const std::vector<const void*>& stmtContext) {
    BorrowFlowProof proof(events, exits, contexts, altGroups, bindingKey);
    return proof.noUseBeforeKill(stmtSequence, stmtContext);
}

} // namespace ownership_detail

} // namespace claw::frontend
