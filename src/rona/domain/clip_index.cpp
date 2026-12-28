#include "rona/domain/clip_index.h"

#include <algorithm>
#include <unordered_set>

namespace rona::core {

ClipIndex::ClipIndex(const Composition& composition) : composition_(&composition) {
    for (const Layer& layer : composition.layers) {
        if (layer.id != 0) layersById_.emplace(layer.id, &layer);
        for (const auto& slot : layer.clips)
            if (slot) clips_.emplace(slot->id, &*slot);
    }
    for (const Deck& deck : composition.decks) {
        for (const auto& row : deck.clips) {
            for (const auto& slot : row)
                if (slot) clips_.emplace(slot->id, &*slot);
        }
    }
}

const Clip* ClipIndex::findClipById(uint64_t id) const {
    const auto it = clips_.find(id);
    if (it != clips_.end()) return it->second;
    if (!composition_) return nullptr;
    const auto pooled = composition_->clips.find(id);
    return pooled == composition_->clips.end() ? nullptr : &pooled->second;
}

const Layer* ClipIndex::findLayerById(uint64_t id) const {
    const auto it = layersById_.find(id);
    return it == layersById_.end() ? nullptr : it->second;
}

int ClipIndex::findLayerIndexById(uint64_t id) const {
    if (id == 0 || !composition_) return -1;
    for (size_t i = 0; i < composition_->layers.size(); ++i)
        if (composition_->layers[i].id == id) return static_cast<int>(i);
    return -1;
}

std::vector<ClipRef> ClipIndex::collectClipRefs() const {
    std::vector<ClipRef> refs;
    if (!composition_) return refs;
    for (size_t li = 0; li < composition_->layers.size(); ++li) {
        const Layer& layer = composition_->layers[li];
        for (size_t si = 0; si < layer.clips.size(); ++si) {
            const auto& slot = layer.clips[si];
            if (!slot) continue;
            ClipRef ref;
            ref.clipId = slot->id;
            ref.layerId = layer.id;
            ref.layerIndex = static_cast<int>(li);
            ref.slot = static_cast<int>(si);
            refs.push_back(ref);
        }
    }
    for (size_t di = 0; di < composition_->decks.size(); ++di) {
        const Deck& deck = composition_->decks[di];
        for (size_t row = 0; row < deck.clips.size(); ++row) {
            for (size_t si = 0; si < deck.clips[row].size(); ++si) {
                const auto& slot = deck.clips[row][si];
                if (!slot) continue;
                ClipRef ref;
                ref.clipId = slot->id;
                ref.layerId = 0;
                ref.layerIndex = -1;
                ref.slot = static_cast<int>(si);
                ref.deckIndex = static_cast<int>(di);
                refs.push_back(ref);
            }
        }
    }
    // Timeline placements also hold references: deleting/replacing a Session clip that is
    // still placed on the Timeline must be blocked/confirmed by the G3.4 delete guard.
    for (const Placement& placement : composition_->timeline.placements) {
        if (placement.clipId == 0) continue;
        ClipRef ref;
        ref.clipId = placement.clipId;
        ref.layerId = placement.layerId;
        ref.layerIndex = findLayerIndexById(placement.layerId);
        ref.slot = -1;
        ref.deckIndex = -1;
        ref.placementId = placement.id;
        refs.push_back(ref);
    }
    return refs;
}

std::vector<ClipRef> ClipIndex::referencesTo(uint64_t clipId) const {
    std::vector<ClipRef> result;
    for (ClipRef& ref : collectClipRefs())
        if (ref.clipId == clipId) result.push_back(ref);
    return result;
}

bool ClipIndex::isReferenced(uint64_t clipId) const {
    if (clips_.find(clipId) != clips_.end()) return true;
    if (!composition_) return false;
    for (const Placement& placement : composition_->timeline.placements)
        if (placement.clipId == clipId) return true;
    return false;
}

int ClipIndex::referenceCount(uint64_t clipId) const {
    int count = 0;
    for (const ClipRef& ref : collectClipRefs())
        if (ref.clipId == clipId) ++count;
    return count;
}

int ClipIndex::referenceCountAfterRemoving(const ClipRef& leaving) const {
    int count = 0;
    for (const ClipRef& ref : collectClipRefs()) {
        if (ref.clipId != leaving.clipId) continue;
        if (ref == leaving) continue;
        ++count;
    }
    return count;
}

bool ClipIndex::canDeleteReference(const ClipRef& leaving) const {
    return referenceCountAfterRemoving(leaving) == 0;
}

uint64_t ClipIndex::uniqueClipId(uint64_t preferred) const {
    auto used = [&](uint64_t id) {
        if (clips_.find(id) != clips_.end()) return true;
        return composition_ && composition_->clips.find(id) != composition_->clips.end();
    };
    if (preferred != 0 && !used(preferred)) return preferred;
    uint64_t candidate = 1;
    if (composition_ && composition_->next_id > candidate) candidate = composition_->next_id;
    while (used(candidate)) ++candidate;
    return candidate;
}

size_t ensureLayerIds(Composition& composition) {
    std::unordered_set<uint64_t> used;
    uint64_t next = 1;
    for (Layer& layer : composition.layers) {
        if (layer.id == 0) continue;
        if (!used.insert(layer.id).second) {
            // Corrupt/duplicated layer ids break Timeline placement resolution; keep the
            // first layer's id and give later duplicates a fresh unique id below.
            layer.id = 0;
            continue;
        }
        next = std::max(next, layer.id + 1);
    }
    size_t assigned = 0;
    for (Layer& layer : composition.layers) {
        if (layer.id != 0) continue;
        while (used.count(next) != 0) ++next;
        layer.id = next++;
        used.insert(layer.id);
        ++assigned;
    }
    return assigned;
}

} // namespace rona::core
