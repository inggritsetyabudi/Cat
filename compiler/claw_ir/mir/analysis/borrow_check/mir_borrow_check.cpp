#include "claw_ir/mir/analysis/borrow_check/mir_borrow_check.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>

namespace claw::frontend::mir_analysis {

namespace {

// One root owner a borrow may point into, at a field/index path
// from that root (empty path = the whole root). A borrow can
// have several roots: a borrow-capture closure holds every
// capture, and a branch-merged carrier may borrow either
// branch's owner. Conflict checking is a may-analysis over the
// root set, mirroring the AST token set for the same shapes.
struct Root {
    std::string key;
    std::string name;
    std::string path;
    // The place itself owns the storage a view may point
    // into (a closure environment slot): dropping, moving,
    // mutating, or redefining that place destroys the view
    // even when the place is itself a borrow carrier, whose
    // drop ordinarily destroys no root storage.
    bool placeRoot = false;
};

// Whether a value may hold an owned closure environment a
// returned view could point into. ProvenNoEnv is a closure
// literal with borrow/static/plain/carrier captures only;
// EnvOwned is a move capture of owned storage (or a builtin
// element move-out); anything else (parameter, field,
// container element, call result) is Unknown and a closure
// call through it roots at the receiver place.
enum class EnvKind {
    Unknown,
    ProvenNoEnv,
    EnvOwned,
};

EnvKind combineEnvKind(EnvKind left, EnvKind right) {
    if (left == EnvKind::EnvOwned || right == EnvKind::EnvOwned) {
        return EnvKind::EnvOwned;
    }
    if (left == EnvKind::ProvenNoEnv &&
        right == EnvKind::ProvenNoEnv) {
        return EnvKind::ProvenNoEnv;
    }
    return EnvKind::Unknown;
}

struct ParentLink {
    std::string key;
    // Path segment from the parent borrow to this borrow.
    std::string path;
};

struct Provenance {
    std::vector<Root> roots;
    std::vector<ParentLink> parents;
    bool mut = false;
    std::string name;
    // Some source could not be followed (a call returning a
    // borrow without a source stamp): counted untracked, while
    // the roots that are known still conflict-check. A borrow
    // of an anonymous temporary is not unresolved: it roots at
    // the temporary slot itself (see anonRootKey), so scan
    // items over a literal/temporary iterable and pick/try
    // payloads over a temporary scrutinee are tracked, while
    // storing such a borrow past its construct stays a
    // definite temporary-borrow-escape.
    bool unresolved = false;
};

struct Source {
    std::string key;
    std::string name;
    MirPlaceKind kind = MirPlaceKind::Unknown;
    std::string path;
    bool placeRoot = false;
    // Anonymous owned-environment source not yet transferred
    // to an adopting Fn carrier place.
    bool envOwned = false;
};

struct Creation {
    std::vector<Source> sources;
    bool mut = false;
    std::string name;
    EnvKind envKind = EnvKind::Unknown;
};

// Flow-sensitive provenance of one borrow binding (or temp
// slot) at one program point: the may-set of roots the value
// currently held may borrow, the borrow bindings it was
// derived from (transitively, for the reborrow exemption),
// and whether the held borrow is exclusive. A payload-less
// rebind (`c = None`, `r = Fail(...)`, `s = "static"`) is a
// known value borrowing no owner, represented by the static
// root; an unknown rebind keeps the previous roots and marks
// the state unresolved, so precision never drops a root a
// path may still hold. Joins union, loops iterate to a
// fixpoint over the CFG (see the dataflow below).
struct ProvState {
    std::vector<Root> roots;
    std::vector<std::string> parents;
    bool mut = false;
    bool unresolved = false;
    bool present = false;
    std::string name;
    EnvKind envKind = EnvKind::Unknown;
};

// One slot per tracked key (the key universe is fixed
// per function; see provKeyIndex in the analysis), with
// shared immutable values. The dataflow copies whole
// states per block transfer, edge, and instruction, and
// a hash map of deep ProvState copies made nested
// must-enter scans cubic; a slot vector copy is a memcpy
// plus refcount bumps. A join that actually grows an
// entry replaces it with a fresh merged value.
using ProvStateMap =
    std::vector<std::shared_ptr<const ProvState>>;

std::string tempStateKey(const std::string& temp) {
    return "$temp:" + temp;
}

void addParent(ProvState& state, const std::string& key) {
    for (const std::string& existing : state.parents) {
        if (existing == key) {
            return;
        }
    }
    state.parents.push_back(key);
}

// Union `source` into `target` (join of two paths, or several
// provenance sources for one aggregate/temp). Returns whether
// anything grew, for the dataflow fixpoint.
bool unionProvState(ProvState& target, const ProvState& source) {
    if (!source.present) {
        return false;
    }
    bool changed = !target.present;
    const bool wasPresent = target.present;
    target.present = true;
    for (const Root& root : source.roots) {
        const size_t before = target.roots.size();
        bool exists = false;
        for (const Root& existing : target.roots) {
            exists = exists ||
                (existing.key == root.key && existing.path == root.path);
        }
        if (!exists) {
            target.roots.push_back(root);
        }
        changed = changed || target.roots.size() != before;
    }
    for (const std::string& parent : source.parents) {
        const size_t before = target.parents.size();
        addParent(target, parent);
        changed = changed || target.parents.size() != before;
    }
    const EnvKind combinedEnv =
        wasPresent
            ? combineEnvKind(target.envKind, source.envKind)
            : source.envKind;
    changed = changed || (source.mut && !target.mut) ||
        (source.unresolved && !target.unresolved) ||
        combinedEnv != target.envKind;
    target.mut = target.mut || source.mut;
    target.unresolved = target.unresolved || source.unresolved;
    target.envKind = combinedEnv;
    if (target.name.empty()) {
        target.name = source.name;
    }
    return changed;
}

bool provStateEqual(const ProvState& a, const ProvState& b) {
    if (a.present != b.present || a.mut != b.mut ||
        a.unresolved != b.unresolved || a.envKind != b.envKind ||
        a.roots.size() != b.roots.size() ||
        a.parents.size() != b.parents.size()) {
        return false;
    }
    for (const Root& root : a.roots) {
        bool found = false;
        for (const Root& other : b.roots) {
            found = found ||
                (other.key == root.key && other.path == root.path);
        }
        if (!found) {
            return false;
        }
    }
    for (const std::string& parent : a.parents) {
        bool found = false;
        for (const std::string& other : b.parents) {
            found = found || other == parent;
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

bool provStateMapEqual(const ProvStateMap& a, const ProvStateMap& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i] == b[i]) {
            continue;
        }
        if (!a[i] || !b[i] || !provStateEqual(*a[i], *b[i])) {
            return false;
        }
    }
    return true;
}

// Join `source` into map[slot], replacing the shared
// value only when the union actually grows it.
void unionIntoProvMap(ProvStateMap& map, size_t slot,
                      const std::shared_ptr<const ProvState>& source) {
    if (!source || !source->present) {
        return;
    }
    if (!map[slot]) {
        map[slot] = source;
        return;
    }
    if (map[slot] == source ||
        provStateEqual(*map[slot], *source)) {
        return;
    }
    ProvState merged = *map[slot];
    unionProvState(merged, *source);
    map[slot] =
        std::make_shared<const ProvState>(std::move(merged));
}

void unionIntoProvMap(ProvStateMap& map, size_t slot,
                      const ProvState& source) {
    if (!source.present) {
        return;
    }
    if (!map[slot]) {
        map[slot] = std::make_shared<const ProvState>(source);
        return;
    }
    if (provStateEqual(*map[slot], source)) {
        return;
    }
    ProvState merged = *map[slot];
    unionProvState(merged, source);
    map[slot] =
        std::make_shared<const ProvState>(std::move(merged));
}

// One place a borrow value is stored where it can outlive the
// statement that created it: a fresh binding, a rebind/store
// into a binding or aggregate declared earlier, or a return.
// A source with an empty key is an anonymous temporary (a
// method receiver or projection with no named root): storing
// its borrow in any of these places is an escape, because the
// temporary owner is destroyed at the end of the statement.
// A fresh binding copying a scoped carrier (pick/try payload
// over a temporary scrutinee) stays inside the construct that
// keeps the temporary alive, so only a rebind/store/return of
// a carrier whose own provenance is unresolved escapes.
enum class EscapeKind {
    Binding,
    RedefineOrStore,
    Return,
};

struct EscapeCheck {
    std::string key;
    std::string name;
    IrSpan span;
    size_t block = 0;
    std::vector<Source> sources;
    EscapeKind kind = EscapeKind::Binding;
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

bool isIdentifier(const std::string& name) {
    if (name.empty() ||
        !(name.front() == '_' ||
          (name.front() >= 'a' && name.front() <= 'z') ||
          (name.front() >= 'A' && name.front() <= 'Z'))) {
        return false;
    }
    for (const char c : name) {
        if (!(c == '_' || (c >= 'a' && c <= 'z') ||
              (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
            return false;
        }
    }
    return name != "true" && name != "false" && name != "unit";
}

// Scan over Array[T, N] with N > 0, or over a provably
// non-empty range/vec/string literal (stamped at lowering), always enters
// the body at least once (the AST must-enter rule); the CFG
// header exit edge is only taken after an iteration has run.
bool scanMustEnter(const MirScanInst& scan) {
    if (scan.mustEnter) {
        return true;
    }
    const std::string& type = scan.iterable.type;
    if (type.find("Array[") == std::string::npos ||
        type.empty() || type.back() != ']') {
        return false;
    }
    const size_t comma = type.rfind(", ");
    if (comma == std::string::npos) {
        return false;
    }
    const std::string length =
        type.substr(comma + 2, type.size() - comma - 3);
    return !length.empty() &&
        length.find_first_not_of("0123456789") == std::string::npos &&
        length != "0";
}

bool isStaticLiteral(const std::string& text) {
    return !text.empty() && text.front() == '"';
}

const char* staticRootKey = "$static";

// Anonymous temporary owner identity: a borrow whose source is
// a temp slot (`%tN`) with no named root -- a scan item over
// `make()`/a vec literal, a pick payload over
// `make().view().get(..)`, a projection `make().values` --
// roots at that slot. The slot is unique within the function,
// so conflicts against other borrows of the same temporary
// (and a drop/move/mutation of the slot while the borrow is
// live) check exactly like a named root, and the binding is
// tracked instead of counted untracked. It is not a named
// owner a program can keep alive: the escape check still
// rejects storing the borrow past the statement/construct
// that owns the temporary.
bool isTempSlot(const std::string& name) {
    return name.size() > 1 && name.front() == '%';
}

std::string anonRootKey(const std::string& temp) {
    return "$anon:" + temp;
}

bool isAnonRootKey(const std::string& key) {
    return key.rfind("$anon:", 0) == 0;
}

void addSource(Creation& creation, Source source) {
    for (const Source& existing : creation.sources) {
        if (existing.key == source.key && existing.path == source.path &&
            existing.placeRoot == source.placeRoot &&
            existing.envOwned == source.envOwned) {
            return;
        }
    }
    creation.sources.push_back(std::move(source));
}

void addRoot(Provenance& prov, Root root) {
    for (const Root& existing : prov.roots) {
        if (existing.key == root.key && existing.path == root.path &&
            existing.placeRoot == root.placeRoot) {
            return;
        }
    }
    prov.roots.push_back(std::move(root));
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

    // Events per block/instruction, computed once. Parameters
    // and statics carry no binding key in MIR (their identity is
    // the name), so a plain identifier operand without a key
    // gets a synthesized identity; locals always carry a real
    // key and temporaries (%tN) never match.
    std::vector<std::vector<EventList>> blockEvents(fn.blocks.size());
    for (size_t b = 0; b < fn.blocks.size(); ++b) {
        for (const MirInst& inst : fn.blocks[b].insts) {
            EventList events = mirInstEvents(inst, signatures);
            for (MirOperandEvent& event : events) {
                if (event.key.empty() && isIdentifier(event.name)) {
                    event.key = "$name:" + event.name;
                }
            }
            blockEvents[b].push_back(std::move(events));
        }
    }

    // Ordinary fn parameters carry no backend binding key (their
    // identity is the name; see MirParam), so their events arrive
    // keyless (synthesized "$name:<name>" above) and a borrow
    // rooted at a parameter (scan item over a ref/Span parameter,
    // reborrow of a ref parameter) was untracked. Map those
    // events to the "$place.<name>" identity lowering stamps as
    // the scan root for a keyless root place, so the scan item's
    // root and a mutation through the parameter itself are one
    // identity. A local shadowing the parameter carries its own
    // binding key, so its events never collide with the
    // parameter place.
    std::unordered_set<std::string> placeNames;
    for (const MirParam& param : fn.params) {
        if (param.bindingKey.empty() && !param.name.empty()) {
            placeNames.insert(param.name);
        }
    }
    // A scan root lowering stamped "$place.<name>" (keyless root
    // place behind an inline view) names the same identity.
    for (const auto& events : blockEvents) {
        for (const EventList& instEvents : events) {
            for (const MirOperandEvent& event : instEvents) {
                if (event.key.rfind("$place.", 0) == 0 &&
                    !event.name.empty()) {
                    placeNames.insert(event.name);
                }
            }
        }
    }
    if (!placeNames.empty()) {
        for (auto& events : blockEvents) {
            for (EventList& instEvents : events) {
                for (MirOperandEvent& event : instEvents) {
                    if ((event.key.empty() ||
                         event.key == "$name:" + event.name) &&
                        placeNames.count(event.name)) {
                        event.key = "$place." + event.name;
                    }
                }
            }
        }
    }

    // --- Provenance collection -------------------------------------
    // Borrow creations keyed by created binding key, and by temp
    // slot name for borrows that land in a result slot first.
    // Several creations into one temp slot union their sources:
    // a branch result slot may hold either branch's borrow.
    std::unordered_map<std::string, Creation> byKey;
    std::unordered_map<std::string, Creation> byTemp;
    std::unordered_map<std::string, std::string> bindingNames;
    std::unordered_set<std::string> borrowBindingKeys;
    std::unordered_set<std::string> definedInFunction;
    std::vector<EscapeCheck> escapeChecks;

    const auto mergeTemp = [&](const std::string& temp,
                               const Creation& creation) {
        Creation& slot = byTemp[temp];
        const bool wasPresent = !slot.sources.empty() ||
            slot.envKind != EnvKind::Unknown;
        for (const Source& source : creation.sources) {
            addSource(slot, source);
        }
        slot.mut = slot.mut || creation.mut;
        slot.envKind = wasPresent
            ? combineEnvKind(slot.envKind, creation.envKind)
            : creation.envKind;
    };

    const auto noteCreation = [&](const MirOperandEvent& event,
                                  size_t blockIndex,
                                  bool redefineInInst) {
        Creation creation;
        creation.mut = event.kind == MirEventKind::BorrowMut;
        creation.name = event.createsName;
        if (event.envOwned) {
            // Owned environment created in the result temp:
            // the source is that temp slot until an Fn carrier
            // adoption transfers it to a named place.
            creation.envKind = EnvKind::EnvOwned;
            addSource(creation,
                      Source{{}, event.valueText, event.placeKind,
                             {}, true, true});
        } else if (event.rootPlace) {
            // Receiver-place root of a closure call, suppressed
            // when the receiver creation proves no owned
            // environment (borrow/static/plain/carrier-only
            // literal): rebinding that slot cannot destroy a
            // view of its captures or of static text.
            const Creation* receiverCreation = nullptr;
            if (!event.key.empty()) {
                const auto found = byKey.find(event.key);
                if (found != byKey.end() && event.path.empty()) {
                    receiverCreation = &found->second;
                }
            } else {
                const auto found = byTemp.find(event.valueText);
                if (found != byTemp.end()) {
                    receiverCreation = &found->second;
                }
            }
            if (receiverCreation &&
                receiverCreation->envKind ==
                    EnvKind::ProvenNoEnv) {
                creation.envKind = EnvKind::ProvenNoEnv;
                addSource(creation,
                          Source{staticRootKey, "static text",
                                 MirPlaceKind::Ref, {}});
            } else {
                creation.envKind = receiverCreation
                    ? receiverCreation->envKind
                    : EnvKind::Unknown;
                addSource(creation,
                          Source{event.key, event.name,
                                 event.placeKind, event.path,
                                 true, false});
            }
        }
        if (creation.sources.empty()) {
        // Binding init from a borrow temp (`val m = ref mut
        // holder.other`, `val f = |...| ...`): the init event
        // names only the temp, so chain through the temp slot's
        // creation instead of recording an anonymous source.
        const auto temp = byTemp.find(event.valueText);
        if (event.key.empty() || event.key.rfind("$name:", 0) == 0) {
            if (temp != byTemp.end() && event.valueText != event.createsName) {
                creation.sources = temp->second.sources;
                creation.mut = creation.mut || temp->second.mut;
                creation.envKind = temp->second.envKind;
                for (Source& source : creation.sources) {
                    source.path = joinPath(source.path, event.path);
                }
            }
        }
        }
        if (creation.sources.empty()) {
            if (event.fnCarrier && event.provenanceOnly &&
                event.key.empty() && !isIdentifier(event.name) &&
                byTemp.find(event.valueText) == byTemp.end()) {
                // Implicit fn provenance store of a fresh
                // owned temporary with no recorded creation
                // (a plain aggregate literal stored by
                // `alloc`/`push`, an empty container): the
                // value owns its storage and borrows no
                // outside owner, so it records static
                // provenance instead of an anonymous
                // temporary-borrow escape. A temporary that
                // does carry provenance has a creation above
                // and chains through it; a borrow-carrier
                // event (not fnCarrier) keeps the escape.
                creation.envKind = EnvKind::ProvenNoEnv;
                addSource(creation,
                          Source{staticRootKey, "static text",
                                 MirPlaceKind::Ref, {}});
            } else if (isStaticLiteral(event.valueText)) {
                creation.envKind = EnvKind::ProvenNoEnv;
                addSource(creation,
                          Source{staticRootKey, "static text",
                                 MirPlaceKind::Ref, {}});
            } else {
                addSource(creation,
                          Source{event.key, event.name, event.placeKind,
                                 event.path});
            }
        }
        if (event.provenNoEnv &&
            creation.envKind == EnvKind::Unknown) {
            creation.envKind = EnvKind::ProvenNoEnv;
        }
        if (event.fnCarrier && event.provenanceOnly) {
            // Storing a closure into an Fn field/payload
            // transfers its environment root to that place.
            for (Source& source : creation.sources) {
                if (source.envOwned && source.key.empty()) {
                    source.key = event.createsKey;
                    source.name = event.createsName.empty()
                        ? event.name
                        : event.createsName;
                    if (!event.createsKey.empty()) {
                        source.path = event.path;
                        source.envOwned = false;
                    }
                    source.placeRoot = true;
                }
            }
        }
        if (!event.createsKey.empty()) {
            // Provenance-only creations into an existing binding
            // (view-shape fields stored one by one) union their
            // sources; a fresh borrow creation replaces.
            const auto existing = byKey.find(event.createsKey);
            if (event.provenanceOnly && existing != byKey.end()) {
                for (const Source& source : creation.sources) {
                    addSource(existing->second, source);
                }
                existing->second.mut =
                    existing->second.mut || creation.mut;
                existing->second.envKind = combineEnvKind(
                    existing->second.envKind, creation.envKind);
            } else {
                byKey[event.createsKey] = creation;
            }
            borrowBindingKeys.insert(event.createsKey);
            if (!event.scopedCarrier) {
                EscapeCheck check;
                check.key = event.createsKey;
                check.name = event.createsName;
                check.span = event.span;
                check.block = blockIndex;
                check.sources = creation.sources;
                // A provenance-only creation into a named
                // binding stores into an aggregate declared
                // earlier (view-shape field), like a rebind.
                check.kind = redefineInInst || event.provenanceOnly
                    ? EscapeKind::RedefineOrStore
                    : EscapeKind::Binding;
                escapeChecks.push_back(std::move(check));
            }
        } else if (!event.createsName.empty()) {
            mergeTemp(event.createsName, creation);
        }
    };

    const auto noteAdoption = [&](const MirOperandEvent& event,
                                  size_t blockIndex,
                                  Creation& creation) {
        // Adopting an owned closure environment into an Fn
        // carrier (or any owned aggregate holding one, whose
        // type spelling may not name the fn) transfers the
        // environment root to the adopting place; adopting it
        // into a borrow carrier leaves the anonymous source,
        // which the escape check below rejects.
        if (event.fnCarrier ||
            event.placeKind == MirPlaceKind::Owned) {
            for (Source& source : creation.sources) {
                if (source.envOwned && source.key.empty()) {
                    source.key = event.key;
                    source.name = event.name;
                    source.path = {};
                    source.envOwned = false;
                    source.placeRoot = true;
                }
            }
        }
        EscapeCheck check;
        check.key = event.key;
        check.name = event.name;
        check.span = event.span;
        check.block = blockIndex;
        check.sources = creation.sources;
        check.kind = event.redefine ? EscapeKind::RedefineOrStore
                                     : EscapeKind::Binding;
        escapeChecks.push_back(std::move(check));
    };

    // Creation for an Fn ownership transfer (`var owned = fs`,
    // `var g = f`, a branch result slot holding either): the
    // target inherits the source's provenance roots instead
    // of borrowing the source slot. A root at the source slot
    // itself (the environment place) and an anonymous
    // owned-environment root move to the target place (a
    // named binding, or the anonymous temp slot until a
    // binding adopts it), so rebinding/dropping/mutating the
    // target while a derived view is live still conflicts
    // while the source slot is dead. An anonymous
    // temporary-borrow root stays behind a parent link to
    // the source, so storing a scoped carrier past its
    // construct still escapes. A source with no creation in
    // this function (a parameter) has an unknown
    // environment: the target place itself is the
    // conservative root.
    const auto transferCreation = [&](const MirOperandEvent& init,
                                      const std::string& targetKey,
                                      const std::string& targetName,
                                      bool targetEnvOwned) {
        Creation creation;
        const auto sourceCreation = byKey.find(init.key);
        if (sourceCreation == byKey.end()) {
            addSource(creation,
                      Source{targetKey, targetName,
                             MirPlaceKind::Owned, {}, true,
                             targetEnvOwned});
            return creation;
        }
        creation.envKind = sourceCreation->second.envKind;
        creation.mut = sourceCreation->second.mut;
        bool needsParent = false;
        for (Source source : sourceCreation->second.sources) {
            if (source.key == init.key ||
                (!targetKey.empty() && source.key == targetKey) ||
                (source.envOwned && source.key.empty())) {
                source.key = targetKey;
                source.name = targetName;
                source.placeRoot = true;
                source.envOwned = targetEnvOwned;
                addSource(creation, source);
            } else if (source.key.empty() &&
                       !isIdentifier(source.name)) {
                needsParent = true;
            } else {
                addSource(creation, source);
            }
        }
        if (needsParent) {
            addSource(creation,
                      Source{init.key, init.name, init.placeKind,
                             init.path});
        }
        if (creation.sources.empty() &&
            creation.envKind != EnvKind::ProvenNoEnv) {
            addSource(creation,
                      Source{targetKey, targetName,
                             MirPlaceKind::Owned, {}, true,
                             targetEnvOwned});
        }
        return creation;
    };

    for (size_t blockIndex = 0; blockIndex < blockEvents.size();
         ++blockIndex) {
        const auto& events = blockEvents[blockIndex];
        for (const EventList& instEvents : events) {
            for (size_t ei = 0; ei < instEvents.size(); ++ei) {
                const MirOperandEvent& event = instEvents[ei];
                if (!event.key.empty() && bindingNames[event.key].empty()) {
                    bindingNames[event.key] = event.name;
                }
                if ((event.kind == MirEventKind::Borrow ||
                     event.kind == MirEventKind::BorrowMut) &&
                    (!event.createsKey.empty() ||
                     !event.createsName.empty())) {
                    bool redefineInInst = false;
                    for (const MirOperandEvent& other : instEvents) {
                        redefineInInst = redefineInInst ||
                            (other.kind == MirEventKind::Define &&
                             other.redefine &&
                             other.key == event.createsKey);
                    }
                    noteCreation(event, blockIndex, redefineInInst);
                }
                if (event.kind == MirEventKind::Define) {
                    // The init/store value event leads the
                    // instruction's event list.
                    const MirOperandEvent* init =
                        ei > 0 ? &instEvents.front() : nullptr;
                    const auto temp = byTemp.find(event.valueText);
                    if (event.key.empty()) {
                        // Result slot store/binding: alias the
                        // temp's provenance (branch merge), a
                        // carrier/ref value stored into the slot,
                        // or a static literal.
                        if (temp != byTemp.end() &&
                            event.valueText != event.name) {
                            mergeTemp(event.name, temp->second);
                        } else if (init && !init->key.empty() &&
                                   (init->placeKind == MirPlaceKind::Ref ||
                                    init->placeKind ==
                                        MirPlaceKind::RefMut ||
                                    init->placeKind ==
                                        MirPlaceKind::Carrier)) {
                            Creation creation;
                            creation.mut =
                                init->placeKind == MirPlaceKind::RefMut;
                            addSource(
                                creation,
                                Source{init->key, init->name,
                                       init->placeKind, init->path});
                            mergeTemp(event.name, creation);
                        } else if (init && !init->key.empty() &&
                                   event.fnCarrier &&
                                   init->kind ==
                                       MirEventKind::Move) {
                            // Fn ownership transfer into a
                            // branch result slot: the slot
                            // holds the environment root
                            // until a binding adopts it (see
                            // transferCreation above).
                            mergeTemp(event.name,
                                      transferCreation(
                                          *init, std::string{},
                                          event.name, true));
                        } else if (isStaticLiteral(event.valueText)) {
                            Creation creation;
                            addSource(
                                creation,
                                Source{staticRootKey, "static text",
                                       MirPlaceKind::Ref, {}});
                            mergeTemp(event.name, creation);
                        }
                        continue;
                    }
                    if (!event.redefine) {
                        definedInFunction.insert(event.key);
                    }
                    const bool borrowTyped =
                        event.placeKind == MirPlaceKind::Ref ||
                        event.placeKind == MirPlaceKind::RefMut ||
                        event.placeKind == MirPlaceKind::Carrier;
                    // Adopt the init temp's creation for carrier
                    // bindings (Span, Maybe[ref Str], the Arena
                    // Result carrier) and any binding whose init
                    // temp is a stamped borrow result; a carrier
                    // copy inherits its source binding. A plain
                    // store rebinds the same way: a rebind
                    // (`view = identity(ref other)`) adopts the
                    // new temp's creation over the carrier's first
                    // owner, mirroring a Borrow rebind event
                    // overwriting byKey. A branch-merged temp
                    // carries the union of both branches' sources
                    // (mergeTemp), so adoption needs no ambiguity
                    // guard: the may-set roots all conflict-check.
                    // A plain-copy destination copied the value
                    // out of any borrow behind the initializer:
                    // it adopts no provenance and is no carrier,
                    // even when the initializer temp carries a
                    // borrow creation.
                    if (!event.plainCopyOut &&
                        (borrowTyped || temp != byTemp.end() ||
                         borrowBindingKeys.count(event.key) ||
                         event.fnCarrier) &&
                        (!byKey.count(event.key) || event.redefine)) {
                        if (temp != byTemp.end() &&
                            event.valueText != event.name) {
                            Creation creation = temp->second;
                            creation.name = event.name;
                            creation.mut = creation.mut ||
                                event.placeKind == MirPlaceKind::RefMut;
                            noteAdoption(event, blockIndex, creation);
                            byKey[event.key] = std::move(creation);
                            borrowBindingKeys.insert(event.key);
                        } else if (isStaticLiteral(event.valueText) &&
                                   (borrowTyped ||
                                    borrowBindingKeys.count(event.key))) {
                            // A static rebind of a known carrier
                            // (`s = "static"`) borrows no owner,
                            // even when the store's place kind was
                            // not stamped carrier.
                            Creation creation;
                            creation.name = event.name;
                            addSource(
                                creation,
                                Source{staticRootKey, "static text",
                                       MirPlaceKind::Ref, {}});
                            noteAdoption(event, blockIndex, creation);
                            byKey[event.key] = std::move(creation);
                            borrowBindingKeys.insert(event.key);
                        } else if (
                            init && !init->key.empty() &&
                            init->key != event.key &&
                            (init->placeKind == MirPlaceKind::Ref ||
                             init->placeKind == MirPlaceKind::RefMut ||
                             init->placeKind == MirPlaceKind::Carrier ||
                             event.fnCarrier) &&
                            (borrowTyped ||
                             borrowBindingKeys.count(event.key) ||
                             event.fnCarrier)) {
                            Creation creation;
                            if (event.fnCarrier &&
                                init->kind == MirEventKind::Move) {
                                // Fn ownership transfer: see
                                // transferCreation above.
                                creation = transferCreation(
                                    *init, event.key, event.name,
                                    false);
                            } else {
                                // Borrow-carrier copy (`val s2 =
                                // s`, `val r = ref f`): the
                                // target borrows through the
                                // source binding, which stays
                                // alive beside it.
                                addSource(
                                    creation,
                                    Source{init->key, init->name,
                                           init->placeKind,
                                           init->path});
                                const auto sourceCreation =
                                    byKey.find(init->key);
                                if (sourceCreation != byKey.end()) {
                                    creation.envKind =
                                        sourceCreation->second.envKind;
                                }
                            }
                            creation.name = event.name;
                            creation.mut = creation.mut ||
                                event.placeKind == MirPlaceKind::RefMut;
                            noteAdoption(event, blockIndex, creation);
                            byKey[event.key] = std::move(creation);
                            borrowBindingKeys.insert(event.key);
                        } else if (borrowTyped) {
                            borrowBindingKeys.insert(event.key);
                        }
                    }
                }
                // A use of a ref/ref mut/carrier place is a borrow
                // binding; one never defined here is a borrow
                // parameter whose owner lives outside.
                if ((event.placeKind == MirPlaceKind::Ref ||
                     event.placeKind == MirPlaceKind::RefMut ||
                     event.placeKind == MirPlaceKind::Carrier) &&
                    !event.key.empty() &&
                    event.kind != MirEventKind::Define) {
                    borrowBindingKeys.insert(event.key);
                }
            }
        }
    }

    // Returning a borrow is an escape like storing it in a
    // binding declared earlier: a closure literal returning
    // `make().view()` reaches MIR in exactly this shape, and
    // the AST return check does not cover closure bodies.
    for (size_t blockIndex = 0; blockIndex < fn.blocks.size();
         ++blockIndex) {
        for (const MirInst& inst : fn.blocks[blockIndex].insts) {
            const auto* ret = std::get_if<MirReturnInst>(&inst);
            if (!ret || ret->value.isUnit || ret->plainCopyOut) {
                continue;
            }
            EscapeCheck check;
            check.name = ret->value.text;
            check.span = ret->span;
            check.block = blockIndex;
            check.kind = EscapeKind::Return;
            const auto temp = byTemp.find(ret->value.text);
            if (ret->value.bindingKey.empty() &&
                temp != byTemp.end()) {
                check.sources = temp->second.sources;
            } else if (!ret->value.bindingKey.empty() &&
                       borrowBindingKeys.count(
                           ret->value.bindingKey)) {
                check.key = ret->value.bindingKey;
                const auto creation = byKey.find(check.key);
                if (creation != byKey.end()) {
                    check.sources = creation->second.sources;
                }
            } else if (ret->value.bindingKey.empty() &&
                       ret->value.borrowRootKey.empty() &&
                       !isIdentifier(ret->value.text) &&
                       !isIdentifier(ret->value.borrowRootName) &&
                       (ret->value.useKind == MirUseKind::Borrow ||
                        ret->value.useKind ==
                            MirUseKind::BorrowMut)) {
                // A projection temp (`return ref xs[0]`,
                // `return ref self.values`) names its root in
                // borrowRootName: an identifier there is a
                // parameter/static root, a temp there is the
                // anonymous temporary owner.
                check.sources.push_back(Source{
                    {},
                    ret->value.borrowRootName.empty()
                        ? ret->value.text
                        : ret->value.borrowRootName,
                    ret->value.placeKind, {}});
            } else {
                continue;
            }
            if (!check.sources.empty()) {
                escapeChecks.push_back(std::move(check));
            }
        }
    }

    // Borrow bindings whose provenance cannot be followed to a
    // named root: a direct anonymous-temporary source, or a
    // parent carrier that is itself unresolved (a pick payload
    // over a temporary scrutinee, and copies of it). A keyless
    // source naming an identifier is a parameter or static
    // root (their identity is the name), never a temporary.
    const auto isAnonymousSource = [](const Source& source) {
        return source.key.empty() && !isIdentifier(source.name);
    };
    std::unordered_set<std::string> unresolvedKeys;
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto& [key, creation] : byKey) {
            if (unresolvedKeys.count(key)) {
                continue;
            }
            for (const Source& source : creation.sources) {
                if (isAnonymousSource(source) ||
                    (source.key != key &&
                     unresolvedKeys.count(source.key))) {
                    changed = unresolvedKeys.insert(key).second ||
                        changed;
                    break;
                }
            }
        }
    }

    // Temporary-borrow escapes are definite user errors, like
    // the borrow conflicts below: the temporary owner has no
    // named root to conflict with, so without this check the
    // borrow was only counted untracked and the program built
    // with a view of a destroyed temporary.
    {
        std::unordered_set<std::string> reportedEscapes;
        for (const EscapeCheck& check : escapeChecks) {
            bool escapes = false;
            for (const Source& source : check.sources) {
                // An owned environment returned to the caller
                // transfers with the closure value; a borrow
                // carrier adopting that environment (anonymous
                // source, not rewritten to an Fn place) escapes.
                const bool anonymousEscape =
                    isAnonymousSource(source) &&
                    !(source.envOwned &&
                      check.kind == EscapeKind::Return);
                escapes = escapes || anonymousEscape ||
                    (check.kind != EscapeKind::Binding &&
                     source.key != check.key &&
                     unresolvedKeys.count(source.key));
            }
            if (!escapes) {
                continue;
            }
            const std::string dedup = check.key + "|" +
                std::to_string(check.span.line) + ":" +
                std::to_string(check.span.column);
            if (!reportedEscapes.insert(dedup).second) {
                continue;
            }
            std::string name = check.name;
            if (!isIdentifier(name) && !check.key.empty()) {
                name = bindingNames[check.key];
            }
            MirFinding finding;
            finding.severity = MirFindingSeverity::Definite;
            finding.code = "temporary-borrow-escape";
            finding.moduleName = moduleName;
            finding.functionName = fn.name;
            finding.blockLabel = fn.blocks[check.block].label;
            finding.span = check.span;
            finding.bindingKey = check.key;
            if (check.kind == EscapeKind::Return) {
                finding.message =
                    (isIdentifier(name) ? display(name)
                                        : std::string("the returned view")) +
                    " borrows a temporary value that is destroyed "
                    "when the function returns; return an owned "
                    "value, or a view borrowed from a parameter";
            } else {
                finding.message = display(name) +
                    " borrows a temporary value that is destroyed "
                    "at the end of the statement; keep the owner "
                    "in its own variable first, then borrow from "
                    "that variable";
            }
            result.findings.push_back(std::move(finding));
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
            prov.name = creation->second.name.empty() ? prov.name
                                                      : creation->second.name;
            for (const Source& source : creation->second.sources) {
                if (source.key.empty()) {
                    if (isTempSlot(source.name)) {
                        addRoot(prov,
                                Root{anonRootKey(source.name),
                                     source.name, source.path,
                                     source.placeRoot});
                    } else {
                        prov.unresolved = true;
                    }
                    continue;
                }
                const bool sourceIsBorrow =
                    !source.placeRoot &&
                    (source.kind == MirPlaceKind::Ref ||
                     source.kind == MirPlaceKind::RefMut ||
                     source.kind == MirPlaceKind::Carrier ||
                     borrowBindingKeys.count(source.key));
                if (sourceIsBorrow && source.key != key &&
                    source.key != staticRootKey) {
                    prov.parents.push_back(
                        ParentLink{source.key, source.path});
                } else {
                    addRoot(prov,
                            Root{source.key, source.name, source.path,
                                 source.placeRoot});
                }
            }
        } else if (!definedInFunction.count(key)) {
            // Borrow parameter: owner is outside this function.
            addRoot(prov, Root{key, prov.name, {}});
            prov.mut = true; // refined below from use kinds if shared
            for (const auto& events : blockEvents) {
                for (const EventList& instEvents : events) {
                    for (const MirOperandEvent& event : instEvents) {
                        if (event.key == key &&
                            (event.placeKind == MirPlaceKind::Ref ||
                             event.placeKind == MirPlaceKind::Carrier)) {
                            prov.mut = false;
                        }
                    }
                }
            }
        } else {
            ++result.untrackedBorrowBindings;
            continue;
        }
        if (prov.roots.empty() && prov.parents.empty()) {
            ++result.untrackedBorrowBindings;
            continue;
        }
        if (prov.unresolved) {
            ++result.untrackedBorrowBindings;
        }
        provenance[key] = std::move(prov);
    }
    for (size_t round = 0; round < provenance.size() + 1; ++round) {
        bool changed = false;
        for (auto& [key, prov] : provenance) {
            for (const ParentLink& parent : prov.parents) {
                const auto found = provenance.find(parent.key);
                if (found == provenance.end()) {
                    if (!prov.unresolved) {
                        prov.unresolved = true;
                        ++result.untrackedBorrowBindings;
                    }
                    continue;
                }
                if (found->second.unresolved && !prov.unresolved) {
                    prov.unresolved = true;
                    ++result.untrackedBorrowBindings;
                }
                for (const Root& root : found->second.roots) {
                    const size_t before = prov.roots.size();
                    addRoot(prov, Root{root.key, root.name,
                                       joinPath(root.path, parent.path),
                                       root.placeRoot});
                    changed = changed || prov.roots.size() != before;
                }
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

    // Fixed key universe for the flow state slots: every
    // binding/temp key an event can read or define.
    std::unordered_map<std::string, size_t> provKeyIndex;
    const auto provKey = [&](const std::string& key) {
        if (!key.empty() && !provKeyIndex.count(key)) {
            provKeyIndex[key] = provKeyIndex.size();
        }
    };
    for (const std::string& key : borrowBindingKeys) {
        provKey(key);
    }
    for (const auto& events : blockEvents) {
        for (const EventList& list : events) {
            for (const MirOperandEvent& event : list) {
                provKey(event.key);
                provKey(event.createsKey);
                provKey(tempStateKey(event.name));
                provKey(tempStateKey(event.createsName));
                provKey(tempStateKey(event.valueText));
            }
        }
    }
    const size_t provKeyCount = provKeyIndex.size();
    const auto emptyProvMap = [&] {
        return ProvStateMap(provKeyCount);
    };
    const auto provSlot = [&](const std::string& key)
        -> std::optional<size_t> {
        const auto found = provKeyIndex.find(key);
        if (found == provKeyIndex.end()) {
            return std::nullopt;
        }
        return found->second;
    };
    const auto provAt = [&](const ProvStateMap& map,
                            const std::string& key)
        -> std::shared_ptr<const ProvState> {
        const auto slot = provSlot(key);
        if (!slot.has_value() || *slot >= map.size()) {
            return nullptr;
        }
        return map[*slot];
    };

    // Roots an event acts on: the borrow's roots at this
    // program point (flow state, when the dataflow below has
    // one for the key) joined with the event's own field
    // segment, the flow-insensitive provenance as fallback, or
    // the event place itself.
    const auto rootsOf = [&](const MirOperandEvent& event,
                             const ProvStateMap& state) {
        std::vector<Root> roots;
        if (event.key.empty() && isTempSlot(event.name)) {
            roots.push_back(Root{anonRootKey(event.name), event.name,
                                 event.path});
            return roots;
        }
        const auto flow = provAt(state, event.key);
        if (flow && flow->present) {
            for (const Root& root : flow->roots) {
                roots.push_back(Root{root.key, root.name,
                                     joinPath(root.path, event.path),
                                     root.placeRoot});
            }
            return roots;
        }
        const auto found = provenance.find(event.key);
        if (found == provenance.end()) {
            roots.push_back(Root{event.key, event.name, event.path});
            return roots;
        }
        for (const Root& root : found->second.roots) {
            roots.push_back(
                Root{root.key, root.name, joinPath(root.path, event.path),
                     root.placeRoot});
        }
        return roots;
    };
    const auto isAncestor = [&](const std::string& maybeAncestor,
                                const std::string& key) {
        std::vector<std::string> stack{key};
        std::unordered_set<std::string> seen;
        while (!stack.empty()) {
            const std::string current = stack.back();
            stack.pop_back();
            if (!seen.insert(current).second) {
                continue;
            }
            const auto found = provenance.find(current);
            if (found == provenance.end()) {
                continue;
            }
            for (const ParentLink& parent : found->second.parents) {
                if (parent.key == maybeAncestor) {
                    return true;
                }
                stack.push_back(parent.key);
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
            // Dropping a carrier (Span/closure view) ends its
            // borrow; it is not a use that keeps it live across
            // an owner mutation before the scheduled drop.
            if (event.kind == MirEventKind::Define ||
                event.kind == MirEventKind::Drop) {
                live.erase(event.key);
            } else {
                live.insert(event.key);
            }
        }
    };
    const size_t count = fn.blocks.size();
    // Must-enter scan headers (Array[T, N] with N > 0, or a
    // non-empty range/vec/string literal): the exit
    // edge is never taken on the first arrival, only after an
    // iteration has run. Liveness into the header therefore
    // splits by arrival: an entry predecessor sees only what
    // the body itself needs (liveInFirstArrival), while a
    // back edge from inside the body (iteration end or skip)
    // sees the ordinary header liveness, exit use included.
    // A carrier rebound on every body path -- both branches,
    // every pick branch, an inner loop/scan, a stop/skip/
    // return after the rebind -- is then dead at an owner
    // mutation before the scan, while a skip/stop path that
    // reaches the exit read without rebinding keeps it live
    // through the body's own liveness. The body region is
    // every block reachable from the body without crossing
    // this header or exit; edges from the region into the
    // header are exactly the back edges.
    struct MustEnterScan {
        size_t body = 0;
        size_t exit = 0;
        std::unordered_set<size_t> region;
    };
    std::unordered_map<size_t, MustEnterScan> mustEnterScans;
    for (size_t b = 0; b < count; ++b) {
        for (const MirInst& inst : fn.blocks[b].insts) {
            const auto* scan = std::get_if<MirScanInst>(&inst);
            if (!scan || !scanMustEnter(*scan)) {
                continue;
            }
            MustEnterScan entry;
            bool foundBody = false;
            bool foundExit = false;
            for (size_t t = 0; t < count; ++t) {
                if (fn.blocks[t].label == scan->bodyLabel) {
                    entry.body = t;
                    foundBody = true;
                }
                if (fn.blocks[t].label == scan->exitLabel) {
                    entry.exit = t;
                    foundExit = true;
                }
            }
            if (!foundBody || !foundExit || entry.body == b ||
                entry.body == entry.exit) {
                continue;
            }
            std::vector<size_t> stack{entry.body};
            while (!stack.empty()) {
                const size_t current = stack.back();
                stack.pop_back();
                if (current == b || current == entry.exit ||
                    !cfg.reachable[current] ||
                    !entry.region.insert(current).second) {
                    continue;
                }
                for (const size_t edgeIndex : cfg.successors[current]) {
                    const MirEdge& edge = cfg.edges[edgeIndex];
                    if (edge.to.has_value()) {
                        stack.push_back(*edge.to);
                    }
                }
            }
            mustEnterScans[b] = std::move(entry);
        }
    }
    std::vector<std::unordered_set<std::string>> liveIn(count), liveOut(count);
    std::vector<std::unordered_set<std::string>> liveInFirstArrival(count);
    // Worklist chaotic iteration of the same equations:
    // re-running every block until nothing changes made
    // nested must-enter scans superlinear (each round
    // propagated liveness one nesting level, copying a
    // string set per block; depth 40 took ~10 s in check).
    // A block is revisited only when a successor's liveIn
    // (or a scan body's, for first-arrival) actually grew.
    std::unordered_map<size_t, std::vector<size_t>> firstArrivalDependents;
    for (const auto& [header, scan] : mustEnterScans) {
        firstArrivalDependents[scan.body].push_back(header);
    }
    std::vector<size_t> worklist;
    std::vector<char> queued(count, 0);
    const auto enqueue = [&](size_t block) {
        if (block < count && cfg.reachable[block] && !queued[block]) {
            queued[block] = 1;
            worklist.push_back(block);
        }
    };
    for (size_t ri = cfg.reversePostOrder.size(); ri-- > 0;) {
        enqueue(cfg.reversePostOrder[ri]);
    }
    while (!worklist.empty()) {
        const size_t b = worklist.back();
        worklist.pop_back();
        queued[b] = 0;
        {
            std::unordered_set<std::string> out;
            for (const size_t edgeIndex : cfg.successors[b]) {
                const MirEdge& edge = cfg.edges[edgeIndex];
                if (!edge.to.has_value() || !cfg.reachable[*edge.to]) {
                    continue;
                }
                const auto header = mustEnterScans.find(*edge.to);
                const auto& successorLive =
                    header != mustEnterScans.end() &&
                            !header->second.region.count(b)
                        ? liveInFirstArrival[*edge.to]
                        : liveIn[*edge.to];
                out.insert(successorLive.begin(), successorLive.end());
            }
            std::unordered_set<std::string> live = out;
            for (size_t ii = blockEvents[b].size(); ii-- > 0;) {
                applyBackward(live, blockEvents[b][ii]);
            }
            std::unordered_set<std::string> firstLive;
            const auto mustEnter = mustEnterScans.find(b);
            if (mustEnter != mustEnterScans.end()) {
                // First arrival: only the body edge can be
                // taken, so exit liveness does not flow here.
                firstLive = liveIn[mustEnter->second.body];
                for (size_t ii = blockEvents[b].size(); ii-- > 0;) {
                    applyBackward(firstLive, blockEvents[b][ii]);
                }
            }
            if (out != liveOut[b] || live != liveIn[b] ||
                firstLive != liveInFirstArrival[b]) {
                liveOut[b] = std::move(out);
                liveIn[b] = std::move(live);
                liveInFirstArrival[b] = std::move(firstLive);
                for (const size_t edgeIndex : cfg.predecessors[b]) {
                    enqueue(cfg.edges[edgeIndex].from);
                }
                const auto dependents =
                    firstArrivalDependents.find(b);
                if (dependents != firstArrivalDependents.end()) {
                    for (const size_t header : dependents->second) {
                        enqueue(header);
                    }
                }
            }
        }
    }

    // --- Forward flow-sensitive provenance -------------------------
    // The flow-insensitive provenance above names every root a
    // borrow binding may ever hold; that rejects a carrier
    // rebound to a payload-less value (`c = None`,
    // `r = Fail(...)`, `s = "static"`) on every path reaching
    // an owner mutation, and a mutation in the branch where
    // the carrier holds `None` while the other branch assigns
    // `Some(view)`. This forward may-dataflow tracks, per
    // program point, the roots the value currently held may
    // borrow: a known rebind replaces the state (payload-less
    // is the static root), an unknown rebind keeps the
    // previous roots and marks the state unresolved, joins
    // union, and loops iterate to a fixpoint so a back edge
    // carrying `Some(view)` reaches a mutation at the loop
    // head. The conflict scan below reads roots/mut/parents
    // from this state when present and falls back to the
    // flow-insensitive provenance otherwise, so a state the
    // dataflow cannot prove never drops a root.
    ProvStateMap initialProv = emptyProvMap();
    for (const std::string& key : borrowBindingKeys) {
        if (definedInFunction.count(key) || !provenance.count(key)) {
            continue;
        }
        // Borrow parameter: the owner lives outside, rooted at
        // the parameter identity itself.
        ProvState state;
        state.present = true;
        state.roots = provenance[key].roots;
        for (const ParentLink& parent : provenance[key].parents) {
            addParent(state, parent.key);
        }
        state.mut = provenance[key].mut;
        state.unresolved = provenance[key].unresolved;
        state.name = provenance[key].name;
        initialProv[*provSlot(key)] =
            std::make_shared<const ProvState>(std::move(state));
    }

    // Snapshot of the value a creation/adoption event reads,
    // resolved against the state before the instruction.
    const auto resolveSource = [&](const MirOperandEvent& event,
                                   const ProvStateMap& pre) {
        ProvState snap;
        snap.present = true;
        snap.name = event.createsName;
        snap.mut = event.kind == MirEventKind::BorrowMut;
        if (event.envOwned) {
            snap.envKind = EnvKind::EnvOwned;
            snap.roots.push_back(Root{anonRootKey(event.valueText),
                                      event.valueText, {}, true});
            return snap;
        }
        if (event.rootPlace) {
            // Closure-call receiver place root, suppressed for
            // a proven no-owned-environment receiver.
            const ProvState* receiver = nullptr;
            std::shared_ptr<const ProvState> found;
            if (!event.key.empty() && event.path.empty()) {
                found = provAt(pre, event.key);
            } else if (event.key.empty()) {
                found = provAt(pre, tempStateKey(event.valueText));
            }
            if (found && found->present) {
                receiver = found.get();
            }
            if (receiver &&
                receiver->envKind == EnvKind::ProvenNoEnv) {
                snap.envKind = EnvKind::ProvenNoEnv;
                snap.roots.push_back(
                    Root{staticRootKey, "static text", {}});
                return snap;
            }
            snap.envKind = receiver ? receiver->envKind
                                    : EnvKind::Unknown;
            if (!event.key.empty()) {
                snap.roots.push_back(
                    Root{event.key, event.name, event.path, true});
            } else {
                snap.roots.push_back(
                    Root{anonRootKey(event.valueText),
                         event.valueText, event.path, true});
            }
            return snap;
        }
        const auto temp = provAt(pre, tempStateKey(event.valueText));
        if ((event.key.empty() ||
             event.key.rfind("$name:", 0) == 0) &&
            temp && temp->present &&
            event.valueText != event.createsName) {
            snap = *temp;
            for (Root& root : snap.roots) {
                root.path = joinPath(root.path, event.path);
            }
            if (snap.roots.empty() && isTempSlot(event.valueText)) {
                // The temp slot holds a value whose underlying
                // owner this layer cannot name (an unknown
                // carrier result): root at the slot itself and
                // keep the unresolved flag, so applySnapshot
                // stays conservative on a rebind.
                snap.roots.push_back(Root{anonRootKey(event.valueText),
                                          event.valueText,
                                          event.path});
            }
            if (event.ownerPlace && isTempSlot(event.valueText)) {
                // A view derived from a temporary storage
                // owner (`make_vec().span()`) borrows that
                // temp slot beside any capture roots, the
                // same owner-place rule as a named owner.
                const std::string anon = anonRootKey(event.valueText);
                const bool represented = std::any_of(
                    snap.roots.begin(), snap.roots.end(),
                    [&](const Root& root) {
                        return root.key == anon &&
                            root.path == event.path;
                    });
                if (!represented) {
                    snap.roots.push_back(
                        Root{anon, event.valueText, event.path});
                }
            }
            snap.mut = snap.mut ||
                event.kind == MirEventKind::BorrowMut;
            if (event.provenNoEnv &&
                snap.envKind == EnvKind::Unknown) {
                snap.envKind = EnvKind::ProvenNoEnv;
            }
            if (event.fnCarrier && event.provenanceOnly &&
                !event.createsKey.empty()) {
                for (Root& root : snap.roots) {
                    if (root.placeRoot && isAnonRootKey(root.key)) {
                        root.key = event.createsKey;
                        root.name = event.createsName.empty()
                            ? event.name
                            : event.createsName;
                        root.path = event.path;
                    }
                }
            }
            if (!event.createsName.empty()) {
                snap.name = event.createsName;
            }
            return snap;
        }
        if (isStaticLiteral(event.valueText) ||
            event.key == staticRootKey) {
            snap.roots.push_back(
                Root{staticRootKey, "static text", {}});
            snap.mut = false;
            if (event.provenNoEnv) {
                snap.envKind = EnvKind::ProvenNoEnv;
            }
            return snap;
        }
        if (!event.key.empty()) {
            const auto source = provAt(pre, event.key);
            if (source && source->present) {
                snap.envKind = source->envKind;
                for (const Root& root : source->roots) {
                    snap.roots.push_back(Root{
                        root.key, root.name,
                        joinPath(root.path, event.path),
                        root.placeRoot});
                }
                if (event.ownerPlace) {
                    // A view derived from a storage-owner or
                    // explicit ref place borrows that place
                    // itself, beside any capture roots the
                    // place's value carries: a non-capturing
                    // `Vec[fn]` owner proved only the static/
                    // empty capture set, so following its state
                    // alone left a live `Span[fn]` guarding no
                    // owner and push under it passed this gate.
                    const bool represented = std::any_of(
                        snap.roots.begin(), snap.roots.end(),
                        [&](const Root& root) {
                            return root.key == event.key &&
                                root.path == event.path;
                        });
                    if (!represented) {
                        snap.roots.push_back(Root{
                            event.key, event.name, event.path,
                            true});
                    }
                }
                addParent(snap, event.key);
                for (const std::string& parent :
                     source->parents) {
                    addParent(snap, parent);
                }
                snap.unresolved = source->unresolved;
                return snap;
            }
            snap.roots.push_back(
                Root{event.key, event.name, event.path,
                     event.fnCarrier});
            if (event.provenNoEnv) {
                snap.envKind = EnvKind::ProvenNoEnv;
            }
            if (borrowBindingKeys.count(event.key)) {
                addParent(snap, event.key);
                snap.unresolved = !provenance.count(event.key);
            }
            return snap;
        }
        // Anonymous temporary with no tracked temp state: the
        // borrow roots at the temporary slot named by the
        // projection/scan/pick source stamp. The escape check
        // above still owns storing it past its construct.
        if (isTempSlot(event.name)) {
            snap.roots.push_back(
                Root{anonRootKey(event.name), event.name, event.path});
            return snap;
        }
        if (isTempSlot(event.valueText)) {
            snap.roots.push_back(Root{anonRootKey(event.valueText),
                                      event.valueText, event.path});
            return snap;
        }
        snap.unresolved = true;
        return snap;
    };

    const auto applySnapshot = [&](ProvStateMap& state,
                                   const std::string& target,
                                   const ProvState& snap,
                                   bool unionInto) {
        // An unknown value (unresolved, and no named root --
        // at most the anonymous temporary slot it was read
        // from) never clears the previous roots: it may borrow
        // the same owner, and the frontend multi-candidate
        // guard owns the owners this layer cannot name. The
        // temporary root unions in beside the previous roots.
        const bool onlyAnonRoots =
            !snap.roots.empty() &&
            [&] {
                for (const Root& root : snap.roots) {
                    if (!isAnonRootKey(root.key)) {
                        return false;
                    }
                }
                return true;
            }();
        const auto slot = provSlot(target);
        if (!slot.has_value()) {
            return;
        }
        if (snap.unresolved &&
            (snap.roots.empty() || onlyAnonRoots)) {
            if (!state[*slot] || !state[*slot]->present) {
                state[*slot] =
                    std::make_shared<const ProvState>(snap);
            } else {
                unionIntoProvMap(state, *slot, snap);
                if (state[*slot]->name.empty() &&
                    !snap.name.empty()) {
                    ProvState named = *state[*slot];
                    named.name = snap.name;
                    state[*slot] =
                        std::make_shared<const ProvState>(
                            std::move(named));
                }
            }
            return;
        }
        if (unionInto) {
            unionIntoProvMap(state, *slot, snap);
        } else {
            state[*slot] =
                std::make_shared<const ProvState>(snap);
        }
        if (state[*slot]->name.empty()) {
            const auto named = bindingNames.find(target);
            if (named != bindingNames.end()) {
                ProvState namedState = *state[*slot];
                namedState.name = named->second;
                state[*slot] =
                    std::make_shared<const ProvState>(
                        std::move(namedState));
            }
        }
    };

    const auto staticSnapshot = [](const std::string& name) {
        ProvState snap;
        snap.present = true;
        snap.roots.push_back(Root{staticRootKey, "static text", {}});
        snap.name = name;
        snap.envKind = EnvKind::ProvenNoEnv;
        return snap;
    };
    const auto unknownSnapshot = [](const std::string& name, bool mut) {
        ProvState snap;
        snap.present = true;
        snap.unresolved = true;
        snap.mut = mut;
        snap.name = name;
        return snap;
    };

    // Transfer one instruction: creations and defines replace
    // (or, for aggregate field stores and several provenance
    // sources into one temp, union) the target state with a
    // snapshot of the value read, resolved pre-instruction.
    // The state moves through the transfer: copying the
    // whole provenance map per instruction made nested
    // scans cubic (map size, block count, and worklist
    // revisits all grow with nesting depth). Snapshots
    // still resolve against the pre-instruction state:
    // they are all collected first, then applied in
    // order to the moved-in state.
    struct TransferAction {
        std::string target;
        ProvState snap;
        bool unionInto = false;
        bool erase = false;
        bool keepSelf = false;
        std::string keepSelfName;
    };
    const auto transferInst = [&](const EventList& events,
                                  ProvStateMap state) {
        const ProvStateMap& pre = state;
        std::vector<TransferAction> actions;
        std::unordered_set<std::string> created;
        for (size_t ei = 0; ei < events.size(); ++ei) {
            const MirOperandEvent& event = events[ei];
            if ((event.kind == MirEventKind::Borrow ||
                 event.kind == MirEventKind::BorrowMut) &&
                (!event.createsKey.empty() ||
                 !event.createsName.empty())) {
                const bool tempTarget = event.createsKey.empty();
                const std::string target = tempTarget
                    ? tempStateKey(event.createsName)
                    : event.createsKey;
                const bool unionInto = created.count(target) ||
                    (event.provenanceOnly && !event.scopedCarrier &&
                     !tempTarget);
                actions.push_back(TransferAction{
                    target, resolveSource(event, pre), unionInto});
                created.insert(target);
                continue;
            }
            if (event.kind != MirEventKind::Define) {
                continue;
            }
            const MirOperandEvent* init =
                ei > 0 ? &events.front() : nullptr;
            const bool initIsBorrow = init && !init->key.empty() &&
                (init->placeKind == MirPlaceKind::Ref ||
                 init->placeKind == MirPlaceKind::RefMut ||
                 init->placeKind == MirPlaceKind::Carrier ||
                 // An Fn-carrier copy (`var g = f`) inherits
                 // the source closure's environment knowledge,
                 // so a static copy stays proven no-env.
                 event.fnCarrier);
            // Moving an Fn value/container into the target is
            // an ownership transfer, not a borrow of the
            // source slot (mirrors the creation collection):
            // a root at the source slot moves to the target
            // slot, the source parent link drops, and an
            // unknown-origin value (parameter) roots at the
            // target slot itself. A borrow-carrier copy
            // (init kind Borrow/Read) keeps the source root.
            const bool fnTransfer = initIsBorrow && event.fnCarrier &&
                init->kind == MirEventKind::Move &&
                init->key != event.key;
            const auto transferSnapshot =
                [&](ProvState snap, const std::string& targetKey,
                    const std::string& targetName) {
                    for (Root& root : snap.roots) {
                        if (root.key == init->key) {
                            root.key = targetKey;
                            root.name = targetName;
                            root.placeRoot = true;
                        }
                    }
                    std::vector<std::string> parents;
                    for (const std::string& parent : snap.parents) {
                        if (parent != init->key &&
                            parent != targetKey) {
                            parents.push_back(parent);
                        }
                    }
                    snap.parents = std::move(parents);
                    if (snap.roots.empty() && !snap.unresolved &&
                        snap.envKind != EnvKind::ProvenNoEnv) {
                        snap.roots.push_back(Root{targetKey,
                                                  targetName, {},
                                                  true});
                    }
                    return snap;
                };
            if (event.key.empty()) {
                // Temp slot binding/store (branch result slot).
                const std::string target = tempStateKey(event.name);
                if (created.count(target)) {
                    continue;
                }
                if (!event.initialized) {
                    TransferAction action;
                    action.target = target;
                    action.erase = true;
                    actions.push_back(std::move(action));
                } else {
                    const auto temp =
                        provAt(pre, tempStateKey(event.valueText));
                    if (temp && temp->present &&
                        event.valueText != event.name) {
                        actions.push_back(TransferAction{
                            target, *temp, false});
                    } else if (isStaticLiteral(event.valueText)) {
                        actions.push_back(TransferAction{
                            target, staticSnapshot(event.name),
                            false});
                    } else if (initIsBorrow) {
                        ProvState snap = resolveSource(*init, pre);
                        if (fnTransfer) {
                            snap = transferSnapshot(
                                std::move(snap),
                                anonRootKey(event.name), event.name);
                        }
                        actions.push_back(TransferAction{
                            target, snap, false});
                    } else {
                        actions.push_back(TransferAction{
                            target,
                            unknownSnapshot(event.name, false),
                            false});
                    }
                }
                created.insert(target);
                continue;
            }
            const std::string& target = event.key;
            if (created.count(target)) {
                continue;
            }
            if (!event.initialized) {
                TransferAction action;
                action.target = target;
                action.erase = true;
                actions.push_back(std::move(action));
                continue;
            }
            const bool borrowTyped =
                event.placeKind == MirPlaceKind::Ref ||
                event.placeKind == MirPlaceKind::RefMut ||
                event.placeKind == MirPlaceKind::Carrier;
            const auto temp = provAt(pre, tempStateKey(event.valueText));
            const bool tempPresent = temp && temp->present &&
                event.valueText != event.name;
            if (!borrowTyped && !borrowBindingKeys.count(target) &&
                !tempPresent && !event.fnCarrier) {
                // Plain owned/plain (re)define: no borrow state.
                TransferAction action;
                action.target = target;
                action.erase = true;
                actions.push_back(std::move(action));
                continue;
            }
            if (tempPresent) {
                ProvState snap = *temp;
                snap.mut = snap.mut ||
                    event.placeKind == MirPlaceKind::RefMut;
                snap.name = event.name;
                if (event.fnCarrier ||
                    event.placeKind == MirPlaceKind::Owned) {
                    for (Root& root : snap.roots) {
                        if (root.placeRoot &&
                            isAnonRootKey(root.key)) {
                            root.key = target;
                            root.name = event.name;
                            root.path = {};
                        }
                    }
                }
                actions.push_back(TransferAction{
                    target, snap, false});
            } else if (isStaticLiteral(event.valueText)) {
                actions.push_back(TransferAction{
                    target, staticSnapshot(event.name), false});
            } else if (init && init->key == target) {
                // Self copy keeps the held value's provenance.
                TransferAction action;
                action.target = target;
                action.keepSelf = true;
                action.keepSelfName = event.name;
                actions.push_back(std::move(action));
            } else if (initIsBorrow) {
                ProvState snap = resolveSource(*init, pre);
                if (fnTransfer) {
                    snap = transferSnapshot(std::move(snap), target,
                                            event.name);
                }
                snap.mut = snap.mut ||
                    event.placeKind == MirPlaceKind::RefMut;
                snap.name = event.name;
                if (event.fnCarrier ||
                    event.placeKind == MirPlaceKind::Owned) {
                    for (Root& root : snap.roots) {
                        if (root.placeRoot &&
                            isAnonRootKey(root.key)) {
                            root.key = target;
                            root.name = event.name;
                            root.path = {};
                        }
                    }
                }
                actions.push_back(TransferAction{
                    target, snap, false});
            } else {
                actions.push_back(TransferAction{
                    target,
                    unknownSnapshot(
                        event.name,
                        event.placeKind == MirPlaceKind::RefMut),
                    false});
            }
            created.insert(target);
        }
        for (const TransferAction& action : actions) {
            const auto slot = provSlot(action.target);
            if (!slot.has_value()) {
                continue;
            }
            if (action.erase) {
                state[*slot] = nullptr;
            } else if (action.keepSelf) {
                if (!state[*slot]) {
                    state[*slot] =
                        std::make_shared<const ProvState>(
                            unknownSnapshot(action.keepSelfName,
                                            false));
                }
            } else {
                applySnapshot(state, action.target, action.snap,
                              action.unionInto);
            }
        }
        return state;
    };

    struct BlockTransfer {
        ProvStateMap out;
        std::vector<ProvStateMap> afterInst;
    };
    std::vector<char> blockHasTryFail(count, 0);
    for (const MirEdge& edge : cfg.edges) {
        if (edge.kind == MirEdgeKind::TryFail) {
            blockHasTryFail[edge.from] = 1;
        }
    }
    const auto transferBlock = [&](size_t b, const ProvStateMap& in) {
        BlockTransfer result;
        ProvStateMap state = in;
        for (const EventList& events : blockEvents[b]) {
            state = transferInst(events, std::move(state));
            // Mid-block states are read only by try-fail
            // edges; recording a full map copy after every
            // instruction of every block is the other half
            // of the nested-scan cubic cost.
            if (blockHasTryFail[b]) {
                result.afterInst.push_back(state);
            }
        }
        result.out = std::move(state);
        return result;
    };

    const size_t entryBlock = cfg.reversePostOrder.empty()
        ? 0
        : cfg.reversePostOrder.front();
    std::vector<ProvStateMap> edgeProv(cfg.edges.size());
    std::vector<char> edgeProvSet(cfg.edges.size(), 0);
    std::vector<ProvStateMap> blockProvIn(count);
    // Worklist form of the same fixpoint equations (see
    // the liveness worklist above): a block is revisited
    // only when a predecessor edge state actually changed,
    // instead of re-transferring every block per round.
    std::vector<size_t> provWorklist;
    std::vector<char> provQueued(count, 0);
    const auto provEnqueue = [&](size_t block) {
        if (block < count && cfg.reachable[block] &&
            !provQueued[block]) {
            provQueued[block] = 1;
            provWorklist.push_back(block);
        }
    };
    for (size_t ri = cfg.reversePostOrder.size(); ri-- > 0;) {
        provEnqueue(cfg.reversePostOrder[ri]);
    }
    while (!provWorklist.empty()) {
        const size_t b = provWorklist.back();
        provWorklist.pop_back();
        provQueued[b] = 0;
        {
            ProvStateMap in = emptyProvMap();
            if (b == entryBlock) {
                for (size_t slot = 0; slot < provKeyCount; ++slot) {
                    unionIntoProvMap(in, slot, initialProv[slot]);
                }
            }
            for (const size_t edgeIndex : cfg.predecessors[b]) {
                if (!edgeProvSet[edgeIndex]) {
                    continue;
                }
                for (size_t slot = 0; slot < provKeyCount; ++slot) {
                    unionIntoProvMap(in, slot,
                                     edgeProv[edgeIndex][slot]);
                }
            }
            blockProvIn[b] = in;
            const BlockTransfer transfer = transferBlock(b, in);
            // Must-enter scan: the exit edge is only taken
            // after an iteration ran, so its state comes from
            // the back edges alone, not the first arrival --
            // the forward mirror of the liveness split above.
            // A carrier rebound to `None` in the body is then
            // payload-less after the scan, while a maybe-empty
            // scan keeps the pre-scan state on its exit edge.
            std::optional<ProvStateMap> mustEnterExit;
            const auto scanIt = mustEnterScans.find(b);
            if (scanIt != mustEnterScans.end()) {
                ProvStateMap backIn = emptyProvMap();
                for (const size_t edgeIndex : cfg.predecessors[b]) {
                    const MirEdge& edge = cfg.edges[edgeIndex];
                    if (!edgeProvSet[edgeIndex] ||
                        !scanIt->second.region.count(edge.from)) {
                        continue;
                    }
                    for (size_t slot = 0; slot < provKeyCount;
                         ++slot) {
                        unionIntoProvMap(
                            backIn, slot,
                            edgeProv[edgeIndex][slot]);
                    }
                }
                mustEnterExit = transferBlock(b, backIn).out;
            }
            for (const size_t edgeIndex : cfg.successors[b]) {
                const MirEdge& edge = cfg.edges[edgeIndex];
                ProvStateMap next;
                if (edge.kind == MirEdgeKind::TryFail &&
                    edge.instIndex < transfer.afterInst.size()) {
                    // Mid-block edge: state right after the try.
                    next = transfer.afterInst[edge.instIndex];
                } else if (edge.kind == MirEdgeKind::ScanExit &&
                           mustEnterExit.has_value()) {
                    next = *mustEnterExit;
                } else {
                    next = transfer.out;
                }
                if (!edgeProvSet[edgeIndex] ||
                    !provStateMapEqual(edgeProv[edgeIndex], next)) {
                    edgeProv[edgeIndex] = std::move(next);
                    edgeProvSet[edgeIndex] = 1;
                    if (edge.to.has_value()) {
                        provEnqueue(*edge.to);
                    }
                }
            }
        }
    }
    // State before each instruction, from the fixpoint block
    // inputs, for the conflict scan.
    std::vector<std::vector<ProvStateMap>> instProv(count);
    for (const size_t b : cfg.reversePostOrder) {
        ProvStateMap state = blockProvIn[b];
        for (const EventList& events : blockEvents[b]) {
            instProv[b].push_back(state);
            state = transferInst(events, std::move(state));
        }
    }

    // --- Conflict scan ---------------------------------------------
    std::unordered_set<std::string> reported;
    // One destroy conflict per borrower/root/span: replacing an
    // owner lowers to a drop plus a redefine at the same span,
    // which is one user error, not two.
    std::unordered_set<std::string> reportedDestroys;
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
            // Provenance of the values held at this point: a
            // live carrier rebound to a payload-less value on
            // every path here holds the static root and does
            // not conflict, while a join/back edge that may
            // still hold `Some(view)` keeps the owner root.
            const ProvStateMap& provState = instProv[b][ii];

            // Intra-instruction conflicts (one call borrowing the
            // same owner twice, or borrowing and moving it).
            for (size_t i = 0; i < events.size(); ++i) {
                for (size_t j = i + 1; j < events.size(); ++j) {
                    const MirOperandEvent& a = events[i];
                    const MirOperandEvent& c = events[j];
                    if (a.provenanceOnly || c.provenanceOnly ||
                        a.key.empty() || c.key.empty()) {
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
                    // Exclusivity over a root belongs to the
                    // place itself: borrowing an owned
                    // container `ref mut` (`stash(ref text,
                    // ref mut box)` where `box` already holds
                    // a closure viewing `text`) is exclusive
                    // over `box` only, and the capture guard
                    // root `text` it carries is shared, so it
                    // does not conflict with the shared
                    // `ref text` beside it -- exactly the
                    // frontend candidate rule. A view place
                    // (`ref mut`/`ref`/carrier) is exclusive
                    // over the root it points into, and a
                    // destroy of the owner place itself
                    // conflicts with any guard root naming it.
                    const auto exclusiveRoot =
                        [](const MirOperandEvent& event,
                           const Root& root, bool mutBorrow,
                           bool destroy) {
                            if (!mutBorrow && !destroy) {
                                return false;
                            }
                            return event.placeKind !=
                                       MirPlaceKind::Owned ||
                                   root.key == event.key;
                        };
                    std::string overlapName;
                    for (const Root& aRoot : rootsOf(a, provState)) {
                        for (const Root& cRoot : rootsOf(c, provState)) {
                            if (aRoot.key == cRoot.key &&
                                aRoot.key != staticRootKey &&
                                pathsOverlap(aRoot.path, cRoot.path) &&
                                ((exclusiveRoot(a, aRoot, aMutBorrow,
                                                aDestroy) &&
                                  cBorrow) ||
                                 (exclusiveRoot(c, cRoot, cMutBorrow,
                                                cDestroy) &&
                                  aBorrow))) {
                                overlapName =
                                    isAnonRootKey(cRoot.key)
                                        ? std::string(
                                              "a temporary value")
                                        : display(cRoot.name);
                            }
                        }
                    }
                    if (!overlapName.empty()) {
                        // A reborrow of a borrow in the same call is
                        // still two live views of one owner.
                        report("conflicting-borrows", b, c,
                               overlapName +
                                   " is borrowed and changed or borrowed "
                                   "again in the same call; split the call "
                                   "so one borrow finishes first");
                    }
                }
            }

            // Borrow bindings created by this very instruction:
            // a borrowed-owner drop scheduled beside the
            // creation (scan header over a temporary view, a
            // binding adopting a temporary projection) is the
            // lowering contract that the owner lives for the
            // construct/statement, not a destroy of the new
            // borrow. A drop in any later instruction while
            // the borrow is still live is a real conflict.
            std::unordered_set<std::string> createdHere;
            for (const MirOperandEvent& event : events) {
                if (!event.createsKey.empty()) {
                    createdHere.insert(event.createsKey);
                }
            }
            for (const MirOperandEvent& event : events) {
                if (event.provenanceOnly) {
                    continue;
                }
                // Redefining the owner destroys it for live
                // borrows; redefining a borrow carrier itself is
                // a rebind (the Borrow event beside it carries
                // any conflict with other live borrows).
                // Dropping a borrow carrier does not destroy
                // the root storage it views.
                const bool destroys = event.kind == MirEventKind::Mutate ||
                    event.kind == MirEventKind::Move ||
                    (event.kind == MirEventKind::Drop &&
                     !borrowBindingKeys.count(event.key)) ||
                    (event.kind == MirEventKind::Define && event.redefine &&
                     !borrowBindingKeys.count(event.key));
                // Destroying a place that itself roots a live
                // view (a closure environment slot) conflicts
                // even when that place is a borrow carrier
                // whose ordinary drop destroys no root storage.
                const bool destroysPlace =
                    event.kind == MirEventKind::Mutate ||
                    event.kind == MirEventKind::Move ||
                    event.kind == MirEventKind::Drop ||
                    (event.kind == MirEventKind::Define &&
                     event.redefine);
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
                if (!destroys && !createsBorrow && !destroysPlace) {
                    continue;
                }
                // Keyless events only act on a root when they
                // name a temporary slot: creating a borrow of
                // the temporary, or dropping/moving/mutating
                // the slot while a borrow of it is live.
                if (event.key.empty() && !isTempSlot(event.name)) {
                    continue;
                }
                const std::vector<Root> eventRoots = rootsOf(event, provState);
                for (const std::string& borrowKey : liveBorrows) {
                    if (borrowKey == event.key ||
                        borrowKey == event.createsKey ||
                        (destroys && createdHere.count(borrowKey))) {
                        continue;
                    }
                    const Provenance& prov = provenance[borrowKey];
                    const auto flowIt = provAt(provState, borrowKey);
                    const bool hasFlow = flowIt && flowIt->present;
                    const std::vector<Root>& borrowRoots = hasFlow
                        ? flowIt->roots
                        : prov.roots;
                    const bool borrowMut = hasFlow
                        ? flowIt->mut
                        : prov.mut;
                    const std::string borrowName =
                        hasFlow && !flowIt->name.empty()
                            ? flowIt->name
                            : prov.name;
                    // Mutation/borrow through a reborrow nested
                    // under the live borrow is exempt; the reverse
                    // (touching the parent while the child is live)
                    // is a conflict. The flow state's parent set
                    // is the snapshot at derivation time.
                    const auto eventFlow = provAt(provState, event.key);
                    bool nestedUnder = isAncestor(borrowKey, event.key);
                    if (eventFlow && eventFlow->present) {
                        for (const std::string& parent :
                             eventFlow->parents) {
                            nestedUnder =
                                nestedUnder || parent == borrowKey;
                        }
                    }
                    if (nestedUnder) {
                        continue;
                    }
                    for (const Root& root : borrowRoots) {
                        if (root.key == staticRootKey) {
                            continue;
                        }
                        bool overlaps = false;
                        if (event.kind == MirEventKind::Move) {
                            // Moving a place transfers that
                            // place; it does not destroy the
                            // owners the place merely captures
                            // or borrows through (a closure
                            // capturing a Span, a container of
                            // closures, the Fn transfer target
                            // inheriting those roots). Only a
                            // live borrow rooted at the moved
                            // place itself (or its anonymous
                            // temporary slot) conflicts; a
                            // view rooted at the place's
                            // environment slot is the
                            // placeOverlaps case below.
                            const std::string movedKey =
                                event.key.empty()
                                    ? anonRootKey(event.name)
                                    : event.key;
                            overlaps = root.key == movedKey &&
                                pathsOverlap(root.path, event.path);
                        } else {
                            for (const Root& eventRoot : eventRoots) {
                                overlaps = overlaps ||
                                    (root.key == eventRoot.key &&
                                     pathsOverlap(root.path,
                                                  eventRoot.path));
                            }
                        }
                        const bool placeOverlaps = destroysPlace &&
                            root.placeRoot && root.key == event.key &&
                            pathsOverlap(root.path, event.path);
                        if (destroys ? !overlaps && !placeOverlaps
                                     : createsBorrow ? !overlaps
                                                     : !placeOverlaps) {
                            continue;
                        }
                        if (destroys || placeOverlaps) {
                            const std::string destroyKey =
                                borrowKey + "|" + root.key + "|" +
                                std::to_string(event.span.line) + ":" +
                                std::to_string(event.span.column);
                            if (!reportedDestroys.insert(destroyKey)
                                     .second) {
                                continue;
                            }
                            const char* verb =
                                event.kind == MirEventKind::Move ? "moved"
                                : event.kind == MirEventKind::Drop
                                    ? "dropped"
                                    : "changed";
                            const std::string code =
                                event.kind == MirEventKind::Move
                                    ? "move-while-borrowed"
                                : event.kind == MirEventKind::Drop
                                    ? "drop-while-borrowed"
                                    : "mutate-while-borrowed";
                            report(code, b, event,
                                   (isAnonRootKey(root.key)
                                        ? std::string(
                                              "a temporary value")
                                        : display(root.name)) +
                                       " is " + verb +
                                       " while " + display(borrowName) +
                                       " still borrows it; finish using " +
                                       display(borrowName) +
                                       " first, or copy the value it needs "
                                       "into its own variable");
                        } else if (event.kind ==
                                       MirEventKind::BorrowMut ||
                                   borrowMut) {
                            report("conflicting-borrows", b, event,
                                   (isAnonRootKey(root.key)
                                        ? std::string(
                                              "a temporary value")
                                        : display(root.name)) +
                                       " is borrowed again while " +
                                       display(borrowName) +
                                       " still borrows it; finish using " +
                                       display(borrowName) +
                                       " before borrowing " +
                                       (isAnonRootKey(root.key)
                                            ? std::string(
                                                  "a temporary value")
                                            : display(root.name)) +
                                       " again");
                        }
                    }
                }
            }
        }
    }
    return result;
}

} // namespace claw::frontend::mir_analysis
