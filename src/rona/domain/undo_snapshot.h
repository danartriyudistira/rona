#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "rona/domain/model.h"

namespace rona::core {

/// Rough heap-byte estimate for one clip (strings, JSON payloads, MIDI notes, clip graph).
/// Used by the undo history memory budget; it does not need to be exact, only proportional.
size_t estimateClipBytes(const Clip& clip);

/// Rough heap-byte estimate for composition metadata (a snapshot's clips are estimated
/// separately via estimateClipBytes).
size_t estimateSnapshotMetadataBytes(const Composition& meta);

/// Structural-sharing snapshot of a Composition for the app undo/redo history.
///
/// Composition metadata is copied, while each clip slot is stored as a shared immutable
/// pointer. Consecutive snapshots reuse unchanged clip pointers, so an edit copies only the
/// clip(s) that actually changed instead of duplicating the whole document. `materialize()`
/// rebuilds an owned Composition when an undo/redo entry is restored.
struct UndoSnapshot {
    /// Composition metadata with every layer/deck clip list left empty.
    Composition meta;
    /// [layer][column] shared immutable clip (nullptr = empty slot).
    std::vector<std::vector<std::shared_ptr<const Clip>>> layerClips;
    /// [deck][layer][column] shared immutable clip.
    std::vector<std::vector<std::vector<std::shared_ptr<const Clip>>>> deckClips;

    /// Captures `comp`, reusing unchanged clip pointers from `previous` when provided.
    static UndoSnapshot capture(const Composition& comp,
                                const UndoSnapshot* previous = nullptr);

    /// Rebuilds an owned Composition (metadata + deep-copied clips) for restore.
    Composition materialize() const;

    /// Deep content equality with pointer fast-path for shared clips.
    bool equals(const UndoSnapshot& other) const;

    /// Same layer/column layout and clip ids (property edits vs layout edits).
    bool sameStructure(const UndoSnapshot& other) const;

    /// Absorbs an internally probed media duration into the snapshot without treating it
    /// as a user edit. Returns true when a matching clip was updated.
    bool absorbMediaSecs(uint64_t clipId, double mediaSecs);

    /// Estimated heap bytes of the metadata copy only (clips excluded).
    size_t metadataBytes() const;

    /// Number of occupied clip slots across layers and decks.
    size_t clipCount() const;

    /// Appends every non-null clip pointer (layers then decks) for memory accounting.
    void collectClipPointers(std::vector<const Clip*>& out) const;
};

} // namespace rona::core
