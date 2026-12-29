#include "rona/domain/undo_snapshot.h"

#include <cmath>
#include <cstring>

namespace rona::core {
namespace {

size_t jsonBytes(const json& value) {
    if (value.is_string()) {
        return sizeof(json) + value.get_ref<const std::string&>().capacity() + 1;
    }
    if (value.is_array()) {
        size_t total = sizeof(json) + value.size() * sizeof(json);
        for (const json& element : value) total += jsonBytes(element);
        return total;
    }
    if (value.is_object()) {
        size_t total = sizeof(json) + 64;
        for (auto it = value.begin(); it != value.end(); ++it) {
            total += it.key().capacity() + 1 + sizeof(json) + 24;
            total += jsonBytes(it.value());
        }
        return total;
    }
    return sizeof(json);
}

size_t effectBytes(const Effect& effect) {
    size_t total = sizeof(Effect);
    total += effect.kind.capacity();
    total += effect.mask_path.capacity();
    for (const auto& [key, param] : effect.params) {
        total += sizeof(param) + key.capacity() + 1 + param.mod_config.oscAddress.capacity();
    }
    total += effect.mix.mod_config.oscAddress.capacity();
    return total;
}

size_t instrumentBytes(const LayerInstrumentSpec& instrument) {
    size_t total = sizeof(LayerInstrumentSpec);
    total += instrument.kind.capacity();
    total += instrument.plugin_path.capacity();
    total += instrument.plugin_name.capacity();
    total += instrument.plugin_uid.capacity();
    total += instrument.state_b64.capacity();
    total += instrument.midi_out_device.capacity();
    total += jsonBytes(instrument.params);
    return total;
}

size_t audioFxBytes(const LayerAudioFxSpec& fx) {
    size_t total = sizeof(LayerAudioFxSpec);
    total += fx.kind.capacity();
    total += fx.plugin_path.capacity();
    total += fx.plugin_name.capacity();
    total += fx.plugin_uid.capacity();
    total += fx.state_b64.capacity();
    total += jsonBytes(fx.params);
    return total;
}

size_t graphBytes(const NodeGraph& graph) {
    size_t total = sizeof(NodeGraph) + graph.nodes.capacity() * sizeof(NodeGraphNode) +
                   graph.cables.capacity() * sizeof(NodeGraphCable) +
                   graph.exposed.capacity() * sizeof(NodeGraphExposed);
    for (const NodeGraphNode& node : graph.nodes) {
        total += node.type.capacity() + jsonBytes(node.params) + jsonBytes(node.data);
    }
    for (const NodeGraphCable& cable : graph.cables) {
        total += cable.from_port.capacity() + cable.to_port.capacity();
    }
    for (const NodeGraphExposed& exposed : graph.exposed) {
        total += exposed.key.capacity();
    }
    return total;
}

Layer copyLayerMetadata(const Layer& src) {
    Layer out;
    out.id = src.id;
    out.name = src.name;
    out.opacity = src.opacity;
    out.blend = src.blend;
    out.bypass = src.bypass;
    out.solo = src.solo;
    out.transition_secs = src.transition_secs;
    out.master = src.master;
    out.volume = src.volume;
    out.pan = src.pan;
    out.transition_blend = src.transition_blend;
    out.ignore_column = src.ignore_column;
    out.audio_output = src.audio_output;
    out.color = src.color;
    out.opacity_mod = src.opacity_mod;
    out.transform = src.transform;
    out.effects = src.effects;
    out.look = src.look;
    out.overlay = src.overlay;
    out.group = src.group;
    out.crossfade = src.crossfade;
    out.instrument = src.instrument;
    out.audio_effects = src.audio_effects;
    // out.clips intentionally left empty; clips live in UndoSnapshot::layerClips.
    return out;
}

Deck copyDeckMetadata(const Deck& src) {
    Deck out;
    out.name = src.name;
    out.columns = src.columns;
    // out.clips intentionally left empty; clips live in UndoSnapshot::deckClips.
    return out;
}

Composition copyCompositionMetadata(const Composition& src) {
    Composition out;
    out.version = src.version;
    out.name = src.name;
    out.width = src.width;
    out.height = src.height;
    out.master = src.master;
    out.master_output_pair = src.master_output_pair;
    out.master_mod = src.master_mod;
    out.bpm = src.bpm;
    out.columns = src.columns;
    out.layers.reserve(src.layers.size());
    for (const Layer& layer : src.layers) out.layers.push_back(copyLayerMetadata(layer));
    out.effects = src.effects;
    out.midi = src.midi;
    out.decks.reserve(src.decks.size());
    for (const Deck& deck : src.decks) out.decks.push_back(copyDeckMetadata(deck));
    out.current_deck = src.current_deck;
    out.groups = src.groups;
    out.crossfader = src.crossfader;
    out.audio_buses = src.audio_buses;
    out.audio_effects = src.audio_effects;
    out.reactivity = src.reactivity;
    out.launch_quantise = src.launch_quantise;
    out.dashboard = src.dashboard;
    out.dashboard_panel = src.dashboard_panel;
    out.next_id = src.next_id;
    out.timeline = src.timeline;
    out.timeline_pages = src.timeline_pages;
    out.active_timeline_id = src.active_timeline_id;
    // Pool clips are independent definitions; copying them keeps undo snapshots complete
    // until v0.3 moves clip storage to shared pool references.
    out.clips = src.clips;
    return out;
}

bool sameClip(const std::shared_ptr<const Clip>& a, const std::shared_ptr<const Clip>& b) {
    if (a == b) return true;
    if (!a || !b) return false;
    return *a == *b;
}

} // namespace

size_t estimateClipBytes(const Clip& clip) {
    size_t total = sizeof(Clip);
    total += clip.name.capacity();
    total += jsonBytes(clip.source);
    total += jsonBytes(clip.macros);
    total += jsonBytes(clip.input_recording);
    total += clip.effects.capacity() * sizeof(Effect);
    for (const Effect& effect : clip.effects) total += effectBytes(effect);
    total += effectBytes(clip.transform);
    total += clip.cue_points.capacity() * sizeof(float);
    total += clip.midi_clip.notes.capacity() * sizeof(MidiClipNote);
    total += clip.audio_edit.warp_mode.capacity();
    total += clip.audio_edit.warp_markers.capacity() * sizeof(AudioWarpMarker);
    total += clip.audio_edit.volume_envelope.capacity() * sizeof(AudioEnvelopePoint);
    total += clip.audio_edit.pan_envelope.capacity() * sizeof(AudioEnvelopePoint);
    for (const auto& [key, config] : clip.modulation) {
        total += sizeof(ModConfig) + key.capacity() + 1 + config.oscAddress.capacity() + 32;
    }
    if (clip.clip_graph) {
        total += sizeof(ClipGraph);
        total += clip.clip_graph->kind.capacity();
        total += graphBytes(clip.clip_graph->graph);
    }
    return total;
}

size_t estimateSnapshotMetadataBytes(const Composition& meta) {
    size_t total = sizeof(Composition);
    total += meta.name.capacity();
    total += meta.columns.capacity() * sizeof(Column);
    for (const Column& column : meta.columns) total += column.name.capacity();
    total += meta.layers.capacity() * sizeof(Layer);
    for (const Layer& layer : meta.layers) {
        total += sizeof(Layer) + layer.name.capacity();
        total += jsonBytes(layer.overlay);
        total += layer.effects.capacity() * sizeof(Effect);
        for (const Effect& effect : layer.effects) total += effectBytes(effect);
        total += effectBytes(layer.transform) + effectBytes(layer.look);
        total += instrumentBytes(layer.instrument);
        total += layer.audio_effects.capacity() * sizeof(LayerAudioFxSpec);
        for (const LayerAudioFxSpec& fx : layer.audio_effects) total += audioFxBytes(fx);
    }
    total += meta.effects.capacity() * sizeof(Effect);
    for (const Effect& effect : meta.effects) total += effectBytes(effect);
    total += jsonBytes(meta.midi);
    total += meta.decks.capacity() * sizeof(Deck);
    for (const Deck& deck : meta.decks) {
        total += deck.name.capacity() + deck.columns.capacity() * sizeof(Column);
        for (const Column& column : deck.columns) total += column.name.capacity();
    }
    total += meta.groups.capacity() * sizeof(LayerGroup);
    for (const LayerGroup& group : meta.groups) {
        total += group.name.capacity() + group.effects.capacity() * sizeof(Effect);
        for (const Effect& effect : group.effects) total += effectBytes(effect);
    }
    total += meta.audio_buses.capacity() * sizeof(AudioBus);
    for (const AudioBus& bus : meta.audio_buses) total += bus.name.capacity();
    total += meta.audio_effects.capacity() * sizeof(LayerAudioFxSpec);
    for (const LayerAudioFxSpec& fx : meta.audio_effects) total += audioFxBytes(fx);
    total += sizeof(DashboardConfig);
    total += meta.timeline.placements.capacity() * sizeof(Placement);
    total += meta.timeline.markers.capacity() * sizeof(TimelineMarker);
    for (const Placement& placement : meta.timeline.placements)
        total += placement.label.capacity() + 16;
    for (const TimelineMarker& marker : meta.timeline.markers)
        total += marker.name.capacity() + 16;
    total += meta.timeline_pages.capacity() * sizeof(TimelinePage);
    for (const TimelinePage& page : meta.timeline_pages) {
        total += page.name.capacity() + 16;
        total += page.timeline.placements.capacity() * sizeof(Placement);
        total += page.timeline.markers.capacity() * sizeof(TimelineMarker);
        for (const Placement& placement : page.timeline.placements)
            total += placement.label.capacity() + 16;
        for (const TimelineMarker& marker : page.timeline.markers)
            total += marker.name.capacity() + 16;
    }
    for (const auto& [id, clip] : meta.clips) {
        (void)id;
        total += estimateClipBytes(clip);
    }
    return total;
}

UndoSnapshot UndoSnapshot::capture(const Composition& comp, const UndoSnapshot* previous) {
    UndoSnapshot snap;
    snap.meta = copyCompositionMetadata(comp);
    snap.layerClips.resize(comp.layers.size());
    for (size_t i = 0; i < comp.layers.size(); ++i) {
        const auto& srcClips = comp.layers[i].clips;
        auto& dst = snap.layerClips[i];
        dst.resize(srcClips.size());
        const bool hasPrevLayer =
            previous && i < previous->layerClips.size() &&
            previous->layerClips[i].size() == srcClips.size();
        for (size_t j = 0; j < srcClips.size(); ++j) {
            if (!srcClips[j]) continue;
            if (hasPrevLayer && previous->layerClips[i][j] &&
                *previous->layerClips[i][j] == *srcClips[j]) {
                dst[j] = previous->layerClips[i][j];
            } else {
                dst[j] = std::make_shared<const Clip>(*srcClips[j]);
            }
        }
    }
    snap.deckClips.resize(comp.decks.size());
    for (size_t d = 0; d < comp.decks.size(); ++d) {
        const auto& srcDeck = comp.decks[d].clips;
        auto& dstDeck = snap.deckClips[d];
        dstDeck.resize(srcDeck.size());
        const bool hasPrevDeck = previous && d < previous->deckClips.size() &&
                                 previous->deckClips[d].size() == srcDeck.size();
        for (size_t i = 0; i < srcDeck.size(); ++i) {
            const auto& srcClips = srcDeck[i];
            auto& dst = dstDeck[i];
            dst.resize(srcClips.size());
            const bool hasPrevLayer =
                hasPrevDeck && previous->deckClips[d][i].size() == srcClips.size();
            for (size_t j = 0; j < srcClips.size(); ++j) {
                if (!srcClips[j]) continue;
                if (hasPrevLayer && previous->deckClips[d][i][j] &&
                    *previous->deckClips[d][i][j] == *srcClips[j]) {
                    dst[j] = previous->deckClips[d][i][j];
                } else {
                    dst[j] = std::make_shared<const Clip>(*srcClips[j]);
                }
            }
        }
    }
    return snap;
}

Composition UndoSnapshot::materialize() const {
    Composition out = meta;
    out.layers.resize(layerClips.size());
    for (size_t i = 0; i < layerClips.size() && i < out.layers.size(); ++i) {
        out.layers[i].clips.resize(layerClips[i].size());
        for (size_t j = 0; j < layerClips[i].size(); ++j) {
            if (layerClips[i][j]) out.layers[i].clips[j] = *layerClips[i][j];
        }
    }
    out.decks.resize(deckClips.size());
    for (size_t d = 0; d < deckClips.size() && d < out.decks.size(); ++d) {
        out.decks[d].clips.resize(deckClips[d].size());
        for (size_t i = 0; i < deckClips[d].size(); ++i) {
            out.decks[d].clips[i].resize(deckClips[d][i].size());
            for (size_t j = 0; j < deckClips[d][i].size(); ++j) {
                if (deckClips[d][i][j]) out.decks[d].clips[i][j] = *deckClips[d][i][j];
            }
        }
    }
    return out;
}

bool UndoSnapshot::equals(const UndoSnapshot& other) const {
    if (!(meta == other.meta)) return false;
    if (layerClips.size() != other.layerClips.size()) return false;
    for (size_t i = 0; i < layerClips.size(); ++i) {
        if (layerClips[i].size() != other.layerClips[i].size()) return false;
        for (size_t j = 0; j < layerClips[i].size(); ++j) {
            if (!sameClip(layerClips[i][j], other.layerClips[i][j])) return false;
        }
    }
    if (deckClips.size() != other.deckClips.size()) return false;
    for (size_t d = 0; d < deckClips.size(); ++d) {
        if (deckClips[d].size() != other.deckClips[d].size()) return false;
        for (size_t i = 0; i < deckClips[d].size(); ++i) {
            if (deckClips[d][i].size() != other.deckClips[d][i].size()) return false;
            for (size_t j = 0; j < deckClips[d][i].size(); ++j) {
                if (!sameClip(deckClips[d][i][j], other.deckClips[d][i][j])) return false;
            }
        }
    }
    return true;
}

bool UndoSnapshot::sameStructure(const UndoSnapshot& other) const {
    if (meta.layers.size() != other.meta.layers.size() ||
        meta.columns.size() != other.meta.columns.size())
        return false;
    if (layerClips.size() != other.layerClips.size()) return false;
    for (size_t i = 0; i < layerClips.size(); ++i) {
        if (layerClips[i].size() != other.layerClips[i].size()) return false;
        for (size_t j = 0; j < layerClips[i].size(); ++j) {
            const auto& a = layerClips[i][j];
            const auto& b = other.layerClips[i][j];
            if (static_cast<bool>(a) != static_cast<bool>(b)) return false;
            if (a && b && a->id != b->id) return false;
        }
    }
    return true;
}

bool UndoSnapshot::absorbMediaSecs(uint64_t clipId, double mediaSecs) {
    if (clipId == 0) return false;
    for (auto& layer : layerClips) {
        for (auto& slot : layer) {
            if (!slot || slot->id != clipId) continue;
            const auto current = slot->media_secs;
            if (!current || std::fabs(*current - mediaSecs) > 0.001) {
                auto copy = std::make_shared<Clip>(*slot);
                copy->media_secs = mediaSecs;
                slot = std::move(copy);
            }
            return true;
        }
    }
    return false;
}

size_t UndoSnapshot::metadataBytes() const {
    return estimateSnapshotMetadataBytes(meta);
}

size_t UndoSnapshot::clipCount() const {
    size_t count = 0;
    for (const auto& layer : layerClips)
        for (const auto& slot : layer)
            if (slot) ++count;
    for (const auto& deck : deckClips)
        for (const auto& layer : deck)
            for (const auto& slot : layer)
                if (slot) ++count;
    return count;
}

void UndoSnapshot::collectClipPointers(std::vector<const Clip*>& out) const {
    for (const auto& layer : layerClips)
        for (const auto& slot : layer)
            if (slot) out.push_back(slot.get());
    for (const auto& deck : deckClips)
        for (const auto& layer : deck)
            for (const auto& slot : layer)
                if (slot) out.push_back(slot.get());
}

} // namespace rona::core
