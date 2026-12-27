#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "rona/domain/model.h"

namespace rona::core {

/// One in-memory reference to a clip: a Session grid slot, a Deck slot or a Timeline
/// placement.
struct ClipRef {
    uint64_t clipId = 0;
    uint64_t layerId = 0; ///< stable Layer::id when assigned; 0 for legacy/deck refs
    int layerIndex = -1;  ///< Session layer row; -1 for deck refs
    int slot = -1;        ///< column slot inside the layer row / deck row
    int deckIndex = -1;   ///< -1 for Session grid; >=0 for Deck::clips
    uint64_t placementId = 0; ///< non-zero for a Timeline placement reference

    bool inDeck() const { return deckIndex >= 0; }
    bool inTimeline() const { return placementId != 0; }
    bool operator==(const ClipRef&) const = default;
};

/// In-memory clip/layer registry for rona-core. It does not change the Session JSON
/// schema: it only indexes the Composition that is already loaded (grid + decks).
class ClipIndex {
public:
    explicit ClipIndex(const Composition& composition);

    const Clip* findClipById(uint64_t id) const;
    const Layer* findLayerById(uint64_t id) const;
    int findLayerIndexById(uint64_t id) const;

    std::vector<ClipRef> collectClipRefs() const;
    std::vector<ClipRef> referencesTo(uint64_t clipId) const;
    bool isReferenced(uint64_t clipId) const;
    int referenceCount(uint64_t clipId) const;
    /// Remaining references to the clip after removing one reference (e.g. a grid cell or
    /// deck slot). Timeline delete guard (G3.4): removal is allowed only when this is 0.
    int referenceCountAfterRemoving(const ClipRef& leaving) const;
    bool canDeleteReference(const ClipRef& leaving) const;

    /// Returns `preferred` when it is non-zero and unused; otherwise the first free id at
    /// or above Composition::next_id (never colliding with grid/deck clips).
    uint64_t uniqueClipId(uint64_t preferred = 0) const;

private:
    const Composition* composition_ = nullptr;
    std::unordered_map<uint64_t, const Clip*> clips_;
    std::unordered_map<uint64_t, const Layer*> layersById_;
};

/// Assigns stable unique non-zero ids to layers that do not have one yet. The ids are
/// additive in memory (for Timeline/Placement in v0.3) and do not alter legacy project
/// serialization until the format v3 pool/timeline is enabled. Returns how many layers
/// received an id.
size_t ensureLayerIds(Composition& composition);

} // namespace rona::core
