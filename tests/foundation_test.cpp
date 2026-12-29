#include <catch_amalgamated.hpp>

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "nodes/core/node_graph.h"
#include "nodes/core/node_registry.h"
#include "nodes/modules/utility/utility_control.h"
#include "rona/domain/audio_idle.h"
#include "rona/domain/clip_index.h"
#include "rona/domain/clip_runtime_plan.h"
#include "rona/domain/placement_runtime.h"
#include "rona/domain/cook.h"
#include "rona/domain/gltf_clip.h"
#include "rona/domain/model.h"
#include "rona/domain/instance_key.h"
#include "rona/domain/session_controller.h"
#include "rona/domain/timeline.h"
#include "rona/domain/timeline_playback.h"
#include "rona/domain/timeline_commands.h"
#include "rona/domain/transport_arbiter.h"
#include "rona/domain/undo_snapshot.h"
#include "rona/engine/mix_state.h"
#include "rona/platform/atomic_file.h"
#include "rona/project/project.h"
#include "syntetika/core/transport_scheduler.h"

#include <filesystem>
#include <fstream>
#include <miniz.h>

using namespace rona::core;
using syntetika::core::DueTransportEvent;
using syntetika::core::TransportEventKind;
using syntetika::core::TransportScheduler;

TEST_CASE("Audio idle predicate skips only when every producer is idle") {
    AudioIdleInputs idle;
    CHECK(shouldSkipAudioBlock(idle));

    AudioIdleInputs sceneClips;
    sceneClips.sceneHasClips = true;
    CHECK_FALSE(shouldSkipAudioBlock(sceneClips));

    AudioIdleInputs synth;
    synth.layerSynthNeedsRender = true; // f6dfa05 regression guard
    CHECK_FALSE(shouldSkipAudioBlock(synth));

    AudioIdleInputs asio;
    asio.asioActive = true;
    CHECK_FALSE(shouldSkipAudioBlock(asio));

    AudioIdleInputs metronome;
    metronome.metronomeEnabled = true;
    CHECK_FALSE(shouldSkipAudioBlock(metronome));

    AudioIdleInputs tone;
    tone.testTonePending = true;
    CHECK_FALSE(shouldSkipAudioBlock(tone));

    AudioIdleInputs nodePending;
    nodePending.nodeGraphPending = true;
    CHECK_FALSE(shouldSkipAudioBlock(nodePending));

    AudioIdleInputs producer;
    producer.anyNodeProducer = true;
    CHECK_FALSE(shouldSkipAudioBlock(producer));
}

TEST_CASE("ClipIndex finds clips and layers across grid and decks") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    comp.layers[0].name = "A";
    comp.layers[1].name = "B";
    CHECK(ensureLayerIds(comp) == 2);
    CHECK(comp.layers[0].id != 0);
    CHECK(comp.layers[1].id != comp.layers[0].id);
    CHECK(ensureLayerIds(comp) == 0); // idempotent

    Clip a;
    a.id = 10;
    a.name = "clip-a";
    Clip b;
    b.id = 20;
    b.name = "clip-b";
    comp.layers[0].clips = {a, std::nullopt};
    comp.layers[1].clips = {std::nullopt, b};
    comp.decks.clear();
    Deck deck;
    deck.name = "Deck 1";
    deck.clips = {{std::optional<Clip>(a), std::nullopt}};
    comp.decks.push_back(std::move(deck));
    comp.next_id = 21;

    ClipIndex index(comp);
    REQUIRE(index.findClipById(10) != nullptr);
    CHECK(index.findClipById(10)->name == "clip-a");
    REQUIRE(index.findClipById(20) != nullptr);
    CHECK(index.findClipById(99) == nullptr);
    CHECK(index.findLayerById(comp.layers[0].id) == &comp.layers[0]);
    CHECK(index.findLayerIndexById(comp.layers[1].id) == 1);
    CHECK(index.findLayerIndexById(0) == -1);

    const auto refs = index.collectClipRefs();
    REQUIRE(refs.size() == 3); // grid a, grid b, deck a
    int gridRefs = 0;
    int deckRefs = 0;
    for (const ClipRef& ref : refs) {
        if (ref.inDeck()) ++deckRefs;
        else ++gridRefs;
        if (ref.clipId == 10 && !ref.inDeck()) {
            CHECK(ref.layerId == comp.layers[0].id);
            CHECK(ref.layerIndex == 0);
            CHECK(ref.slot == 0);
        }
    }
    CHECK(gridRefs == 2);
    CHECK(deckRefs == 1);
    CHECK(index.referenceCount(10) == 2);
    CHECK(index.isReferenced(10));
    CHECK(index.isReferenced(20));
    CHECK_FALSE(index.isReferenced(30));
    CHECK(index.referencesTo(10).size() == 2);

    CHECK(index.uniqueClipId(21) == 21);
    CHECK(index.uniqueClipId(10) == 21); // preferred collides -> next free
    CHECK(index.uniqueClipId(20) == 21);

    // G3.4 delete guard: clip 10 is also in the deck, clip 20 only in the grid.
    ClipRef gridA;
    gridA.clipId = 10;
    gridA.layerId = comp.layers[0].id;
    gridA.layerIndex = 0;
    gridA.slot = 0;
    CHECK(index.referenceCountAfterRemoving(gridA) == 1);
    CHECK_FALSE(index.canDeleteReference(gridA));
    ClipRef gridB;
    gridB.clipId = 20;
    gridB.layerId = comp.layers[1].id;
    gridB.layerIndex = 1;
    gridB.slot = 1;
    CHECK(index.referenceCountAfterRemoving(gridB) == 0);
    CHECK(index.canDeleteReference(gridB));
}

TEST_CASE("InstanceKey separates Session clips from Timeline placements") {
    const InstanceKey session = sessionClipInstanceKey(77);
    CHECK(session == sessionInstanceKey(77));
    CHECK(session == (uint64_t{77} << 32));
    CHECK_FALSE(isPlacementInstanceKey(session));
    // ClipGraph voiceId layout matches the Session instance key lane suffix.
    CHECK(sessionInstanceKey(77, 9) == ((uint64_t{77} << 32) | 9));
    const InstanceKey placementA = placementInstanceKey(1);
    const InstanceKey placementB = placementInstanceKey(2);
    CHECK(placementA != placementB);
    CHECK(placementA != session);
    CHECK(isPlacementInstanceKey(placementA));
    CHECK(sessionClipInstanceKey(0) == 0);
    rona::render::LayerRuntime runtime;
    runtime.clip_id = 77;
    runtime.instance_key = sessionClipInstanceKey(runtime.clip_id);
    CHECK(runtime.instance_key == session);
}

TEST_CASE("TransportScheduler fires boundaries with sample offsets and dedupes") {
    TransportScheduler scheduler;
    const uint64_t first =
        scheduler.schedule(TransportEventKind::Launch, 1.0, 0, 2);
    const uint64_t second =
        scheduler.schedule(TransportEventKind::Launch, 1.5, 1, 3);
    CHECK(first != second);
    CHECK(scheduler.size() == 2);

    // Exact block start -> offset 0; mid block -> proportional offset; end boundary waits.
    auto due = scheduler.collectDue(1.0, 0.5, 480);
    REQUIRE(due.size() == 1);
    CHECK(due[0].event.id == first);
    CHECK(due[0].offsetSamples == 0);

    due = scheduler.collectDue(1.5, 0.5, 480);
    REQUIRE(due.size() == 1);
    CHECK(due[0].event.id == second);
    CHECK(due[0].offsetSamples == 0);

    // A boundary exactly at block end belongs to the next block.
    scheduler.schedule(TransportEventKind::Stop, 2.0, 0);
    due = scheduler.collectDue(1.5, 0.5, 480);
    CHECK(due.empty());
    due = scheduler.collectDue(2.0, 0.5, 480);
    REQUIRE(due.size() == 1);
    CHECK(due[0].event.kind == TransportEventKind::Stop);
    CHECK(due[0].offsetSamples == 0);

    // Mid-block event: half-way through a 480-frame block -> offset 240.
    scheduler.schedule(TransportEventKind::Launch, 3.25, 0, 1);
    due = scheduler.collectDue(3.0, 0.5, 480);
    REQUIRE(due.size() == 1);
    CHECK(due[0].offsetSamples == 240);

    // Overdue event catches up at offset 0.
    scheduler.schedule(TransportEventKind::Clear, 4.0, 0);
    due = scheduler.collectDue(5.0, 0.25, 480);
    REQUIRE(due.size() == 1);
    CHECK(due[0].event.kind == TransportEventKind::Clear);
    CHECK(due[0].offsetSamples == 0);

    // Duplicate (same kind/layer/target) updates its boundary instead of duplicating.
    scheduler.schedule(TransportEventKind::Launch, 6.5, 0, 1);
    const size_t before = scheduler.size();
    const uint64_t moved =
        scheduler.schedule(TransportEventKind::Launch, 7.0, 0, 1);
    CHECK(scheduler.size() == before);
    CHECK(scheduler.pending().back().id == moved);
    due = scheduler.collectDue(6.0, 0.5, 480);
    CHECK(due.empty());
    due = scheduler.collectDue(7.0, 0.5, 480);
    REQUIRE(due.size() == 1);
    CHECK(due[0].event.atBeat == Catch::Approx(7.0));

    // Paused blocks do not consume events.
    scheduler.schedule(TransportEventKind::Launch, 8.0, 1, 0);
    due = scheduler.collectDue(8.0, 0.5, 480, true);
    CHECK(due.empty());
    CHECK(scheduler.size() == 1);
    due = scheduler.collectDue(8.0, 0.5, 480, false);
    REQUIRE(due.size() == 1);

    // Cancel by id and by kind/layer; shiftPending moves boundaries.
    const uint64_t a = scheduler.schedule(TransportEventKind::Launch, 10.0, 0, 0);
    const uint64_t b = scheduler.schedule(TransportEventKind::Launch, 10.5, 1, 0);
    CHECK(scheduler.cancel(a));
    CHECK_FALSE(scheduler.cancel(a));
    CHECK(scheduler.size() == 1);
    scheduler.shiftPending(-0.5);
    due = scheduler.collectDue(10.0, 0.5, 480);
    REQUIRE(due.size() == 1);
    CHECK(due[0].event.id == b);
    CHECK(due[0].event.atBeat == Catch::Approx(10.0));
    scheduler.schedule(TransportEventKind::Seek, 12.0);
    scheduler.schedule(TransportEventKind::Stop, 12.5, 3);
    CHECK(scheduler.cancelPending(TransportEventKind::Seek) == 1);
    CHECK(scheduler.size() == 1);
    CHECK(scheduler.cancelPending(TransportEventKind::Stop, 3) == 1);
    CHECK(scheduler.empty());
}

namespace {
SessionLayerConfig makeLayer(int columns) {
    SessionLayerConfig layer;
    layer.cells.resize(static_cast<size_t>(columns));
    return layer;
}
SessionCellInfo makeCell(uint64_t clipId, int beatSnap = 0,
                         TriggerStyle trigger = TriggerStyle::Normal,
                         PlayMode mode = PlayMode::Loop) {
    SessionCellInfo cell;
    cell.hasClip = true;
    cell.clipId = clipId;
    cell.beatSnap = beatSnap;
    cell.trigger = trigger;
    cell.playMode = mode;
    return cell;
}
} // namespace

TEST_CASE("SessionController manual launch, empty column and clear layer") {
    SessionController controller(2);
    SessionLayerConfig l0 = makeLayer(2);
    l0.cells[0] = makeCell(101);
    l0.cells[1] = makeCell(102);
    SessionLayerConfig l1 = makeLayer(2);
    l1.cells[0] = makeCell(201);
    controller.configureLayer(0, l0);
    controller.configureLayer(1, l1);
    controller.setLaunchQuantise(LaunchQuantise::Off);

    controller.launchColumn(0, 0.25);
    auto events = controller.advance(0.25);
    REQUIRE(events.size() == 2);
    CHECK(events[0].type == SessionEventType::Launched);
    CHECK(events[0].layer == 0);
    CHECK(events[0].column == 0);
    CHECK(events[0].clipId == 101);
    CHECK(controller.layerState(0).activeColumn == 0);
    CHECK(controller.layerState(0).activeClipId == 101);
    CHECK(controller.layerState(1).activeClipId == 201);
    CHECK(controller.layerState(0).generation == 1);
    CHECK(controller.activeColumn() == 0);

    // Empty column ejects layer 1 and launches layer 0's second clip.
    controller.launchColumn(1, 1.0);
    events = controller.advance(1.0);
    REQUIRE(events.size() == 2);
    const SessionEvent* stopped = nullptr;
    const SessionEvent* launched = nullptr;
    for (const SessionEvent& ev : events) {
        if (ev.type == SessionEventType::Stopped) stopped = &ev;
        if (ev.type == SessionEventType::Launched) launched = &ev;
    }
    REQUIRE(stopped != nullptr);
    REQUIRE(launched != nullptr);
    CHECK(stopped->layer == 1);
    CHECK(launched->layer == 0);
    CHECK(launched->clipId == 102);
    CHECK_FALSE(controller.layerState(1).activeColumn.has_value());

    controller.clearLayer(0);
    events = controller.advance(1.5);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::ClearedLayer);
    CHECK(controller.layerState(0).activeClipId == 0);
}

TEST_CASE("SessionController quantised launch beat and bar boundaries") {
    SessionController controller(1);
    SessionLayerConfig l0 = makeLayer(2);
    l0.cells[0] = makeCell(10);
    l0.cells[1] = makeCell(11);
    controller.configureLayer(0, l0);
    controller.setLaunchQuantise(LaunchQuantise::Beat);

    controller.launchColumn(0, 1.2);
    auto events = controller.advance(1.2);
    REQUIRE(events.size() >= 1);
    CHECK(events.back().type == SessionEventType::Queued);
    CHECK(events.back().beat == Catch::Approx(2.0));
    CHECK(controller.queuedColumn() == 0);
    CHECK_FALSE(controller.layerState(0).activeColumn.has_value());
    CHECK(controller.advance(1.99).empty()); // still waiting
    events = controller.advance(2.0);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::Launched);
    CHECK(events[0].clipId == 10);
    CHECK(events[0].beat == Catch::Approx(2.0));
    CHECK(controller.queuedColumn() == -1);

    controller.setLaunchQuantise(LaunchQuantise::Bar);
    controller.launchColumn(1, 2.5);
    events = controller.advance(2.5);
    REQUIRE(events.size() == 1);
    CHECK(events[0].beat == Catch::Approx(4.0));
    CHECK(controller.layerState(0).queuedColumn == 1);
    CHECK(controller.layerState(0).queuedBeat == Catch::Approx(4.0));
    events = controller.advance(3.9);
    CHECK(events.empty());
    events = controller.advance(4.0);
    REQUIRE(events.size() == 1);
    CHECK(events[0].clipId == 11);
}

TEST_CASE("SessionController trigger, queues, toggle and stop all") {
    SessionController controller(1);
    SessionLayerConfig l0 = makeLayer(2);
    l0.cells[0] = makeCell(50);
    l0.cells[1] = makeCell(51, 0, TriggerStyle::Toggle);
    controller.configureLayer(0, l0);
    controller.setLaunchQuantise(LaunchQuantise::Beat);

    // Queue twice before boundary: second replaces the first, only one launch fires.
    controller.triggerCell(0, 0, 1.1);
    controller.triggerCell(0, 0, 1.4);
    auto events = controller.advance(1.5);
    REQUIRE(events.size() == 2); // two Queued events, one pending boundary
    CHECK(controller.layerState(0).queuedColumn == 0);
    events = controller.advance(2.0);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::Launched);
    CHECK(events[0].clipId == 50);

    // Toggle trigger while active ejects; pressing again restarts.
    controller.triggerCell(0, 1, 2.9);
    events = controller.advance(2.9); // drain Queued event at command time
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::Queued);
    events = controller.advance(3.0);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::Launched);
    CHECK(controller.layerState(0).activeColumn == 1);
    controller.triggerCell(0, 1, 4.1);
    events = controller.advance(4.1);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::Queued);
    events = controller.advance(5.0);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::Stopped);
    CHECK_FALSE(controller.layerState(0).activeColumn.has_value());

    // Stop all clears active and queued state.
    controller.setLaunchQuantise(LaunchQuantise::Off);
    controller.triggerCell(0, 0, 6.0);
    controller.setLaunchQuantise(LaunchQuantise::Bar);
    controller.triggerCell(0, 1, 6.1); // queued at 8
    controller.stopAll(6.5);
    events = controller.advance(6.5);
    CHECK(controller.layerState(0).activeClipId == 0);
    CHECK_FALSE(controller.layerState(0).queuedColumn.has_value());
    CHECK(controller.queuedColumn() == -1);
    (void)events;
}

TEST_CASE("SessionController ended, error and timeline override hooks") {
    SessionController controller(1);
    SessionLayerConfig l0 = makeLayer(1);
    l0.cells[0] = makeCell(70, 0, TriggerStyle::Normal, PlayMode::OnceClear);
    controller.configureLayer(0, l0);
    controller.launchColumn(0, 0.0);
    controller.advance(0.0);

    // Autopilot Off + OnceClear: Ended clears the layer, no auto-advance event.
    controller.notifyEnded(0, 70, 1.0);
    auto events = controller.advance(1.0);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::Ended);
    CHECK_FALSE(controller.layerState(0).activeColumn.has_value());

    // Error notification marks the layer and emits Error with detail.
    l0.cells[0].playMode = PlayMode::Loop;
    controller.configureLayer(0, l0);
    controller.launchColumn(0, 1.0);
    controller.advance(1.0);
    controller.notifyError(0, 70, "decoder failed", 1.2);
    events = controller.advance(1.2);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::Error);
    CHECK(events[0].detail == "decoder failed");
    CHECK(controller.layerState(0).error);

    // notifyEnded with Loop + autopilot off leaves active state unchanged.
    controller.notifyEnded(0, 70, 2.0);
    events = controller.advance(2.0);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::Ended);
    CHECK(controller.layerState(0).activeClipId == 70);

    // Timeline override hook activates an explicit clip immediately.
    controller.overrideLayer(0, 3, 999, 2.5);
    events = controller.advance(2.5);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::Launched);
    CHECK(events[0].clipId == 999);
    CHECK(events[0].detail == "timeline-override");
    CHECK(controller.layerState(0).activeColumn == 3);

    // Scheduled command hook fires at its absolute beat (Timeline scheduler seam).
    controller.scheduleAt(5.0, SessionCommandKind::TriggerCell, 0, 0);
    CHECK(controller.advance(4.9).empty());
    events = controller.advance(5.0);
    REQUIRE(events.size() == 1);
    CHECK(events[0].clipId == 70);
}

TEST_CASE("SessionController pause freezes queued boundary advancement") {
    SessionController controller(1);
    SessionLayerConfig l0 = makeLayer(1);
    l0.cells[0] = makeCell(5);
    controller.configureLayer(0, l0);
    controller.setLaunchQuantise(LaunchQuantise::Beat);
    controller.setTransportPaused(true);
    controller.launchColumn(0, 1.2);
    controller.advance(1.2);
    CHECK(controller.advance(2.0).empty());
    CHECK(controller.layerState(0).queuedColumn == 0);
    controller.setTransportPaused(false);
    auto events = controller.advance(2.0);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::Launched);
}

TEST_CASE("TransportScheduler collectDueInto matches collectDue and preserves overflow") {
    TransportScheduler a;
    TransportScheduler b;
    for (TransportScheduler* s : {&a, &b}) {
        s->schedule(TransportEventKind::Launch, 2.0, 0, 1);
        s->schedule(TransportEventKind::Launch, 2.5, 1, 2);
        s->schedule(TransportEventKind::Clear, 4.0, 0, -1);
    }
    DueTransportEvent out[4]{};
    const size_t got = a.collectDueInto(2.0, 1.0, 512, false, out, 4);
    REQUIRE(got == 2);
    CHECK(out[0].event.target == 1);
    CHECK(out[0].offsetSamples == 0);
    CHECK(out[1].event.target == 2);
    CHECK(out[1].offsetSamples == 256);
    // The remaining event stays queued for the next block.
    CHECK(a.size() == 1);
    const size_t rest = a.collectDueInto(4.0, 1.0, 512, false, out, 4);
    REQUIRE(rest == 1);
    CHECK(out[0].event.kind == TransportEventKind::Clear);
    // Capacity smaller than due count keeps the overflow queued, not dropped.
    const size_t first = b.collectDueInto(2.0, 1.0, 512, false, out, 1);
    REQUIRE(first == 1);
    CHECK(b.size() == 2);
    const size_t second = b.collectDueInto(2.0, 1.0, 512, false, out, 4);
    REQUIRE(second == 1);
    CHECK(out[0].event.target == 2);
    // Paused consumes nothing.
    CHECK(a.collectDueInto(10.0, 1.0, 512, true, out, 4) == 0);
}

TEST_CASE("SessionController external boundary execution applies scheduler events") {
    SessionController controller(1);
    SessionLayerConfig l0 = makeLayer(2);
    l0.cells[0] = makeCell(31);
    l0.cells[1] = makeCell(32);
    controller.configureLayer(0, l0);
    controller.setLaunchQuantise(LaunchQuantise::Beat);
    controller.setExternalBoundaryExecution(true);
    controller.launchColumn(1, 1.2);
    // UI beat passes the boundary, but with external execution it must NOT fire itself.
    auto events = controller.advance(2.5);
    bool queued = false;
    for (const auto& e : events) queued = queued || e.type == SessionEventType::Queued;
    CHECK(queued);
    CHECK_FALSE(controller.layerState(0).activeColumn.has_value());
    CHECK(controller.layerState(0).queuedColumn == 1);
    // Wrong target is ignored; the matching due event activates at the exact boundary beat.
    CHECK_FALSE(controller.applyTransportEvent(SessionBoundaryKind::Launch, 0, 0, 2.0));
    CHECK(controller.applyTransportEvent(SessionBoundaryKind::Launch, 0, 1, 2.0));
    CHECK(controller.layerState(0).activeColumn == 1);
    CHECK(controller.layerState(0).activeClipId == 32);
    events = controller.advance(2.5);
    REQUIRE(events.size() == 1);
    CHECK(events[0].type == SessionEventType::Launched);
    CHECK(events[0].beat == Catch::Approx(2.0));
    // Clear boundary at the next beat stops the layer.
    controller.launchColumn(0, 2.1); // cell 0 exists -> queued launch, not clear
    controller.advance(2.1);
    controller.configureLayer(0, makeLayer(2));
    controller.launchColumn(0, 2.2); // empty column -> queued clear
    CHECK(controller.layerState(0).queuedClear);
    CHECK(controller.applyTransportEvent(SessionBoundaryKind::Clear, 0, -1, 3.0));
    CHECK_FALSE(controller.layerState(0).activeColumn.has_value());
    // Fallback mode (no audio engine) fires queued boundaries from advance(beat) again.
    controller.setExternalBoundaryExecution(false);
    controller.launchColumn(0, 3.1);
    controller.advance(4.0);
    CHECK_FALSE(controller.layerState(0).queuedClear);
    CHECK_FALSE(controller.layerState(0).activeColumn.has_value());
    controller.configureLayer(0, SessionLayerConfig{});
    SessionLayerConfig l1 = makeLayer(1);
    l1.cells[0] = makeCell(41);
    controller.configureLayer(0, l1);
    controller.launchColumn(0, 4.1);
    controller.advance(5.0);
    CHECK(controller.layerState(0).activeClipId == 41);
}

TEST_CASE("SessionController owns autopilot walk, OnceClear and duration expiry") {
    SessionController controller(1);
    SessionLayerConfig l0 = makeLayer(3);
    l0.cells[0] = makeCell(51);
    l0.cells[0].autopilot = Autopilot::Next;
    l0.cells[1] = makeCell(52);
    l0.cells[2] = makeCell(53);
    controller.configureLayer(0, l0);
    controller.launchColumn(0, 0.0);
    // Ended on a Next clip walks to the next occupied column (column 1).
    controller.notifyEnded(0, 51, 2.0);
    auto events = controller.advance(2.0);
    bool launched = false;
    int col = -1;
    for (const auto& e : events)
        if (e.type == SessionEventType::Launched) {
            launched = true;
            col = e.column;
        }
    CHECK(launched);
    CHECK(col == 1);
    CHECK(controller.layerState(0).activeClipId == 52);

    // OnceClear clears the layer on Ended without autopilot.
    l0.cells[1].playMode = PlayMode::OnceClear;
    controller.configureLayer(0, l0);
    controller.notifyEnded(0, 52, 3.0);
    controller.advance(3.0);
    CHECK_FALSE(controller.layerState(0).activeColumn.has_value());

    // Autopilot Beats duration expires inside advance(nowBeat).
    l0.cells[1].playMode = PlayMode::Loop;
    l0.cells[0].autopilot = Autopilot::Next;
    l0.cells[0].autopilotDurationType = AutopilotDuration::Beats;
    l0.cells[0].autopilotDuration = 4.0;
    controller.configureLayer(0, l0);
    controller.launchColumn(0, 0.0);
    controller.advance(0.0);
    controller.advance(3.9);
    CHECK(controller.layerState(0).activeColumn == 0);
    events = controller.advance(4.0);
    bool autoAdvanced = false;
    for (const auto& e : events)
        if (e.type == SessionEventType::Launched && e.detail == "autopilot" &&
            e.column == 1)
            autoAdvanced = true;
    CHECK(autoAdvanced);
    CHECK(controller.layerState(0).activeColumn == 1);
    CHECK(controller.layerState(0).activeSinceBeat == Catch::Approx(4.0));
}

TEST_CASE("Timeline ticks use 1920 PPQ and JSON keeps integer ticks") {
    CHECK(timelineTicksToBeat(1920) == Catch::Approx(1.0));
    CHECK(timelineTicksToBeat(960) == Catch::Approx(0.5));
    CHECK(timelineBeatToTicks(1.5) == 2880);
    CHECK(timelineBeatToTicks(-0.25) == -480);

    Timeline timeline;
    timeline.loop = TimelineLoop{true, 480, 8160};
    timeline.markers.push_back(TimelineMarker{91, 3840, "Drop", 2});
    timeline.placements.push_back(Placement{101, 7, 1, 0, 7680, 480, true, "Intro"});

    const json encoded = timeline;
    CHECK(encoded["ppq"] == 1920);
    CHECK(encoded["placements"][0]["start_tick"].is_number_integer());
    CHECK(encoded["placements"][0]["length_ticks"] == 7680);
    CHECK(encoded["placements"][0]["offset_tick"] == 480);
    CHECK(encoded["placements"][0]["clip_id"] == 7);
    CHECK(encoded["placements"][0]["layer_id"] == 1);

    Timeline decoded = encoded.get<Timeline>();
    CHECK(decoded == timeline);
    CHECK(decoded.durationTicks() == 7680);
}

TEST_CASE("Timeline validation detects overlap, orphans and invalid ticks") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    ensureLayerIds(comp);
    Clip clip;
    clip.id = 50;
    clip.name = "Source";
    comp.layers[0].clips[0] = clip;
    comp.clips[50] = clip;
    const uint64_t layerA = comp.layers[0].id;
    const uint64_t layerB = comp.layers[1].id;

    Clip clipB;
    clipB.id = 51;
    clipB.name = "Source B";
    comp.layers[1].clips[0] = clipB;
    comp.clips[51] = clipB;

    Timeline timeline;
    Placement p1{1, 50, layerA, 0, 1920, 0, false, "A"};
    Placement p2{2, 50, layerA, 1920, 1920, 0, false, "B"};
    Placement p3{3, 51, layerB, 0, 960, 0, false, "C"};
    timeline.placements = {p1, p2, p3};
    std::string error;
    CHECK(validateTimeline(timeline, comp, &error));

    // Half-open range: touching edges do not overlap.
    Placement touching{4, 50, layerA, 3840, 960, 0, false, ""};
    CHECK_FALSE(placementConflicts(timeline, touching));
    Placement overlap{5, 50, layerA, 2880, 1920, 0, false, ""};
    CHECK(placementConflicts(timeline, overlap));
    CHECK_FALSE(placementConflicts(timeline, Placement{2, 50, layerA, 1920, 1920, 0, false, ""},
                                   2));
    CHECK_FALSE(placementConflicts(timeline, Placement{9, 50, layerB, 960, 1920, 0, false, ""}));

    Timeline bad = timeline;
    bad.placements.push_back(Placement{6, 50, layerA, 480, 960, 0, false, ""});
    CHECK_FALSE(validateTimeline(bad, comp, &error));
    CHECK(error.find("overlap") != std::string::npos);

    bad = timeline;
    bad.placements[0].clipId = 999;
    CHECK_FALSE(validateTimeline(bad, comp, &error));
    CHECK(error.find("missing clip") != std::string::npos);

    bad = timeline;
    bad.placements[0].layerId = 999;
    CHECK_FALSE(validateTimeline(bad, comp, &error));
    CHECK(error.find("missing layer") != std::string::npos);

    bad = timeline;
    bad.placements[0].lengthTicks = 0;
    CHECK_FALSE(validateTimeline(bad, comp, &error));

    bad = timeline;
    bad.placements[1].id = bad.placements[0].id;
    CHECK_FALSE(validateTimeline(bad, comp, &error));
    CHECK(error.find("duplicate") != std::string::npos);

    bad = timeline;
    bad.ppq = 960;
    CHECK_FALSE(validateTimeline(bad, comp, &error));
    CHECK(error.find("ppq") != std::string::npos);
}

TEST_CASE("Timeline repair fills pool/layer ids, fixes ids and drops overlapping placements") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    Clip a;
    a.id = 10;
    a.name = "A";
    Clip b;
    b.id = 20;
    b.name = "B";
    comp.layers[0].clips[0] = a;
    comp.layers[1].clips[0] = b;
    ensureLayerIds(comp);
    comp.next_id = 21;
    const uint64_t layerA = comp.layers[0].id;
    const uint64_t layerB = comp.layers[1].id;

    Timeline timeline;
    timeline.ppq = 480;
    timeline.markers.push_back(TimelineMarker{0, -5, "Start", 0});
    timeline.markers.push_back(TimelineMarker{50, 1920, "Drop", 0});
    timeline.loop = TimelineLoop{true, 0, 0};
    const uint64_t missingLayerId = 9999;
    timeline.placements.push_back(Placement{0, 10, layerA, -10, 960, -4, false, "first"});
    timeline.placements.push_back(Placement{50, 10, layerA, 0, 1920, 0, false, "overlap"});
    timeline.placements.push_back(Placement{60, 20, missingLayerId, 0, 960, 0, false, "orphan"});
    timeline.placements.push_back(Placement{61, 999, layerB, 0, 960, 0, false, "missing clip"});

    std::vector<std::string> log;
    repairTimeline(timeline, comp, &log);
    CHECK(timeline.ppq == kTimelinePpq);
    CHECK(comp.layers[0].id != 0);
    CHECK(comp.layers[1].id != 0);
    CHECK(comp.clips.count(10) == 1);
    CHECK(comp.clips.count(20) == 1);
    CHECK(timeline.loop.endTick > timeline.loop.startTick);
    CHECK(timeline.markers.size() == 2);
    CHECK(timeline.markers[0].tick == 0);
    CHECK(timeline.markers[0].id != 0);
    CHECK(timeline.markers[1].id == 50);

    // First placement repaired; overlapping same-layer placement dropped; both orphans dropped.
    REQUIRE(timeline.placements.size() == 1);
    CHECK(timeline.placements[0].clipId == 10);
    CHECK(timeline.placements[0].layerId == comp.layers[0].id);
    CHECK(timeline.placements[0].startTick == 0);
    CHECK(timeline.placements[0].offsetTick == 0);
    CHECK(timeline.placements[0].id != 0);
    CHECK(comp.next_id > timeline.placements[0].id);
    std::string error;
    CHECK(validateTimeline(timeline, comp, &error));
    CHECK(log.size() >= 4);
}

TEST_CASE("Timeline snapshot returns active placements with local and clip ticks") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    ensureLayerIds(comp);
    Clip clip;
    clip.id = 7;
    comp.clips[7] = clip;
    comp.layers[0].clips[0] = clip;
    const uint64_t layerA = comp.layers[0].id;
    const uint64_t layerB = comp.layers[1].id;
    comp.timeline.placements = {
        Placement{1, 7, layerA, 0, 3840, 240, true, "A"},
        Placement{2, 7, layerA, 3840, 1920, 0, false, "A2"},
        Placement{3, 7, layerB, 1920, 3840, 0, false, "B"},
    };

    TimelineSnapshot at = timelineSnapshot(comp, 2400);
    REQUIRE(at.active.size() == 2);
    CHECK(at.songTick == 2400);
    CHECK(at.active[0].placementId == 1);
    CHECK(at.active[0].layerIndex == 0);
    CHECK(at.active[0].localTick == 2400);
    CHECK(at.active[0].clipTick == 2640);
    CHECK(at.active[0].loop);
    CHECK(at.active[1].placementId == 3);
    CHECK(at.active[1].layerIndex == 1);
    CHECK(at.active[1].localTick == 480);
    CHECK(at.active[1].clipTick == 480);

    // End is exclusive.
    TimelineSnapshot boundary = timelineSnapshot(comp, 3840);
    REQUIRE(boundary.active.size() == 2);
    CHECK(boundary.active[0].placementId == 2);
    CHECK(boundary.active[1].placementId == 3);
    CHECK(timelineSnapshot(comp, 5760).active.empty());
    CHECK(timelineSnapshot(comp, 0).active.size() == 1);
}

namespace {
std::string readProjectEntry(const std::string& path, const char* entry) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, path.c_str(), 0)) return {};
    const int index = mz_zip_reader_locate_file(&zip, entry, nullptr, 0);
    if (index < 0) {
        mz_zip_reader_end(&zip);
        return {};
    }
    size_t size = 0;
    void* data = mz_zip_reader_extract_to_heap(&zip, static_cast<mz_uint>(index), &size, 0);
    std::string out;
    if (data) {
        out.assign(static_cast<char*>(data), size);
        mz_free(data);
    }
    mz_zip_reader_end(&zip);
    return out;
}

void writeProjectEntry(const std::string& path, const char* entry, const std::string& text) {
    mz_zip_archive zip{};
    mz_zip_writer_init_file(&zip, path.c_str(), 0);
    mz_zip_writer_add_mem(&zip, entry, text.data(), text.size(), MZ_DEFAULT_COMPRESSION);
    mz_zip_writer_finalize_archive(&zip);
    mz_zip_writer_end(&zip);
}
} // namespace

TEST_CASE("Timeline pages migrate, edit, duplicate, switch and round-trip") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    Clip clip;
    clip.id = 10;
    clip.name = "Clip";
    clip.source = {{"id", "plasma"}};
    comp.layers[0].clips.resize(1);
    comp.layers[0].clips[0] = clip;
    comp.clips[10] = clip;
    comp.next_id = 20;
    comp.timeline.placements = {Placement{1, 10, layerA, 0, 3840, 0, true, "Intro"}};
    comp.timeline.markers = {TimelineMarker{1, 1920, "Drop", 1}};
    comp.timeline.loop = TimelineLoop{true, 0, 7680};
    std::string error;

    // Legacy single timeline validates as a single-page project.
    CHECK(validateTimelinePages(comp, &error));
    const uint64_t page1 = ensureTimelinePages(comp);
    REQUIRE(page1 != 0);
    REQUIRE(comp.timeline_pages.size() == 1);
    CHECK(comp.active_timeline_id == page1);
    CHECK(comp.timeline_pages[0].name == "Timeline 1");
    CHECK(comp.timeline_pages[0].timeline == comp.timeline);
    CHECK(comp.timeline_pages[0].timeline.placements.size() == 1);
    CHECK(validateTimelinePages(comp, &error));

    // New page becomes active; the original page keeps its placements/markers/loop.
    const uint64_t page2 = addTimelinePage(comp, "Outro", 4);
    REQUIRE(page2 != 0);
    REQUIRE(comp.timeline_pages.size() == 2);
    CHECK(comp.active_timeline_id == page2);
    CHECK(comp.timeline.empty());
    CHECK(findTimelinePage(comp, page1)->timeline.placements.size() == 1);
    CHECK(findTimelinePage(comp, page2)->name == "Outro");
    CHECK(findTimelinePage(comp, page2)->color == 4);

    Placement page2Placement{30, 10, layerA, 0, 1920, 0, true, "OutroA"};
    activeTimeline(comp).placements.push_back(page2Placement);
    syncActiveTimeline(comp);
    CHECK(comp.timeline.placements.size() == 1);
    CHECK(comp.timeline.placements[0].label == "OutroA");

    // Switching back commits the mirror and mirrors the selected page.
    CHECK(setActiveTimelinePage(comp, page1));
    CHECK(comp.active_timeline_id == page1);
    CHECK(comp.timeline == findTimelinePage(comp, page1)->timeline);
    CHECK(comp.timeline.placements[0].label == "Intro");
    CHECK_FALSE(setActiveTimelinePage(comp, 999999));

    // Editing the active mirror is committed into the page when switching away.
    comp.timeline.markers.push_back(TimelineMarker{2, 3840, "Verse", 2});
    CHECK(setActiveTimelinePage(comp, page2));
    CHECK(findTimelinePage(comp, page1)->timeline.markers.size() == 2);
    CHECK(comp.timeline.placements[0].label == "OutroA");

    // Duplicate gets fresh page/placement/marker ids, inserts after source and activates.
    const uint64_t page3 = duplicateTimelinePage(comp, page2, "Outro Copy");
    REQUIRE(page3 != 0);
    REQUIRE(comp.timeline_pages.size() == 3);
    CHECK(comp.active_timeline_id == page3);
    CHECK(comp.timeline_pages[1].id == page2);
    CHECK(comp.timeline_pages[2].id == page3);
    const TimelinePage* dup = findTimelinePage(comp, page3);
    const TimelinePage* src = findTimelinePage(comp, page2);
    REQUIRE(dup != nullptr);
    REQUIRE(src != nullptr);
    CHECK(dup->name == "Outro Copy");
    REQUIRE(dup->timeline.placements.size() == 1);
    CHECK(dup->timeline.placements[0].label == "OutroA");
    CHECK(dup->timeline.placements[0].id != src->timeline.placements[0].id);
    CHECK(dup->timeline == comp.timeline);
    CHECK(validateTimelinePages(comp, &error));

    // Rename keeps ids stable and rejects empty/missing names.
    CHECK(renameTimelinePage(comp, page2, "Outro Renamed"));
    CHECK(findTimelinePage(comp, page2)->name == "Outro Renamed");
    CHECK_FALSE(renameTimelinePage(comp, page2, ""));
    CHECK_FALSE(renameTimelinePage(comp, 999999, "Nope"));

    // Reorder tabs without changing the active page.
    CHECK(moveTimelinePage(comp, page1, 2));
    CHECK(comp.timeline_pages[2].id == page1);
    CHECK_FALSE(moveTimelinePage(comp, page1, 2));
    CHECK(comp.active_timeline_id == page3);

    // Removing the active page selects a neighbor and syncs the mirror.
    CHECK(removeTimelinePage(comp, page3));
    REQUIRE(comp.timeline_pages.size() == 2);
    CHECK(comp.active_timeline_id != page3);
    CHECK(findTimelinePage(comp, comp.active_timeline_id) != nullptr);
    CHECK(comp.timeline == findTimelinePage(comp, comp.active_timeline_id)->timeline);
    CHECK(validateTimelinePages(comp, &error));

    // Repair fixes zero page id/name and assigns fresh cross-page placement ids.
    TimelinePage broken;
    broken.timeline.placements = {
        Placement{0, 10, layerA, 3840, 1920, 0, false, "Broken"}};
    comp.timeline_pages.push_back(broken);
    CHECK_FALSE(validateTimelinePages(comp, &error));
    std::vector<std::string> log;
    repairTimelinePages(comp, &log);
    CHECK(validateTimelinePages(comp, &error));
    CHECK(comp.timeline_pages.back().id != 0);
    CHECK_FALSE(comp.timeline_pages.back().name.empty());
    CHECK_FALSE(log.empty());

    // Remove until one page remains; the last page cannot be removed.
    while (comp.timeline_pages.size() > 1) {
        const uint64_t id = comp.timeline_pages.back().id;
        CHECK(removeTimelinePage(comp, id));
    }
    CHECK_FALSE(removeTimelinePage(comp, comp.timeline_pages.front().id));
    CHECK(comp.timeline_pages.size() == 1);

    // Add a second page again for JSON/project roundtrip checks.
    const uint64_t extra = addTimelinePage(comp, "Finale", 2);
    REQUIRE(extra != 0);
    const json encoded = comp;
    REQUIRE(encoded.contains("timelinePages"));
    REQUIRE(encoded.contains("activeTimelineId"));
    REQUIRE(encoded["timelinePages"].is_array());
    CHECK(encoded["timelinePages"].size() == comp.timeline_pages.size());
    Composition decoded = encoded.get<Composition>();
    CHECK(decoded.timeline_pages == comp.timeline_pages);
    CHECK(decoded.active_timeline_id == comp.active_timeline_id);
    CHECK(decoded.timeline == comp.timeline);
    CHECK(validateTimelinePages(decoded, &error));

    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-timeline-pages-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path path = dir / "pages.rona";
    REQUIRE(saveProject(path.string(), comp).ok);
    Composition loaded;
    REQUIRE(loadProject(path.string(), loaded).ok);
    CHECK(loaded.timeline_pages.size() == comp.timeline_pages.size());
    CHECK(loaded.active_timeline_id == comp.active_timeline_id);
    CHECK(loaded.timeline_pages == comp.timeline_pages);
    CHECK(loaded.timeline == comp.timeline);
    CHECK(validateTimelinePages(loaded, &error));

    // Undo snapshot keeps all pages and the active id.
    UndoSnapshot snap = UndoSnapshot::capture(loaded);
    Composition restored = snap.materialize();
    CHECK(restored.timeline_pages == loaded.timeline_pages);
    CHECK(restored.active_timeline_id == loaded.active_timeline_id);
    fs::remove_all(dir, ec);
}

TEST_CASE("Undo snapshot restores active Timeline page and its edits across pages") {
    using namespace rona::core;
    Composition comp = Composition::create_default();
    comp.layers.resize(1);
    ensureLayerIds(comp);
    const uint64_t layerId = comp.layers[0].id;
    ensureTimelinePages(comp);
    const uint64_t page1 = comp.active_timeline_id;
    Clip clip;
    clip.id = 10;
    clip.name = "Clip";
    clip.source = json{{"id", "plasma"}};
    comp.clips[10] = clip;
    comp.timeline.placements = {Placement{1, 10, layerId, 0, 1920, 0, true, "A"}};
    commitActiveTimeline(comp);
    const uint64_t page2 = addTimelinePage(comp, "Page 2");
    REQUIRE(page2 != 0);
    CHECK(comp.active_timeline_id == page2);
    CHECK(std::string(activeTimeline(comp).placements.size() == 0 ? "empty" : "not-empty") ==
          "empty");

    // Switch to page 1, then capture an undo snapshot with its placement.
    REQUIRE(setActiveTimelinePage(comp, page1));
    CHECK(activeTimeline(comp).placements.size() == 1);
    UndoSnapshot snapshot = UndoSnapshot::capture(comp);

    // Edit page 2 and leave it active (the state that should be undone).
    REQUIRE(setActiveTimelinePage(comp, page2));
    comp.timeline.placements.push_back(Placement{2, 10, layerId, 0, 1920, 0, true, "B"});
    commitActiveTimeline(comp);
    CHECK(comp.active_timeline_id == page2);
    CHECK(activeTimeline(comp).placements.size() == 1);

    // Undo: active page returns to page 1 and page 2's placement disappears.
    Composition restored = snapshot.materialize();
    CHECK(restored.active_timeline_id == page1);
    CHECK(activeTimeline(restored).placements.size() == 1);
    const TimelinePage* restoredPage2 = findTimelinePage(restored, page2);
    REQUIRE(restoredPage2 != nullptr);
    CHECK(restoredPage2->timeline.placements.empty());

    // Re-applying the edited state (redo) switches back to page 2 with its placement.
    UndoSnapshot redo = UndoSnapshot::capture(comp);
    Composition redone = redo.materialize();
    CHECK(redone.active_timeline_id == page2);
    CHECK(activeTimeline(redone).placements.size() == 1);
    CHECK(activeTimeline(redone).placements[0].id == 2);
}

TEST_CASE("Projects stay format v2 until timeline/pool is used, then save/load round-trip v3") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-timeline-project-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    // --- Legacy v2: no clips pool, no timeline section, manifest 2/minReader 2.
    Composition legacy = Composition::create_default();
    Clip c;
    c.id = 5;
    c.name = "Legacy";
    legacy.layers[0].clips[0] = c;
    legacy.next_id = 6;
    const fs::path v2Path = dir / "legacy.rona";
    REQUIRE(saveProject(v2Path.string(), legacy).ok);
    const json v2Manifest = json::parse(readProjectEntry(v2Path.string(), ".package/manifest.json"));
    CHECK(v2Manifest["formatVersion"] == 2);
    CHECK(v2Manifest["compatibility"]["minReader"] == 2);
    const json v2Body = json::parse(readProjectEntry(v2Path.string(), "visuals/composition.json"));
    CHECK_FALSE(v2Body.contains("clips"));
    CHECK_FALSE(v2Body.contains("timeline"));
    Composition legacyLoaded;
    REQUIRE(loadProject(v2Path.string(), legacyLoaded).ok);
    CHECK(legacyLoaded == legacy);

    // --- v3: timeline placements + pool; manifest 3/minReader 3.
    Composition v3 = legacy;
    ensureLayerIds(v3);
    v3.timeline.loop = TimelineLoop{true, 0, 7680};
    v3.timeline.markers.push_back(TimelineMarker{0, 1920, "Drop", 1});
    v3.timeline.placements.push_back(
        Placement{0, 5, v3.layers[0].id, 0, 3840, 0, true, "Intro"});
    v3.next_id = 6;
    const fs::path v3Path = dir / "timeline.rona";
    REQUIRE(saveProject(v3Path.string(), v3).ok);
    const json v3Manifest = json::parse(readProjectEntry(v3Path.string(), ".package/manifest.json"));
    CHECK(v3Manifest["formatVersion"] == 3);
    CHECK(v3Manifest["compatibility"]["minReader"] == 3);
    const json v3Body = json::parse(readProjectEntry(v3Path.string(), "visuals/composition.json"));
    CHECK(v3Body.contains("clips"));
    CHECK(v3Body.contains("timeline"));
    CHECK_FALSE(v3Body.contains("timelinePages"));
    CHECK_FALSE(v3Body.contains("activeTimelineId"));
    CHECK(v3Body["clips"].contains("5"));
    CHECK(v3Body["timeline"]["placements"][0]["start_tick"] == 0);
    CHECK(v3Body["timeline"]["placements"][0]["length_ticks"] == 3840);
    CHECK(v3Body["layers"][0].contains("id"));

    Composition v3Loaded;
    REQUIRE(loadProject(v3Path.string(), v3Loaded).ok);
    CHECK(v3Loaded.timeline.placements.size() == 1);
    CHECK(v3Loaded.timeline.placements[0].clipId == 5);
    CHECK(v3Loaded.timeline.placements[0].layerId == v3.layers[0].id);
    CHECK(v3Loaded.timeline.markers.size() == 1);
    CHECK(v3Loaded.timeline.loop.enabled);
    CHECK(v3Loaded.clips.count(5) == 1);
    CHECK(v3Loaded.clips.at(5).name == "Legacy");
    CHECK(v3Loaded.timeline_pages.empty());
    std::string error;
    CHECK(validateTimeline(v3Loaded.timeline, v3Loaded, &error));

    // --- Future format rejected without modifying the file.
    const fs::path v4Path = dir / "future.rona";
    {
        mz_zip_archive zip{};
        mz_zip_writer_init_file(&zip, v4Path.string().c_str(), 0);
        const std::string manifest = R"({"format":"syntetika-project","formatVersion":4})";
        const std::string body = v3Body.dump();
        mz_zip_writer_add_mem(&zip, ".package/manifest.json", manifest.data(), manifest.size(),
                              MZ_DEFAULT_COMPRESSION);
        mz_zip_writer_add_mem(&zip, "visuals/composition.json", body.data(), body.size(),
                              MZ_DEFAULT_COMPRESSION);
        mz_zip_writer_finalize_archive(&zip);
        mz_zip_writer_end(&zip);
    }
    Composition future;
    const ProjectResult futureResult = loadProject(v4Path.string(), future);
    CHECK_FALSE(futureResult.ok);
    CHECK(futureResult.error.find("newer than supported") != std::string::npos);

    // --- Undo snapshot preserves layer id, pool and timeline metadata.
    UndoSnapshot snap = UndoSnapshot::capture(v3Loaded);
    Composition restored = snap.materialize();
    CHECK(restored.layers[0].id == v3Loaded.layers[0].id);
    CHECK(restored.timeline == v3Loaded.timeline);
    CHECK(restored.clips == v3Loaded.clips);

    fs::remove_all(dir, ec);
}

TEST_CASE("Clip cook metadata round-trips additively in v2 and v3 projects") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-cook-project-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    Clip live;
    live.id = 7;
    live.name = "Live";
    json liveJson;
    to_json(liveJson, live);
    CHECK_FALSE(liveJson.contains("cook"));

    Clip clip = live;
    clip.name = "Frozen";
    clip.cook.enabled = true;
    clip.cook.cook_key = "0123456789abcdef";
    clip.cook.file = "7-0123456789abcdef.mov";
    clip.cook.width = 1920;
    clip.cook.height = 1080;
    clip.cook.fps = 60.0;
    clip.cook.frames = 120;
    clip.cook.duration_secs = 2.0;
    clip.cook.length_ticks = 7680;
    clip.cook.baked_bpm = 120.0;
    clip.cook.codec = "hapq";
    clip.cook.created_at = "2026-12-27T12:00:00Z";
    clip.cook.loop = true;

    json encoded;
    to_json(encoded, clip);
    REQUIRE(encoded.contains("cook"));
    CHECK(encoded["cook"]["enabled"] == true);
    CHECK(encoded["cook"]["cook_key"] == "0123456789abcdef");
    CHECK(encoded["cook"]["length_ticks"] == 7680);
    const Clip decoded = encoded.get<Clip>();
    CHECK(decoded.cook == clip.cook);
    CHECK(decoded == clip);

    // Format v2 project (Session grid only).
    Composition legacy = Composition::create_default();
    legacy.layers[0].clips[0] = clip;
    legacy.next_id = 8;
    const fs::path v2Path = dir / "cook-v2.rona";
    REQUIRE(saveProject(v2Path.string(), legacy).ok);
    const json v2Manifest = json::parse(readProjectEntry(v2Path.string(), ".package/manifest.json"));
    CHECK(v2Manifest["formatVersion"] == 2);
    const json v2Body = json::parse(readProjectEntry(v2Path.string(), "visuals/composition.json"));
    CHECK(v2Body["layers"][0]["clips"][0]["cook"]["enabled"] == true);
    Composition v2Loaded;
    REQUIRE(loadProject(v2Path.string(), v2Loaded).ok);
    REQUIRE(v2Loaded.layers[0].clips[0].has_value());
    CHECK(v2Loaded.layers[0].clips[0]->cook == clip.cook);

    // Format v3 project (Timeline placement + clip pool).
    Composition v3 = legacy;
    ensureLayerIds(v3);
    v3.timeline.placements.push_back(
        Placement{0, 7, v3.layers[0].id, 0, 7680, 0, true, "Frozen"});
    v3.next_id = 8;
    const fs::path v3Path = dir / "cook-v3.rona";
    REQUIRE(saveProject(v3Path.string(), v3).ok);
    const json v3Manifest = json::parse(readProjectEntry(v3Path.string(), ".package/manifest.json"));
    CHECK(v3Manifest["formatVersion"] == 3);
    Composition v3Loaded;
    REQUIRE(loadProject(v3Path.string(), v3Loaded).ok);
    REQUIRE(v3Loaded.clips.count(7) == 1);
    CHECK(v3Loaded.clips.at(7).cook == clip.cook);
    CHECK(v3Loaded.timeline.placements.size() == 1);
    CHECK(v3Loaded.timeline.placements[0].clipId == 7);

    fs::remove_all(dir, ec);
}

TEST_CASE("MIDI DAW foundation toggle filters DAW node modules while keeping audio FX") {
    using namespace rona::core;
    setMidiDawEnabled(true);
    REQUIRE(midiDawEnabled());
    bool hasInstrument = false;
    bool hasMidi = false;
    bool hasEffect = false;
    bool hasOscillator = false;
    bool hasMediaAudio = false;
    for (const NodeTypeSpec& spec : nodeTypeSpecs()) {
        if (isMidiDawNodeType(spec.type)) hasInstrument = true;
        if (spec.category == NodeCategory::Midi) hasMidi = true;
        if (spec.category == NodeCategory::AudioEffect) hasEffect = true;
        if (spec.type == "oscillator") hasOscillator = true;
        if (spec.type == "media.audio") hasMediaAudio = true;
    }
    CHECK(hasInstrument);
    CHECK(hasMidi);
    CHECK(hasEffect);
    CHECK(hasOscillator);
    CHECK(hasMediaAudio);

    setMidiDawEnabled(false);
    REQUIRE_FALSE(midiDawEnabled());
    hasInstrument = false;
    hasMidi = false;
    hasEffect = false;
    hasOscillator = false;
    hasMediaAudio = false;
    for (const NodeTypeSpec& spec : nodeTypeSpecs()) {
        if (isMidiDawNodeType(spec.type)) hasInstrument = true;
        if (spec.category == NodeCategory::Midi) hasMidi = true;
        if (spec.category == NodeCategory::AudioEffect) hasEffect = true;
        if (spec.type == "oscillator") hasOscillator = true;
        if (spec.type == "media.audio") hasMediaAudio = true;
    }
    CHECK_FALSE(hasInstrument);
    CHECK_FALSE(hasMidi);
    CHECK(hasEffect);
    CHECK(hasOscillator);
    CHECK(hasMediaAudio);
    CHECK(isMidiDawNodeType("synth"));
    CHECK(isMidiDawNodeType("drum_player"));
    CHECK(isMidiDawNodeType("midi_clip"));
    CHECK_FALSE(isMidiDawNodeType("oscillator"));
    CHECK_FALSE(isMidiDawNodeType("audio_noise"));
    CHECK_FALSE(isMidiDawNodeType("media.audio"));
    CHECK_FALSE(isMidiDawNodeType("audio_output"));
    CHECK_FALSE(isMidiDawNodeType("reverb"));
    // Legacy graph lookup still resolves hidden DAW modules so old projects compile safely.
    CHECK(findNodeType("synth") != nullptr);
    CHECK(findNodeType("midi_clip") != nullptr);

    setMidiDawEnabled(true);
    CHECK(midiDawEnabled());
}

TEST_CASE("Cook supports audio sidecar metadata, capabilities and cleanup") {
    namespace fs = std::filesystem;
    using namespace rona::core;
    const fs::path dir = fs::temp_directory_path() / "rona-cook-audio-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    LayerInstrumentSpec inst;
    inst.kind = "poly_synth";
    CHECK(inst.active());
    const std::string ctx = cookAudioContextKey(inst);
    CHECK(!ctx.empty());
    LayerInstrumentSpec changed = inst;
    changed.gain = 0.5f;
    CHECK(cookAudioContextKey(changed) != ctx);
    CHECK(cookAudioContextKey(LayerInstrumentSpec{}).empty());
    LayerInstrumentSpec nodeInst;
    nodeInst.kind = "node";
    CHECK(cookAudioContextKey(nodeInst).empty());

    Clip midi;
    midi.id = 42;
    midi.source = makePureMidiClipSource();
    midi.midi_clip.length_beats = 2.0f;
    MidiClipNote note;
    note.pitch = 60;
    note.start = 0.0;
    note.length = 0.5;
    note.velocity = 0.9f;
    midi.midi_clip.notes.push_back(note);
    setMidiDawEnabled(true);
    const CookCapabilities midiCaps = cookCapabilitiesForClip(midi, inst);
    CHECK_FALSE(midiCaps.visual);
    CHECK(midiCaps.audio);
    CHECK(midiCaps.any());
    const CookCapabilities noInstCaps = cookCapabilitiesForClip(midi, LayerInstrumentSpec{});
    CHECK_FALSE(noInstCaps.any());
    setMidiDawEnabled(false);
    CHECK_FALSE(cookCapabilitiesForClip(midi, inst).any());
    setMidiDawEnabled(true);

    Clip nodeGraph;
    nodeGraph.id = 43;
    nodeGraph.source = json{
        {"id", "rona_nodes"},
        {"type", "obs"},
        {"settings", {{"graph",
                       {{"nodes", json::array({json{{"id", 1}, {"type", "oscillator"}},
                                               json{{"id", 2}, {"type", "audio_output"}}})}}}}}};
    const CookCapabilities nodeCaps = cookCapabilitiesForClip(nodeGraph, LayerInstrumentSpec{});
    CHECK(nodeCaps.visual);
    CHECK(nodeCaps.audio);

    CookRecipe recipeA;
    recipeA.audio_context_hash = ctx;
    CookRecipe recipeB = recipeA;
    recipeB.audio_context_hash = "different-context";
    CHECK(cookKeyFor(midi, recipeA, dir.string()) != cookKeyFor(midi, recipeB, dir.string()));
    // Empty context is omitted so legacy visual cook keys keep their old value.
    CookRecipe visualRecipe;
    CHECK(cookKeyFor(nodeGraph, visualRecipe, dir.string()) ==
          cookKeyFor(nodeGraph, visualRecipe, dir.string()));

    const std::string cacheRoot = (dir / "cache").string();
    const std::string projectPath = (dir / "audio.rona").string();
    const std::string cookDir = cookDirectory(cacheRoot, projectPath);
    const std::string key = "0123456789abcdef";
    CHECK(cookAudioFileName(42, key) == "42-0123456789abcdef.f32");
    CHECK(cookAudioPathFor(cacheRoot, projectPath, 42, key) ==
          (fs::path(cookDir) / "42-0123456789abcdef.f32").string());

    CookMeta meta;
    meta.enabled = true;
    meta.cook_key = key;
    meta.width = 1280;
    meta.height = 720;
    meta.fps = 60.0;
    meta.baked_bpm = 120.0;
    meta.length_ticks = 3840;
    meta.codec = "hapq";
    meta.has_audio = true;
    meta.audio_file = cookAudioFileName(42, key);
    meta.audio_frames = 48000;
    meta.audio_sample_rate = 48000;
    meta.audio_context_hash = ctx;
    CHECK(evaluateCookStatus(meta, key, cookDir) == CookStatus::Missing);
    fs::create_directories(cookDir, ec);
    {
        std::ofstream out(fs::path(cookDir) / meta.audio_file, std::ios::binary);
        out << "f32-audio-bytes";
    }
    CHECK(evaluateCookStatus(meta, key, cookDir) == CookStatus::Cooked);

    // A cook with visual + audio requires both files.
    meta.file = cookFileName(42, key);
    CHECK(evaluateCookStatus(meta, key, cookDir) == CookStatus::Missing);
    {
        std::ofstream out(fs::path(cookDir) / meta.file, std::ios::binary);
        out << "mov";
    }
    CHECK(evaluateCookStatus(meta, key, cookDir) == CookStatus::Cooked);

    const std::string orphan = (fs::path(cookDir) / "orphan.f32").string();
    {
        std::ofstream out(orphan, std::ios::binary);
        out << "xxxx";
    }
    const CookCleanupResult cleaned = cleanupCookCache(cookDir, {meta});
    CHECK(cleaned.removed_files == 1);
    CHECK(cleaned.kept_files == 2);
    CHECK_FALSE(fs::exists(orphan));
    CHECK(fs::exists(fs::path(cookDir) / meta.audio_file));
    CHECK(fs::exists(fs::path(cookDir) / meta.file));

    // JSON round trip keeps the audio fields and recipe context.
    const json j = meta;
    CookMeta parsed;
    from_json(j, parsed);
    CHECK(parsed == meta);
    CHECK(parsed.has_audio);
    CHECK(parsed.audio_file == meta.audio_file);
    CHECK(parsed.audio_frames == 48000);
    CHECK(parsed.audio_sample_rate == 48000);
    CHECK(parsed.audio_context_hash == ctx);
    CHECK(cookRecipeFromMeta(parsed).audio_context_hash == ctx);

    fs::remove_all(dir, ec);
}

TEST_CASE("Cook key tracks visual definition, recipe, asset contents and ignores identity") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-cook-key-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path model = dir / "model.glb";
    {
        std::ofstream out(model, std::ios::binary);
        out << "glb-v1";
    }

    Clip clip;
    clip.id = 42;
    clip.name = "Hero";
    clip.source = json{
        {"id", "rona_nodes"},
        {"type", "rona_nodes"},
        {"settings",
         {{"graph",
           {{"nodes", json::array({json{{"id", 1},
                                        {"type", "gltf_mesh"},
                                        {"params", {{"path", model.string()}}}}})}}}}}};
    clip.params[0] = 0.5f;

    CookRecipe recipe;
    recipe.width = 1280;
    recipe.height = 720;
    recipe.fps = 60.0;
    recipe.bpm = 120.0;
    recipe.length_ticks = 3840;
    recipe.codec = "hapq";

    const std::string key = cookKeyFor(clip, recipe, dir.string());
    CHECK(key.size() == 16);
    CHECK(cookKeyFor(clip, recipe, dir.string()) == key);

    // Identity/non-visual bookkeeping does not invalidate a cook.
    Clip renamed = clip;
    renamed.id = 99;
    renamed.name = "Renamed";
    renamed.color = 4;
    renamed.playhead = 12.5;
    CHECK(cookKeyFor(renamed, recipe, dir.string()) == key);

    // Visual definition changes do.
    Clip paramsChanged = clip;
    paramsChanged.params[0] = 0.75f;
    CHECK(cookKeyFor(paramsChanged, recipe, dir.string()) != key);

    Clip graphChanged = clip;
    graphChanged.source["settings"]["graph"]["nodes"][0]["params"]["scale"] = 2.0;
    CHECK(cookKeyFor(graphChanged, recipe, dir.string()) != key);

    // Clip-level effects live on top of the cooked node output and must not invalidate
    // the node cook.
    Clip effectChanged = clip;
    Effect blur;
    blur.kind = "blur";
    effectChanged.effects.push_back(blur);
    CHECK(cookKeyFor(effectChanged, recipe, dir.string()) == key);

    Clip transformChanged = clip;
    transformChanged.transform.params["pos_x"] = Param{12.0f, {}};
    CHECK(cookKeyFor(transformChanged, recipe, dir.string()) != key);

    // Recipe changes do.
    CookRecipe otherRecipe = recipe;
    otherRecipe.bpm = 130.0;
    CHECK(cookKeyFor(clip, otherRecipe, dir.string()) != key);
    otherRecipe = recipe;
    otherRecipe.width = 1920;
    CHECK(cookKeyFor(clip, otherRecipe, dir.string()) != key);
    otherRecipe = recipe;
    otherRecipe.fps = 30.0;
    CHECK(cookKeyFor(clip, otherRecipe, dir.string()) != key);
    otherRecipe = recipe;
    otherRecipe.length_ticks = 7680;
    CHECK(cookKeyFor(clip, otherRecipe, dir.string()) != key);
    otherRecipe = recipe;
    otherRecipe.codec = "hap";
    CHECK(cookKeyFor(clip, otherRecipe, dir.string()) != key);

    // Asset content changes invalidate; restoring identical content restores the key.
    {
        std::ofstream out(model, std::ios::binary);
        out << "glb-v2-longer";
    }
    const std::string keyV2 = cookKeyFor(clip, recipe, dir.string());
    CHECK(keyV2 != key);
    {
        std::ofstream out(model, std::ios::binary);
        out << "glb-v1";
    }
    CHECK(cookKeyFor(clip, recipe, dir.string()) == key);

    // Missing asset yields a stable missing fingerprint, distinct from an existing file.
    fs::remove(model, ec);
    const std::string missingKey = cookKeyFor(clip, recipe, dir.string());
    CHECK(missingKey != key);
    CHECK(cookKeyFor(clip, recipe, dir.string()) == missingKey);

    fs::remove_all(dir, ec);
}

TEST_CASE("Cook cache layout resolves status and cleans unreferenced files") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-cook-cache-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    CHECK(cookDurationSeconds(1920, 120.0) == Catch::Approx(0.5));
    CHECK(cookDurationSeconds(7680, 120.0) == Catch::Approx(2.0));
    CHECK(cookDurationSeconds(15360, 120.0) == Catch::Approx(4.0));
    CHECK(cookFrameCount(7680, 120.0, 60.0) == 120);
    CHECK(cookFrameCount(15360, 120.0, 60.0) == 240);
    CHECK(cookDurationSeconds(0, 120.0) == 0.0);
    CHECK(cookFrameCount(1920, 0.0, 60.0) == 0);

    CHECK(std::string(cookStatusToString(CookStatus::Live)) == "live");
    CHECK(std::string(cookStatusToString(CookStatus::Cooked)) == "cooked");
    CHECK(std::string(cookStatusToString(CookStatus::NeedsRecook)) == "needs_recook");
    CHECK(std::string(cookStatusToString(CookStatus::Missing)) == "missing");
    CHECK(cookStatusFromString("cooked") == CookStatus::Cooked);
    CHECK(cookStatusFromString("needs_recook") == CookStatus::NeedsRecook);
    CHECK(cookStatusFromString("missing") == CookStatus::Missing);
    CHECK(cookStatusFromString("unknown") == CookStatus::Live);

    const std::string cacheRoot = (dir / "cache").string();
    const std::string projectPath = (dir / "demo.rona").string();
    const std::string cookDir = cookDirectory(cacheRoot, projectPath);
    CHECK(cookDir.find("Cooked") != std::string::npos);
    CHECK(cookProjectKey("") == "unsaved");
    CHECK(cookProjectKey(projectPath) != "unsaved");
    CHECK(cookDirectory(cacheRoot, projectPath) == cookDir);

    const std::string key = "abcdef0123456789";
    const std::string fileName = cookFileName(42, key);
    CHECK(fileName == "42-abcdef0123456789.mov");
    CHECK(cookPathFor(cacheRoot, projectPath, 42, key) ==
          (fs::path(cookDir) / fileName).string());

    CookMeta meta;
    meta.enabled = false;
    meta.cook_key = key;
    meta.file = fileName;
    CHECK(evaluateCookStatus(meta, "different-key", cookDir) == CookStatus::Live);

    meta.enabled = true;
    CHECK(evaluateCookStatus(meta, "different-key", cookDir) == CookStatus::NeedsRecook);
    CHECK(evaluateCookStatus(meta, key, cookDir) == CookStatus::Missing);

    fs::create_directories(cookDir, ec);
    {
        std::ofstream out(fs::path(cookDir) / fileName, std::ios::binary);
        out << "cooked-bytes";
    }
    CHECK(evaluateCookStatus(meta, key, cookDir) == CookStatus::Cooked);

    const fs::path orphanVideo = fs::path(cookDir) / "orpha.mov";
    const fs::path orphanTemp = fs::path(cookDir) / "partial.tmp";
    {
        std::ofstream out(orphanVideo, std::ios::binary);
        out << "12345";
        std::ofstream tmp(orphanTemp, std::ios::binary);
        tmp << "tmp";
    }
    const CookCleanupResult cleaned = cleanupCookCache(cookDir, {meta});
    CHECK(cleaned.removed_files == 2);
    CHECK(cleaned.kept_files == 1);
    CHECK(cleaned.freed_bytes == 8);
    CHECK(fs::exists(fs::path(cookDir) / fileName));
    CHECK_FALSE(fs::exists(orphanVideo));
    CHECK_FALSE(fs::exists(orphanTemp));

    const CookCleanupResult second = cleanupCookCache(cookDir, {meta});
    CHECK(second.removed_files == 0);
    CHECK(second.kept_files == 1);
    CHECK(second.freed_bytes == 0);

    const CookCleanupResult missingDir = cleanupCookCache((dir / "no-such-dir").string(), {});
    CHECK(missingDir.removed_files == 0);
    CHECK(missingDir.kept_files == 0);

    fs::remove_all(dir, ec);
}

TEST_CASE("Time Slider and FFT Audio utility nodes evaluate and expose parameter drive") {
    using namespace rona::nodes;
    const NodeTypeSpec* ts = findNodeType("time_slider");
    const NodeTypeSpec* fft = findNodeType("fft_audio");
    REQUIRE(ts != nullptr);
    REQUIRE(fft != nullptr);
    CHECK(ts->category == NodeCategory::Utility);
    CHECK(fft->category == NodeCategory::Utility);
    CHECK(ts->outputs.size() == 1);
    CHECK(ts->outputs[0].type == NodePortType::Float);
    CHECK(fft->outputs.size() == 1);
    CHECK(fft->outputs[0].type == NodePortType::Float);
    CHECK(ts->inputs.empty());
    CHECK(fft->inputs.empty());

    // Time Slider: beat/seconds cycles, curves, phase and min/max scaling.
    json tsParams = defaultParams(*ts);
    tsParams["sync"] = "beats";
    tsParams["beats"] = 4.0f;
    tsParams["wave"] = "pingpong";
    CHECK(evaluateTimeSliderValue(0.0, 0.0, tsParams) == Catch::Approx(0.0f));
    CHECK(evaluateTimeSliderValue(1.0, 2.0, tsParams) == Catch::Approx(1.0f));
    CHECK(evaluateTimeSliderValue(2.0, 4.0, tsParams) == Catch::Approx(0.0f));
    tsParams["wave"] = "ramp";
    CHECK(evaluateTimeSliderValue(1.0, 2.0, tsParams) == Catch::Approx(0.5f));
    tsParams["wave"] = "square";
    CHECK(evaluateTimeSliderValue(0.5, 1.0, tsParams) == Catch::Approx(1.0f));
    CHECK(evaluateTimeSliderValue(1.5, 3.0, tsParams) == Catch::Approx(0.0f));
    tsParams["sync"] = "seconds";
    tsParams["seconds"] = 4.0f;
    tsParams["wave"] = "pingpong";
    CHECK(evaluateTimeSliderValue(2.0, 0.0, tsParams) == Catch::Approx(1.0f));
    tsParams["min"] = 0.2f;
    tsParams["max"] = 0.8f;
    CHECK(evaluateTimeSliderValue(2.0, 0.0, tsParams) == Catch::Approx(0.8f));
    CHECK(evaluateTimeSliderValue(0.0, 0.0, tsParams) == Catch::Approx(0.2f));

    // FFT Audio: band selection, direct follower, trigger pulse and gate.
    json fftParams = defaultParams(*fft);
    fftParams["band"] = "low";
    fftParams["respond"] = "direct";
    fftParams["gain"] = 1.0f;
    fftParams["attack"] = 0.01f;
    fftParams["decay"] = 0.1f;
    FftAudioState state;
    const std::array<float, 3> lowBand{0.5f, 0.1f, 0.9f};
    const float first = evaluateFftAudioValue(lowBand, fftParams, 0.0, state);
    const float second = evaluateFftAudioValue(lowBand, fftParams, 1.0 / 60.0, state);
    CHECK(first > 0.0f);
    CHECK(second > first);
    CHECK(second <= 0.5f);
    fftParams["band"] = "high";
    FftAudioState highState;
    const float high = evaluateFftAudioValue(lowBand, fftParams, 0.0, highState);
    CHECK(high > second);

    fftParams["band"] = "low";
    fftParams["respond"] = "trigger";
    fftParams["threshold"] = 0.5f;
    fftParams["decay"] = 0.5f;
    FftAudioState triggerState;
    CHECK(evaluateFftAudioValue(std::array<float, 3>{0.1f, 0.0f, 0.0f}, fftParams, 0.0, triggerState) ==
          Catch::Approx(0.0f));
    CHECK(evaluateFftAudioValue(std::array<float, 3>{0.9f, 0.0f, 0.0f}, fftParams, 0.1, triggerState) ==
          Catch::Approx(1.0f));
    const float decayed =
        evaluateFftAudioValue(std::array<float, 3>{0.9f, 0.0f, 0.0f}, fftParams, 0.2, triggerState);
    CHECK(decayed > 0.5f);
    CHECK(decayed < 1.0f);

    fftParams["respond"] = "gate";
    FftAudioState gateState;
    CHECK(evaluateFftAudioValue(std::array<float, 3>{0.6f, 0.0f, 0.0f}, fftParams, 0.0, gateState) ==
          Catch::Approx(1.0f));
    CHECK(evaluateFftAudioValue(std::array<float, 3>{0.2f, 0.0f, 0.0f}, fftParams, 0.1, gateState) ==
          Catch::Approx(0.0f));

    // Both nodes are time/audio reactive and compile as Float sources wired into a visual
    // node's auto-generated parameter port.
    NodeGraph graph;
    NodeGraphNode colorize;
    colorize.id = 1;
    colorize.type = "colorize";
    if (const NodeTypeSpec* colorSpec = findNodeType("colorize"))
        colorize.params = defaultParams(*colorSpec);
    NodeGraphNode slider;
    slider.id = 2;
    slider.type = "time_slider";
    slider.params = defaultParams(*ts);
    NodeGraphNode analyzer;
    analyzer.id = 3;
    analyzer.type = "fft_audio";
    analyzer.params = defaultParams(*fft);
    graph.nodes = {colorize, slider, analyzer};
    graph.cables.push_back(NodeGraphCable{2, "out", 1, "amount"});
    graph.cables.push_back(NodeGraphCable{3, "out", 1, "brightness"});
    CHECK_FALSE(nodeGraphIsStatic(graph));
    CompiledGraph compiled;
    std::string error;
    REQUIRE(compileNodeGraph(graph, compiled, &error));
    const auto inputIt = compiled.inputs.find(0);
    REQUIRE(inputIt != compiled.inputs.end());
    CHECK(inputIt->second.count("amount") == 1);
    CHECK(inputIt->second.count("brightness") == 1);
}

TEST_CASE("Dropped glTF becomes a valid 3D node composition clip") {
    CHECK(isGltfAssetPath("model.glb"));
    CHECK(isGltfAssetPath("C:/Assets/Hero.GLTF"));
    CHECK_FALSE(isGltfAssetPath("video.mp4"));
    CHECK_FALSE(isGltfAssetPath("glb"));

    const Clip clip = makeGltf3DClip("C:/Assets/Hero.glb", 1920, 1080, 128.0f);
    CHECK(clip.name == "Hero");
    CHECK(clip.source.value("id", std::string()) == "rona_nodes");
    CHECK(clip.source.value("label", std::string()) == "glTF 3D");
    const json& settings = clip.source.at("settings");
    CHECK(settings["width"] == 1920);
    CHECK(settings["height"] == 1080);
    CHECK(settings["bpm"] == 128.0f);
    NodeGraph graph = NodeGraph::fromJson(settings.at("graph"));

    auto hasNode = [&](const std::string& type) {
        return std::any_of(graph.nodes.begin(), graph.nodes.end(),
                           [&](const NodeGraphNode& n) { return n.type == type; });
    };
    CHECK(hasNode("gltf_mesh"));
    CHECK(hasNode("geo3d"));
    CHECK(hasNode("camera3d"));
    CHECK(hasNode("light3d"));
    CHECK(hasNode("render3d"));
    CHECK(hasNode("transform"));
    CHECK(hasNode("output"));
    const NodeGraphNode* gltf = nullptr;
    const NodeGraphNode* transform = nullptr;
    const NodeGraphNode* geo = nullptr;
    const NodeGraphNode* render3d = nullptr;
    for (const NodeGraphNode& node : graph.nodes) {
        if (node.type == "gltf_mesh") gltf = &node;
        if (node.type == "transform") transform = &node;
        if (node.type == "geo3d") geo = &node;
        if (node.type == "render3d") render3d = &node;
    }
    REQUIRE(gltf != nullptr);
    REQUIRE(transform != nullptr);
    REQUIRE(geo != nullptr);
    REQUIRE(render3d != nullptr);
    CHECK(gltf->params.value("path", std::string()) == "C:/Assets/Hero.glb");
    CHECK(transform->data.value("clip_transform", false));
    // Dropped glTF clips default to a transparent background (composite over layers).
    CHECK(render3d->params.value("clear_alpha", 1.0f) == 0.0f);
    CHECK(render3d->params.value("clear_color", std::string()) == "#000000");
    CHECK_FALSE(render3d->params.value("environment_background", true));
    // The 3D object transform (location / rotation / scale) is published as clip-panel
    // sliders via exposed graph pins.
    auto exposedOnNode = [&](uint32_t nodeId, const char* key) {
        return std::any_of(graph.exposed.begin(), graph.exposed.end(),
                           [&](const NodeGraphExposed& exp) {
                               return exp.node == nodeId && exp.key == key;
                           });
    };
    for (const char* key : {"pos_x", "pos_y", "pos_z", "rot_x", "rot_y", "rot_z", "scale",
                            "scale_x", "scale_y", "scale_z"})
        CHECK(exposedOnNode(geo->id, key));

    auto connected = [&](const std::string& fromType, const char* fromPort,
                         const std::string& toType, const char* toPort) {
        const NodeGraphNode* from = nullptr;
        const NodeGraphNode* to = nullptr;
        for (const NodeGraphNode& node : graph.nodes) {
            if (node.type == fromType) from = &node;
            if (node.type == toType) to = &node;
        }
        if (!from || !to) return false;
        for (const NodeGraphCable& cable : graph.cables)
            if (cable.from == from->id && cable.from_port == fromPort && cable.to == to->id &&
                cable.to_port == toPort)
                return true;
        return false;
    };
    CHECK(connected("gltf_mesh", "out", "geo3d", "mesh"));
    CHECK(connected("gltf_mesh", "material", "geo3d", "material"));
    CHECK(connected("geo3d", "out", "render3d", "geo1"));
    CHECK(connected("camera3d", "out", "render3d", "camera"));
    CHECK(connected("render3d", "out", "transform", "in"));
    CHECK(connected("transform", "out", "output", "in"));

    CompiledGraph compiled;
    std::string error;
    CHECK(compileNodeGraph(graph, compiled, &error));
    CHECK(error.empty());

    // Default transform pins are exposed for Clip > Parameters.
    bool hasTransformPin = false;
    for (const NodeGraphExposed& exposed : graph.exposed)
        if (exposed.node == transform->id && exposed.key == "pos_x") hasTransformPin = true;
    CHECK(hasTransformPin);
}

TEST_CASE("ClipIndex counts Timeline placement refs and pool clips for guards") {
    Composition comp = Composition::create_default();
    comp.layers.resize(1);
    ensureLayerIds(comp);
    Clip a;
    a.id = 40;
    a.name = "Timeline clip";
    comp.layers[0].clips[0] = a;
    comp.clips[40] = a; // pool definition not required to be in grid
    Clip pooledOnly;
    pooledOnly.id = 77;
    pooledOnly.name = "Pool only";
    comp.clips[77] = pooledOnly;
    comp.timeline.placements.push_back(
        Placement{9, 40, comp.layers[0].id, 0, 1920, 0, false, "A"});
    comp.timeline.placements.push_back(
        Placement{10, 40, comp.layers[0].id, 1920, 1920, 0, false, "B"});
    comp.next_id = 100;

    ClipIndex index(comp);
    CHECK(index.findClipById(77) != nullptr);
    CHECK(index.findClipById(77)->name == "Pool only");
    CHECK(index.referenceCount(40) == 3); // grid slot + 2 timeline placements
    CHECK(index.isReferenced(40));
    const auto refs = index.collectClipRefs();
    CHECK(refs.size() == 3);
    int timelineRefs = 0;
    for (const ClipRef& ref : refs)
        if (ref.inTimeline()) {
            ++timelineRefs;
            CHECK(ref.layerId == comp.layers[0].id);
            CHECK(ref.deckIndex == -1);
            CHECK(ref.slot == -1);
        }
    CHECK(timelineRefs == 2);

    ClipRef gridRef;
    gridRef.clipId = 40;
    gridRef.layerId = comp.layers[0].id;
    gridRef.layerIndex = 0;
    gridRef.slot = 0;
    CHECK_FALSE(index.canDeleteReference(gridRef)); // still referenced by Timeline

    // Clearing both Timeline placements releases the grid reference.
    comp.timeline.placements.clear();
    ClipIndex after = ClipIndex(comp);
    CHECK(after.canDeleteReference(gridRef));
    CHECK_FALSE(after.isReferenced(77)); // pool-only definition is not a placement ref
    CHECK(after.uniqueClipId(77) != 77); // but its id is never reused
    CHECK(after.uniqueClipId(40) == 100);
}

TEST_CASE("ensureLayerIds reassigns duplicate layer ids") {
    Composition comp = Composition::create_default();
    comp.layers.resize(3);
    comp.layers[0].id = 4;
    comp.layers[1].id = 4; // corrupt duplicate from a hand-edited/merged project
    comp.layers[2].id = 0;
    CHECK(ensureLayerIds(comp) == 2);
    CHECK(comp.layers[0].id == 4);
    CHECK(comp.layers[1].id != 4);
    CHECK(comp.layers[1].id != 0);
    CHECK(comp.layers[2].id != 0);
    CHECK(comp.layers[1].id != comp.layers[2].id);
    CHECK(ensureLayerIds(comp) == 0); // idempotent afterwards

    // Timeline placement ids still resolve to the first layer that owned id 4.
    Clip clip;
    clip.id = 9;
    comp.layers[0].clips[0] = clip;
    comp.clips[9] = clip;
    comp.timeline.placements = {Placement{1, 9, 4, 0, 1920, 0, false, "A"}};
    std::string error;
    CHECK(validateTimeline(comp.timeline, comp, &error));
    CHECK(timelineSnapshot(comp, 0).active.size() == 1);
}

TEST_CASE("Composition v3 load keeps repaired grid clip ids unique against the pool") {
    Composition comp = Composition::create_default();
    comp.layers.resize(1);
    Clip pooled;
    pooled.id = 1;
    pooled.name = "Pool only";
    Clip grid;
    grid.id = 0; // missing id that must not be repaired to pool id 1
    grid.name = "Grid clip";
    comp.layers[0].clips[0] = grid;

    json doc = json::object();
    doc["next_id"] = 1;
    doc["layers"] = comp.layers;
    doc["clips"] = json::object({{"1", pooled}});
    const Composition loaded = doc.get<Composition>();
    REQUIRE(loaded.layers[0].clips[0].has_value());
    const uint64_t gridId = loaded.layers[0].clips[0]->id;
    CHECK(gridId != 0);
    CHECK(gridId != 1);
    CHECK(loaded.clips.count(1) == 1);
    CHECK(loaded.clips.at(1).name == "Pool only");
    CHECK(loaded.clips.count(gridId) == 0);
    CHECK(loaded.next_id > gridId);
    CHECK(loaded.next_id > 1);

    Composition withPool = loaded;
    buildClipPool(withPool);
    CHECK(withPool.clips.at(1).name == "Pool only");
    CHECK(withPool.clips.count(gridId) == 1);
    CHECK(withPool.clips.at(gridId).name == "Grid clip");
}

TEST_CASE("TimelinePlayer releases overrides on all layers at the same boundary") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    const uint64_t layerB = comp.layers[1].id;
    Timeline timeline;
    timeline.placements = {
        Placement{1, 10, layerA, 0, 3840, 0, false, "A1"},
        Placement{2, 20, layerB, 0, 3840, 0, false, "B1"},
        Placement{3, 30, layerA, 3840, 1920, 0, false, "A2"},
        Placement{4, 40, layerB, 3840, 1920, 0, false, "B2"},
    };
    comp.timeline = timeline;
    TimelinePlayer player(comp);
    player.seek(0);
    player.overrideLayer(layerA);
    player.overrideLayer(layerB);
    CHECK(player.isLayerOverridden(layerA));
    CHECK(player.isLayerOverridden(layerB));
    const auto events = player.advanceTo(3840);
    CHECK_FALSE(player.isLayerOverridden(layerA));
    CHECK_FALSE(player.isLayerOverridden(layerB));
    bool stopA = false, stopB = false, startA = false, startB = false;
    for (const TimelinePlaybackEvent& ev : events) {
        if (ev.kind == TimelinePlaybackEvent::Kind::Stopped && ev.placementId == 1) stopA = true;
        if (ev.kind == TimelinePlaybackEvent::Kind::Stopped && ev.placementId == 2) stopB = true;
        if (ev.kind == TimelinePlaybackEvent::Kind::Started && ev.placementId == 3) startA = true;
        if (ev.kind == TimelinePlaybackEvent::Kind::Started && ev.placementId == 4) startB = true;
    }
    CHECK(stopA);
    CHECK(stopB);
    CHECK(startA);
    CHECK(startB);
    CHECK(player.isActive(3));
    CHECK(player.isActive(4));
}

TEST_CASE("SongClock advances ticks sample-accurately with seek, tempo and loop") {
    SongClock clock(1920, 120.0, 48000);
    CHECK(clock.ppq() == 1920);
    CHECK(clock.ticksPerFrame() == Catch::Approx(0.08));
    clock.play();
    CHECK(clock.advanceFrames(48000) == 3840); // 1 s @ 120 BPM = 2 beats
    CHECK(clock.ticks() == Catch::Approx(3840.0));
    CHECK(clock.beat() == Catch::Approx(2.0));
    CHECK(clock.seconds() == Catch::Approx(1.0));
    clock.pause();
    CHECK(clock.advanceFrames(48000) == 3840); // paused: no movement
    clock.seekBeat(1.5);
    CHECK(clock.tick() == 2880);
    CHECK(clock.ticksToSeconds(2880) == Catch::Approx(0.75));
    CHECK(clock.ticksToBeats(1920) == Catch::Approx(1.0));

    // Tempo change: 0.5 s @ 240 BPM = 2 beats = 3840 ticks.
    clock.setBpm(240.0);
    clock.seekTick(0);
    clock.play();
    CHECK(clock.advanceFrames(24000) == 3840);
    CHECK(clock.beat() == Catch::Approx(2.0));

    // Loop region [0, 3840): 1 s + 1200 frames (96 ticks) wraps to tick 96.
    clock.setBpm(120.0);
    clock.setLoop(TimelineLoop{true, 0, 3840});
    clock.seekTick(0);
    int wrapped = 0;
    clock.play();
    CHECK(clock.advanceFrames(48000 + 1200, &wrapped) == 96);
    CHECK(wrapped == 1);
    CHECK(clock.ticks() == Catch::Approx(96.0).margin(1e-6));

    // Sample-local boundary offset: tick 20 at 0.08 ticks/frame -> frame 250.
    CHECK(firstBoundaryOffsetFrames(0.0, 512, 0.08, 20) == 250);
    CHECK(firstBoundaryOffsetFrames(0.0, 512, 0.08, 0) == -1);
    CHECK(firstBoundaryOffsetFrames(0.0, 512, 0.08, 41) == -1); // 40.96 ticks in 512 frames
    CHECK(firstBoundaryOffsetFrames(0.0, 512, 0.08, 40) == 500);
}

TEST_CASE("TimelinePlayer emits deterministic placement boundary events") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    const uint64_t layerB = comp.layers[1].id;
    Timeline timeline;
    timeline.placements = {
        Placement{1, 10, layerA, 0, 3840, 0, false, "A"},
        Placement{2, 20, layerB, 1920, 1920, 0, false, "B"},
        Placement{3, 30, layerA, 3840, 1920, 0, false, "A2"},
    };
    comp.timeline = timeline;
    TimelinePlayer player(comp);
    auto ev = player.seek(0);
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].kind == TimelinePlaybackEvent::Kind::Started);
    CHECK(ev[0].placementId == 1);
    CHECK(ev[0].tick == 0);
    CHECK(player.isActive(1));
    CHECK_FALSE(player.isActive(2));
    CHECK(player.snapshot().active.size() == 1);

    CHECK(player.advanceTo(1919).empty());
    ev = player.advanceTo(1920);
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].kind == TimelinePlaybackEvent::Kind::Started);
    CHECK(ev[0].placementId == 2);
    CHECK(player.snapshot().active.size() == 2);

    ev = player.advanceTo(3840);
    REQUIRE(ev.size() == 3);
    int stopped = 0, started = 0;
    for (const auto& e : ev) {
        if (e.kind == TimelinePlaybackEvent::Kind::Stopped) {
            ++stopped;
            CHECK(e.tick == 3840);
            CHECK((e.placementId == 1 || e.placementId == 2));
        } else if (e.kind == TimelinePlaybackEvent::Kind::Started) {
            ++started;
            CHECK(e.placementId == 3);
            CHECK(e.tick == 3840);
        }
    }
    CHECK(stopped == 2);
    CHECK(started == 1);
    CHECK(player.isActive(3));
    CHECK_FALSE(player.isActive(1));
    CHECK(player.advanceTo(5760).size() == 1); // p3 ends
    CHECK(player.activePlacementIds().empty());
}

TEST_CASE("TimelinePlayer loops, overrides layers and reports wrap events") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    const uint64_t layerB = comp.layers[1].id;
    Timeline timeline;
    timeline.loop = TimelineLoop{true, 0, 3840};
    timeline.placements = {
        Placement{1, 10, layerA, 0, 3840, 0, false, "A"},
        Placement{2, 20, layerB, 1920, 1920, 0, false, "B"},
        Placement{3, 30, layerA, 3840, 1920, 0, false, "Outside loop start"},
    };
    comp.timeline = timeline;
    TimelinePlayer player(comp);
    auto ev = player.seek(0);
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].placementId == 1);

    // Advancing past loop end wraps to 5000 - 3840 = 1160 ticks. p3 starts at loop end and
    // must not fire; p1 restarts at the wrapped loop start, p2 (starts 1920) is not active.
    ev = player.advanceTo(5000);
    CHECK(player.tick() == 1160);
    int looped = 0;
    for (const auto& e : ev) {
        if (e.kind == TimelinePlaybackEvent::Kind::Looped) {
            ++looped;
            CHECK(e.tick == 0);
        }
        CHECK(e.placementId != 3);
    }
    CHECK(looped == 1);
    CHECK(player.isActive(1));
    CHECK_FALSE(player.isActive(2));
    CHECK(player.snapshot().songTick == 1160);
    REQUIRE(player.snapshot().active.size() == 1);
    CHECK(player.snapshot().active[0].localTick == 1160);

    // Session override suppresses Timeline events for layerA until its next boundary.
    TimelinePlayer overridePlayer(comp);
    overridePlayer.setLoop(TimelineLoop{});
    overridePlayer.seek(0);
    overridePlayer.overrideLayer(layerA);
    ev = overridePlayer.advanceTo(1920);
    REQUIRE(ev.size() == 1);
    CHECK(ev[0].kind == TimelinePlaybackEvent::Kind::Started);
    CHECK(ev[0].placementId == 2);
    CHECK(ev[0].tick == 1920);
    // Boundary at 3840 on layerA releases the override: p1 stops and p3 starts there.
    ev = overridePlayer.advanceTo(3840);
    bool releasedStop = false, releasedStart = false;
    for (const auto& e : ev) {
        if (e.placementId == 1 && e.kind == TimelinePlaybackEvent::Kind::Stopped) {
            releasedStop = true;
            CHECK(e.tick == 3840);
        }
        if (e.placementId == 3 && e.kind == TimelinePlaybackEvent::Kind::Started) {
            releasedStart = true;
            CHECK(e.tick == 3840);
        }
        CHECK(e.placementId != 4);
    }
    CHECK(releasedStop);
    CHECK(releasedStart);
    CHECK_FALSE(overridePlayer.isLayerOverridden(layerA));
}

TEST_CASE("Timeline M4 edit commands: move, trim, split, duplicate, nudge, delete") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    const uint64_t layerB = comp.layers[1].id;
    Clip clip;
    clip.id = 10;
    clip.name = "Loopable";
    comp.clips[10] = clip;
    Timeline timeline;
    timeline.placements = {
        Placement{1, 10, layerA, 0, 3840, 0, true, "A"},
        Placement{2, 10, layerB, 7680, 3840, 0, false, "B"},
    };
    Placement& p1 = timeline.placements[0];
    CHECK(timelineSnapTick(2000, 1920) == 1920);
    CHECK(timelineSnapTick(3000, 1920) == 3840);

    // Move to layerB at an overlapping start is rejected; a free snapped start succeeds.
    TimelineEditResult r = timelineMovePlacement(timeline, comp, 1, layerB, 7680, 1920);
    CHECK_FALSE(r.ok);
    r = timelineMovePlacement(timeline, comp, 1, layerB, 2000, 1920);
    CHECK(r.ok);
    CHECK(timeline.placements[0].id == 1);
    CHECK(timeline.placements[0].layerId == layerB);
    CHECK(timeline.placements[0].startTick == 1920); // snapped
    // Move back to layerA at 0.
    CHECK(timelineMovePlacement(timeline, comp, 1, layerA, 0).ok);

    // Trim head +480: start=480, offset=480, length=3360.
    r = timelineTrimPlacementStart(timeline, comp, 1, 480);
    CHECK(r.ok);
    CHECK(timeline.placements[0].startTick == 480);
    CHECK(timeline.placements[0].offsetTick == 480);
    CHECK(timeline.placements[0].lengthTicks == 3360);
    // Extending the head back to 0 consumes the offset (allowed) and restores full length;
    // a negative start is rejected, then trim to +480 again.
    CHECK(timelineTrimPlacementStart(timeline, comp, 1, 0).ok);
    CHECK(timeline.placements[0].offsetTick == 0);
    CHECK(timeline.placements[0].lengthTicks == 3840);
    CHECK_FALSE(timelineTrimPlacementStart(timeline, comp, 1, -1).ok);
    CHECK(timelineTrimPlacementStart(timeline, comp, 1, 480).ok);
    // Trim tail to 2880 -> length 2400 (start 480).
    CHECK(timelineTrimPlacementEnd(timeline, comp, 1, 2880).ok);
    CHECK(timeline.placements[0].lengthTicks == 2400);
    CHECK_FALSE(timelineTrimPlacementEnd(timeline, comp, 1, 480).ok); // end == start

    // Split at 1920: left [480,1920) len 1440 offset 480; right [1920,2880) len 960 offset 480+1440=1920.
    r = timelineSplitPlacement(timeline, comp, 1, 1920);
    REQUIRE(r.ok);
    CHECK(r.newPlacementId != 0);
    CHECK(r.newPlacementId != 1);
    CHECK(r.newPlacementId != 2);
    REQUIRE(timeline.placements.size() == 3);
    const Placement* left = nullptr;
    const Placement* right = nullptr;
    for (const Placement& p : timeline.placements) {
        if (p.id == 1) left = &p;
        if (p.id == r.newPlacementId) right = &p;
    }
    REQUIRE(left);
    REQUIRE(right);
    CHECK(left->startTick == 480);
    CHECK(left->lengthTicks == 1440);
    CHECK(left->offsetTick == 480);
    CHECK(right->startTick == 1920);
    CHECK(right->lengthTicks == 960);
    CHECK(right->offsetTick == 1920);
    CHECK(right->clipId == 10);
    // Split outside the placement is rejected.
    CHECK_FALSE(timelineSplitPlacement(timeline, comp, 1, 100).ok);

    // Duplicate on layerA at a free slot; overlap rejected.
    r = timelineDuplicatePlacement(timeline, comp, 1, 5760, 1920, layerA);
    REQUIRE(r.ok);
    CHECK(r.newPlacementId != 0);
    const uint64_t dupId = r.newPlacementId;
    CHECK_FALSE(timelineDuplicatePlacement(timeline, comp, 1, 5760, 1920, layerA).ok);

    // Nudge right by 100 then snap to 1 beat: 5760+100=5860 -> 5760 (nearest beat).
    r = timelineNudgePlacement(timeline, comp, dupId, 100, 1920);
    CHECK(r.ok);
    for (const Placement& p : timeline.placements)
        if (p.id == dupId) CHECK(p.startTick == 5760);
    // Loop-extend without loopable source is rejected; with loopable source extends + sets loop.
    CHECK_FALSE(timelineLoopExtendPlacement(timeline, comp, 2, 13440, false).ok);
    CHECK(timelineLoopExtendPlacement(timeline, comp, 2, 13440, true).ok);
    for (const Placement& p : timeline.placements)
        if (p.id == 2) {
            CHECK(p.lengthTicks == 13440 - 7680);
            CHECK(p.loop);
        }

    // Delete removes only the placement; other placements and pool clip remain.
    CHECK(timelineDeletePlacement(timeline, dupId));
    CHECK_FALSE(timelineDeletePlacement(timeline, dupId));
    CHECK(timeline.placements.size() == 3);
    CHECK(comp.clips.count(10) == 1);
    // Resulting timeline still validates.
    std::string error;
    CHECK(validateTimeline(timeline, comp, &error));
}

TEST_CASE("Timeline batch placement edits move multi-selection atomically") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    Clip clip;
    clip.id = 10;
    comp.clips[10] = clip;
    Timeline timeline;
    timeline.placements = {
        Placement{1, 10, layerA, 0, 3840, 0, true, "A1"},
        Placement{2, 10, layerA, 3840, 3840, 0, true, "A2"},
    };
    // Move both adjacent placements right by one beat in one atomic edit (no transient overlap).
    std::vector<Placement> edited = timeline.placements;
    for (Placement& p : edited) p.startTick += 1920;
    TimelineEditResult r = timelineApplyPlacementEdits(timeline, comp, edited);
    REQUIRE(r.ok);
    CHECK(timeline.placements[0].startTick == 1920);
    CHECK(timeline.placements[1].startTick == 5760);
    std::string error;
    CHECK(validateTimeline(timeline, comp, &error));
    // An overlapping batch is rejected and leaves the timeline unchanged.
    std::vector<Placement> overlapping = timeline.placements;
    overlapping[0].startTick = 5760;
    overlapping[1].startTick = 5760;
    r = timelineApplyPlacementEdits(timeline, comp, overlapping);
    CHECK_FALSE(r.ok);
    CHECK(timeline.placements[0].startTick == 1920);
    CHECK(timeline.placements[1].startTick == 5760);
    // Negative start and unknown ids are rejected atomically.
    std::vector<Placement> negative = timeline.placements;
    negative[0].startTick = -1920;
    CHECK_FALSE(timelineApplyPlacementEdits(timeline, comp, negative).ok);
    std::vector<Placement> unknown = {Placement{99, 10, layerA, 0, 1920, 0, false, ""}};
    CHECK_FALSE(timelineApplyPlacementEdits(timeline, comp, unknown).ok);
    CHECK(timeline.placements.size() == 2);
}

TEST_CASE("Timeline clip layer ownership and runtime plan capabilities") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    const uint64_t layerB = comp.layers[1].id;

    Clip media;
    media.id = 10;
    media.name = "Video Clip";
    media.source = {{"id", "rona_media"}, {"path", "C:/tmp/clip.mp4"}};
    media.media_secs = 5.0;
    comp.layers[0].clips.resize(1);
    comp.layers[0].clips[0] = media;
    comp.clips[10] = media;

    Clip midi;
    midi.id = 11;
    midi.name = "Midi Clip";
    midi.source = makePureMidiClipSource();
    midi.midi_clip.length_beats = 4.0f;
    midi.midi_clip.notes.push_back(MidiClipNote{60, 0.0, 1.0, 0.8f, 1.0f});
    comp.layers[1].clips.resize(1);
    comp.layers[1].clips[0] = midi;
    comp.clips[11] = midi;

    Clip poolOnly;
    poolOnly.id = 12;
    poolOnly.name = "Pool Only";
    poolOnly.source = {{"id", "plasma"}};
    comp.clips[12] = poolOnly;

    CHECK(clipAllowedOnLayer(comp, 10, layerA));
    CHECK_FALSE(clipAllowedOnLayer(comp, 10, layerB));
    CHECK(clipAllowedOnLayer(comp, 11, layerB));
    CHECK_FALSE(clipAllowedOnLayer(comp, 11, layerA));
    // Pool-only clips with no slot membership are not locked until assigned.
    CHECK(clipAllowedOnLayer(comp, 12, layerA));
    CHECK(clipAllowedOnLayer(comp, 12, layerB));

    Timeline timeline;
    timeline.placements = {
        Placement{1, 10, layerA, 0, 3840, 0, true, "A"},
        Placement{2, 11, layerB, 0, 3840, 0, true, "B"},
    };
    std::string error;
    CHECK(validateTimeline(timeline, comp, &error));
    timeline.placements.push_back(Placement{3, 10, layerB, 3840, 1920, 0, false, "Cross"});
    CHECK_FALSE(validateTimeline(timeline, comp, &error));
    CHECK(error.find("locked to another layer") != std::string::npos);

    const ClipRuntimePlan mediaPlan = compileClipRuntimePlan(comp, media);
    CHECK(mediaPlan.hasVisual);
    CHECK(mediaPlan.hasAudio);
    CHECK_FALSE(mediaPlan.hasMidi);
    CHECK(mediaPlan.previewAudioAsset == "C:/tmp/clip.mp4");
    CHECK(mediaPlan.durationSeconds == Catch::Approx(5.0));

    const ClipRuntimePlan midiPlan = compileClipRuntimePlan(comp, midi);
    CHECK(midiPlan.hasMidi);
    CHECK_FALSE(midiPlan.hasVisual);
    CHECK_FALSE(midiPlan.hasAudio);
    CHECK(clipPlanIsMidiOnly(midiPlan));

    const ClipRuntimePlan genPlan = compileClipRuntimePlan(comp, poolOnly);
    CHECK(genPlan.hasVisual);
    CHECK_FALSE(genPlan.hasMidi);
    CHECK_FALSE(clipPlanIsMidiOnly(genPlan));
}

TEST_CASE("ClipRuntimePlan compiles lane providers and preview capabilities") {
    Composition comp = Composition::create_default();
    comp.bpm = 120.0f;
    Clip media;
    media.id = 20;
    media.source = {{"id", "rona_media"}, {"path", "C:/tmp/clip.mp4"}};
    media.media_secs = 4.0;
    const ClipRuntimePlan mediaPlan = compileClipRuntimePlan(comp, media);
    REQUIRE(mediaPlan.lanes.size() == 2);
    CHECK((mediaPlan.lanes[0] == ClipLaneSpec{"visual", "media.video", "visual"}));
    CHECK((mediaPlan.lanes[1] == ClipLaneSpec{"audio.0", "media.audio", "audio"}));
    CHECK(clipPlanPreviewKind(mediaPlan) == ClipPreviewKind::Video);

    Clip midi;
    midi.id = 21;
    midi.source = makePureMidiClipSource();
    midi.midi_clip.length_beats = 4.0f;
    midi.midi_clip.notes.push_back(MidiClipNote{60, 0.0, 1.0, 0.8f, 1.0f});
    const ClipRuntimePlan midiPlan = compileClipRuntimePlan(comp, midi);
    REQUIRE(midiPlan.lanes.size() == 1);
    CHECK((midiPlan.lanes[0] == ClipLaneSpec{"midi", "midi.clip", "midi"}));
    CHECK(clipPlanPreviewKind(midiPlan) == ClipPreviewKind::Midi);

    Clip generator;
    generator.id = 22;
    generator.source = {{"id", "plasma"}};
    const ClipRuntimePlan genPlan = compileClipRuntimePlan(comp, generator);
    REQUIRE(genPlan.lanes.size() == 1);
    CHECK((genPlan.lanes[0] == ClipLaneSpec{"visual", "generic.visual", "visual"}));
    CHECK(clipPlanPreviewKind(genPlan) == ClipPreviewKind::Generator);
}

TEST_CASE("PlacementRuntimeService creates lanes once and seeks without retrigger") {
    Composition comp = Composition::create_default();
    comp.layers.resize(1);
    ensureLayerIds(comp);
    const uint64_t layerId = comp.layers[0].id;
    Clip media;
    media.id = 10;
    media.name = "Clip";
    media.source = {{"id", "rona_media"}, {"path", "C:/tmp/clip.mp4"}};
    media.media_secs = 5.0;
    comp.clips[10] = media;
    comp.timeline.placements = {Placement{1, 10, layerId, 0, 3840, 0, true, "A"}};

    TimelinePlayback playback;
    playback.configure(comp);
    PlacementRuntimeService service;
    ClipLaneRegistry registry;
    auto log = std::make_shared<std::vector<std::string>>();
    int created = 0;
    struct FakeLane : ClipLane {
        std::shared_ptr<std::vector<std::string>> log;
        std::string name;
        void start(const TransportContext& ctx) override {
            log->push_back(name + ".start:" + std::to_string(ctx.seekSerial));
        }
        void seek(const TransportContext& ctx) override {
            log->push_back(name + ".seek:" + std::to_string(ctx.seekSerial));
        }
        void stop() override { log->push_back(name + ".stop"); }
    };
    auto makeFactory = [&](const std::string& name) {
        return [&, name](const ClipRuntimePlan&, uint64_t) -> std::unique_ptr<ClipLane> {
            created++;
            auto lane = std::make_unique<FakeLane>();
            lane->log = log;
            lane->name = name;
            return lane;
        };
    };
    CHECK(registry.registerProvider("media.video", makeFactory("video")));
    CHECK(registry.registerProvider("media.audio", makeFactory("audio")));
    CHECK_FALSE(registry.registerProvider("", makeFactory("bad")));
    CHECK(registry.hasProvider("media.video"));
    CHECK((registry.providers() ==
           std::vector<std::string>{"media.audio", "media.video"}));

    const auto started = playback.play();
    REQUIRE_FALSE(started.empty());
    auto changes = service.apply(comp, started, PlaybackTick::fromPlayback(playback), &registry);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].kind == PlacementRuntimeChange::Kind::Started);
    CHECK(changes[0].placementId == 1);
    CHECK(changes[0].layerIndex == 0);
    CHECK(changes[0].instanceKey == placementInstanceKey(1));
    CHECK(changes[0].seekSerial == 0);
    CHECK(changes[0].plan.lanes.size() == 2);
    CHECK(changes[0].context.playing);
    CHECK(service.activeCount() == 1);
    CHECK(service.activePlacementId(layerId) == 1);
    {
        TransportContext ctx;
        REQUIRE(service.activeContext(layerId, ctx));
        CHECK(ctx.placementId == 1);
        CHECK(ctx.clipTick == 0);
        CHECK(ctx.seekSerial == 0);
        CHECK(ctx.placementLoop);
    }
    CHECK(created == 2);
    CHECK(log->size() == 2);
    CHECK((*log)[0] == "video.start:0");
    CHECK((*log)[1] == "audio.start:0");

    // Seek inside the same placement: Seeked only, same lanes, seekSerial bumped.
    const auto seekedEvents = playback.seek(1920);
    REQUIRE_FALSE(seekedEvents.empty());
    changes = service.apply(comp, seekedEvents, PlaybackTick::fromPlayback(playback), &registry);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].kind == PlacementRuntimeChange::Kind::Seeked);
    CHECK(changes[0].seekSerial == 1);
    CHECK(changes[0].placementClipStartTick == 1920);
    CHECK(changes[0].context.clipSeconds == Catch::Approx(0.5));
    {
        TransportContext ctx;
        REQUIRE(service.activeContext(layerId, ctx));
        CHECK(ctx.clipTick == 1920);
        CHECK(ctx.seekSerial == 1);
        CHECK(ctx.clipSeconds == Catch::Approx(0.5));
    }
    CHECK(created == 2);
    REQUIRE(log->size() == 4);
    CHECK((*log)[2] == "video.seek:1");
    CHECK((*log)[3] == "audio.seek:1");

    // Leave placement: Stopped calls lane.stop and releases state.
    const auto stoppedEvents = playback.seek(5000);
    changes = service.apply(comp, stoppedEvents, PlaybackTick::fromPlayback(playback), &registry);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].kind == PlacementRuntimeChange::Kind::Stopped);
    CHECK(service.activeCount() == 0);
    {
        TransportContext ctx;
        CHECK_FALSE(service.activeContext(layerId, ctx));
    }
    CHECK((*log)[4] == "video.stop");
    CHECK((*log)[5] == "audio.stop");

    // Re-enter creates fresh lanes; overridden layers ignore Started events.
    const auto reenter = playback.seek(0);
    changes = service.apply(comp, reenter, PlaybackTick::fromPlayback(playback), &registry,
                            [](uint64_t) { return true; });
    CHECK(changes.empty());
    CHECK(service.activeCount() == 0);
    CHECK(created == 2);
    changes = service.apply(comp, reenter, PlaybackTick::fromPlayback(playback), &registry);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].kind == PlacementRuntimeChange::Kind::Started);
    CHECK(created == 4);
    // Session takeover releases active lanes for that layer.
    service.releaseLayer(layerId);
    CHECK(service.activeCount() == 0);
    CHECK(log->back() == "audio.stop");
    CHECK_FALSE(service.hasActivePlacement(layerId));

    // Looped bookkeeping event maps to a generic change.
    TimelinePlaybackEvent loopEvent;
    loopEvent.kind = TimelinePlaybackEvent::Kind::Looped;
    loopEvent.tick = 1920;
    changes = service.apply(comp, {loopEvent}, PlaybackTick::fromPlayback(playback));
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].kind == PlacementRuntimeChange::Kind::Looped);
    service.reset();
}

TEST_CASE("PlacementRuntimeService feeds midi.clip lanes placement-local beats") {
    Composition comp = Composition::create_default();
    comp.layers.resize(1);
    ensureLayerIds(comp);
    const uint64_t layerId = comp.layers[0].id;
    Clip midi;
    midi.id = 30;
    midi.name = "Midi Timeline";
    midi.source = makePureMidiClipSource();
    midi.midi_clip.length_beats = 4.0f;
    midi.midi_clip.notes.push_back(MidiClipNote{60, 0.0, 1.0, 0.8f, 1.0f});
    comp.clips[30] = midi;
    comp.timeline.placements = {Placement{7, 30, layerId, 1920, 3840, 1920, false, "M"}};

    PlacementRuntimeService service;
    ClipLaneRegistry registry;
    std::vector<double> beats;
    int starts = 0;
    int seeks = 0;
    struct RecordingLane : ClipLane {
        std::vector<double>* beats = nullptr;
        int* starts = nullptr;
        int* seeks = nullptr;
        void start(const TransportContext& ctx) override {
            (*starts)++;
            beats->push_back(ctx.localBeat);
        }
        void seek(const TransportContext& ctx) override {
            (*seeks)++;
            beats->push_back(ctx.localBeat);
        }
    };
    CHECK(registry.registerProvider(
        "midi.clip", [&](const ClipRuntimePlan& plan, uint64_t) -> std::unique_ptr<ClipLane> {
            CHECK(plan.hasMidi);
            CHECK_FALSE(plan.hasAudio);
            auto lane = std::make_unique<RecordingLane>();
            lane->beats = &beats;
            lane->starts = &starts;
            lane->seeks = &seeks;
            return lane;
        }));

    TimelinePlayback playback;
    playback.configure(comp);
    auto events = playback.seek(1920);
    REQUIRE_FALSE(events.empty());
    auto changes = service.apply(comp, events, PlaybackTick::fromPlayback(playback), &registry);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].kind == PlacementRuntimeChange::Kind::Started);
    CHECK(changes[0].plan.lanes.size() == 1);
    CHECK(changes[0].plan.lanes[0].provider == "midi.clip");
    CHECK(starts == 1);
    CHECK(seeks == 0);
    REQUIRE(beats.size() == 1);
    CHECK(beats[0] == Catch::Approx(1.0));

    events = playback.seek(3840);
    REQUIRE_FALSE(events.empty());
    changes = service.apply(comp, events, PlaybackTick::fromPlayback(playback), &registry);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].kind == PlacementRuntimeChange::Kind::Seeked);
    CHECK(starts == 1);
    CHECK(seeks == 1);
    REQUIRE(beats.size() == 2);
    CHECK(beats[1] == Catch::Approx(2.0));
    service.reset();
}

TEST_CASE("TimelineCommandRegistry validates typed params and dispatches") {
    TimelineCommandRegistry registry;
    TimelineCommandSpec invalid;
    CHECK_FALSE(registry.registerCommand(invalid));
    invalid.id = "no.handler";
    CHECK_FALSE(registry.registerCommand(invalid));

    TimelineCommandSpec seek;
    seek.id = "timeline.transport.seek";
    seek.label = "Seek";
    seek.category = "transport";
    seek.params = {
        {"tick", TimelineCommandParamType::Tick, true, "tick"},
        {"armed", TimelineCommandParamType::Bool, false, "arm"}};
    int calls = 0;
    int64_t lastTick = -1;
    seek.handler = [&](const json& params) {
        calls++;
        lastTick = params.value("tick", int64_t(0));
        TimelineCommandResult result;
        result.ok = true;
        result.data = {{"tick", lastTick}};
        return result;
    };
    CHECK(registry.registerCommand(seek));
    CHECK_FALSE(registry.registerCommand(seek));
    CHECK(registry.has(seek.id));
    CHECK(registry.find(seek.id) != nullptr);
    CHECK((registry.ids() == std::vector<std::string>{seek.id}));

    TimelineCommandResult result = registry.execute(seek.id, json{{"tick", 3840}});
    CHECK(result.ok);
    CHECK(calls == 1);
    CHECK(lastTick == 3840);
    CHECK(result.data.value("tick", 0) == 3840);

    result = registry.execute(seek.id, json::object());
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("missing required") != std::string::npos);
    CHECK(calls == 1);
    result = registry.execute(seek.id, json{{"tick", "bad"}});
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("invalid type") != std::string::npos);
    result = registry.execute(seek.id, json{{"tick", 1}, {"armed", "yes"}});
    CHECK_FALSE(result.ok);
    result = registry.execute("unknown.command");
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("unknown") != std::string::npos);

    TimelineCommandSpec boom;
    boom.id = "boom";
    boom.handler = [](const json&) -> TimelineCommandResult {
        throw std::runtime_error("kapow");
    };
    CHECK(registry.registerCommand(boom));
    result = registry.execute("boom");
    CHECK_FALSE(result.ok);
    CHECK(result.error.find("kapow") != std::string::npos);

    const json catalog = registry.describe();
    REQUIRE(catalog.is_array());
    CHECK(catalog.size() == 2);
    CHECK(catalog[0]["id"] == seek.id);
    CHECK(catalog[0]["params"][0]["name"] == "tick");
    CHECK(catalog[0]["params"][0]["type"] == "tick");
    CHECK(catalog[0]["params"][0]["required"] == true);

    // Replace allows hot re-registration (e.g. Node Editor/MCP plugin modules).
    TimelineCommandSpec replacement = seek;
    int replacedCalls = 0;
    replacement.handler = [&](const json&) -> TimelineCommandResult {
        replacedCalls++;
        TimelineCommandResult r;
        r.ok = true;
        return r;
    };
    CHECK_FALSE(registry.registerCommand(replacement));
    CHECK(registry.registerCommand(replacement, true));
    CHECK(registry.execute(seek.id, json{{"tick", 1}}).ok);
    CHECK(replacedCalls == 1);
    CHECK(registry.unregisterCommand("boom"));
    CHECK_FALSE(registry.unregisterCommand("boom"));
}

TEST_CASE("Transport arbiter guards Session triggers in Timeline Armed focus") {
    TransportArbiter arbiter;
    arbiter.configure({10, 20});
    // Session Live: normal trigger works and Timeline-owned layer becomes override.
    CHECK(arbiter.canSessionLaunch(10, false));
    arbiter.noteTimelineStarted(10);
    CHECK(arbiter.owner(10) == LayerOwner::Timeline);
    CHECK(arbiter.noteSessionLaunch(10, false));
    CHECK(arbiter.owner(10) == LayerOwner::SessionOverride);
    // Override survives Timeline stop (Session still owns the manual clip).
    arbiter.noteTimelineStopped(10);
    CHECK(arbiter.owner(10) == LayerOwner::SessionOverride);
    // Explicit seek clears override bookkeeping.
    arbiter.noteTimelineSeek();
    CHECK(arbiter.owner(10) == LayerOwner::SessionLive);

    // Timeline Armed: normal Session trigger blocked, explicit override allowed.
    arbiter.setFocus(TransportFocus::TimelineArmed);
    CHECK(arbiter.timelineArmed());
    arbiter.noteTimelineStarted(10);
    CHECK_FALSE(arbiter.canSessionLaunch(10, false));
    CHECK_FALSE(arbiter.noteSessionLaunch(10, false));
    CHECK(arbiter.owner(10) == LayerOwner::Timeline);
    CHECK(arbiter.canSessionLaunch(10, true));
    CHECK(arbiter.noteSessionLaunch(10, true));
    CHECK(arbiter.owner(10) == LayerOwner::SessionOverride);
    CHECK_FALSE(arbiter.canLaunchColumn(false));
    CHECK(arbiter.canLaunchColumn(true));
    // Locked layers reject even explicit override; Timeline still owns them.
    arbiter.setLocked(20, true);
    CHECK(arbiter.isLocked(20));
    CHECK_FALSE(arbiter.canSessionLaunch(20, true));
    CHECK_FALSE(arbiter.noteSessionLaunch(20, true));
    // Editing while timeline playing is blocked.
    CHECK_FALSE(arbiter.canEditTimeline(true));
    CHECK(arbiter.canEditTimeline(false));
    // Stop All Layers clears Timeline/SessionOverride ownership but preserves locks.
    arbiter.resetOverrides();
    CHECK(arbiter.owner(10) == LayerOwner::SessionLive);
    CHECK(arbiter.owner(20) == LayerOwner::Locked);
    // Legacy layers without ids must not fail Session triggers while focus allows them.
    arbiter.setFocus(TransportFocus::SessionLive);
    CHECK(arbiter.noteSessionLaunch(0, false));
    arbiter.setFocus(TransportFocus::TimelineArmed);
    CHECK_FALSE(arbiter.noteSessionLaunch(0, false));
    CHECK(arbiter.noteSessionLaunch(0, true));
    arbiter.setFocus(TransportFocus::SessionLive);
    CHECK(arbiter.canSessionLaunch(10, false));
}

TEST_CASE("TimelinePlayback transport: play, stop, seek, loop and Session override rules") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    const uint64_t layerB = comp.layers[1].id;
    Clip clip;
    clip.id = 10;
    clip.name = "Timeline Clip";
    comp.clips[10] = clip;
    comp.timeline.placements = {
        Placement{1, 10, layerA, 0, 3840, 0, true, "A1"},
        Placement{2, 10, layerA, 3840, 3840, 0, true, "A2"},
        Placement{3, 10, layerB, 7680, 3840, 0, false, "B1"},
    };
    TimelinePlayback playback;
    playback.configure(comp);
    CHECK_FALSE(playback.playing());
    CHECK(playback.tick() == 0);

    // Play seeds placements already active at tick 0 exactly once.
    auto events = playback.play();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == TimelinePlaybackEvent::Kind::Started);
    CHECK(events[0].placementId == 1);
    CHECK(events[0].tick == 0);
    CHECK(playback.playing());

    // Pause/resume must not re-emit Started for already-active placements.
    playback.pause();
    CHECK_FALSE(playback.playing());
    events = playback.play();
    CHECK(events.empty());
    CHECK(playback.playing());

    // Advancing to the boundary stops A1 and starts A2 on layerA.
    events = playback.advanceTicks(3840.0);
    bool stoppedA1 = false, startedA2 = false;
    for (const auto& e : events) {
        if (e.kind == TimelinePlaybackEvent::Kind::Stopped && e.placementId == 1) stoppedA1 = true;
        if (e.kind == TimelinePlaybackEvent::Kind::Started && e.placementId == 2) startedA2 = true;
    }
    CHECK(stoppedA1);
    CHECK(startedA2);
    CHECK(playback.tick() == 3840);

    // Manual Session launch on layerA overrides Timeline until the next boundary (7680):
    // A2 stops being driven, and at 7680 the override releases and B1 starts on layerB.
    playback.overrideLayer(layerA);
    CHECK(playback.isLayerOverridden(layerA));
    events = playback.advanceTicks(1920.0); // 3840 -> 5760, no layerA boundary
    CHECK(events.empty());
    events = playback.advanceTicks(1920.0); // -> 7680 boundary releases override
    bool startedB1 = false;
    for (const auto& e : events) {
        if (e.kind == TimelinePlaybackEvent::Kind::Stopped && e.placementId == 2) {
            CHECK(e.tick == 7680);
        }
        if (e.kind == TimelinePlaybackEvent::Kind::Started && e.placementId == 3) {
            startedB1 = true;
            CHECK(e.tick == 7680);
        }
    }
    CHECK(startedB1);
    CHECK_FALSE(playback.isLayerOverridden(layerA));

    // Explicit seek clears overrides and starts the placement active at the target tick.
    playback.overrideLayer(layerB);
    events = playback.seek(960);
    CHECK_FALSE(playback.isLayerOverridden(layerB));
    bool startedAtSeek = false, stoppedAfterSeek = false;
    for (const auto& e : events) {
        if (e.kind == TimelinePlaybackEvent::Kind::Started && e.placementId == 1) {
            startedAtSeek = true;
            CHECK(e.tick == 960);
        }
        if (e.kind == TimelinePlaybackEvent::Kind::Stopped && e.placementId == 3)
            stoppedAfterSeek = true;
    }
    CHECK(startedAtSeek);
    CHECK(stoppedAfterSeek);

    // Stop emits Stopped for active placements, clears overrides and resets playhead to 0.
    events = playback.stop();
    bool stoppedOnStop = false;
    for (const auto& e : events)
        if (e.kind == TimelinePlaybackEvent::Kind::Stopped && e.placementId == 1)
            stoppedOnStop = true;
    CHECK(stoppedOnStop);
    CHECK_FALSE(playback.playing());
    CHECK(playback.tick() == 0);
    CHECK(playback.activePlacementIds().empty());

    // Loop region: crossing loop end stops active placements, emits Looped, then restarts.
    comp.timeline.loop = TimelineLoop{true, 0, 3840};
    playback.configure(comp);
    playback.seek(0);
    playback.play();
    events = playback.advanceTicks(3840.0);
    bool sawLooped = false, loopStop = false, loopStart = false;
    for (const auto& e : events) {
        if (e.kind == TimelinePlaybackEvent::Kind::Looped) sawLooped = true;
        if (e.kind == TimelinePlaybackEvent::Kind::Stopped && e.placementId == 1) loopStop = true;
        if (e.kind == TimelinePlaybackEvent::Kind::Started && e.placementId == 1)
            loopStart = true;
    }
    CHECK(sawLooped);
    CHECK(loopStop);
    CHECK(loopStart);
    CHECK(playback.tick() == 0);
    CHECK(playback.playing());
    // Stop with loop enabled resets playhead to loop start (0) and stops active placement.
    events = playback.stop();
    CHECK_FALSE(playback.playing());
    CHECK(playback.tick() == 0);
    CHECK(playback.activePlacementIds().empty());
    CHECK(timelineTicksToSeconds(1920, 120.0) == Catch::Approx(0.5));
    CHECK(timelineTicksToSeconds(3840, 120.0) == Catch::Approx(1.0));
    CHECK(timelineTicksToSeconds(1920, 60.0) == Catch::Approx(1.0));

    // Placement.loop loop-extends any clip mode; otherwise the clip's own mode wins.
    CHECK(timelineEffectivePlayMode(PlayMode::OnceClear, true) == PlayMode::Loop);
    CHECK(timelineEffectivePlayMode(PlayMode::Bounce, true) == PlayMode::Loop);
    CHECK(timelineEffectivePlayMode(PlayMode::OnceClear, false) == PlayMode::OnceClear);
    CHECK(timelineEffectivePlayMode(PlayMode::Random, false) == PlayMode::Random);

    // Seeking inside the same active placement emits Seeked (not Started/Stopped), so the
    // runtime can seek the existing media/voice/graph without retriggering it.
    playback.configure(comp);
    playback.seek(0);
    playback.play();
    events = playback.seek(960);
    bool sawSeeked = false, sawStarted = false, sawStopped = false;
    for (const auto& e : events) {
        if (e.kind == TimelinePlaybackEvent::Kind::Seeked && e.placementId == 1) {
            sawSeeked = true;
            CHECK(e.tick == 960);
            CHECK(e.clipTick == 960);
        }
        if (e.kind == TimelinePlaybackEvent::Kind::Started) sawStarted = true;
        if (e.kind == TimelinePlaybackEvent::Kind::Stopped) sawStopped = true;
    }
    CHECK(sawSeeked);
    CHECK_FALSE(sawStarted);
    CHECK_FALSE(sawStopped);

    // Without loop, the playhead clamps to timeline duration and pauses.
    comp.timeline.loop = TimelineLoop{};
    playback.configure(comp);
    playback.seek(0);
    playback.play();
    events = playback.advanceTicks(30000.0);
    CHECK_FALSE(playback.playing());
    CHECK(playback.tick() == playback.durationTicks());
    CHECK(playback.tick() == 11520);
    bool endedStop = false;
    for (const auto& e : events)
        if (e.kind == TimelinePlaybackEvent::Kind::Stopped && e.placementId == 2)
            endedStop = true;
    CHECK(endedStop);

    // Scrub holds the song clock during a ruler drag, follows the active placement set at
    // each tick, and restores the pre-scrub playing state on release.
    playback.configure(comp);
    playback.seek(0);
    playback.play();
    playback.advanceTicks(480.0);
    CHECK(playback.playing());
    playback.beginScrub();
    CHECK(playback.scrubbing());
    CHECK_FALSE(playback.playing());
    auto scrubEvents = playback.scrubTo(2400);
    CHECK(playback.tick() == 2400);
    CHECK(playback.snapshot().songTick == 2400);
    REQUIRE(playback.snapshot().active.size() == 1);
    CHECK(playback.snapshot().active[0].placementId == 1);
    CHECK(playback.snapshot().active[0].localTick == 2400);
    CHECK_FALSE(scrubEvents.empty());
    // Dragging further re-seats placement 1 -> 2 at the boundary.
    scrubEvents = playback.scrubTo(5000);
    bool scrubStopped1 = false, scrubStarted2 = false;
    for (const auto& e : scrubEvents) {
        if (e.kind == TimelinePlaybackEvent::Kind::Stopped && e.placementId == 1)
            scrubStopped1 = true;
        if (e.kind == TimelinePlaybackEvent::Kind::Started && e.placementId == 2) {
            scrubStarted2 = true;
            CHECK(e.tick == 5000);
        }
    }
    CHECK(scrubStopped1);
    CHECK(scrubStarted2);
    CHECK(playback.tick() == 5000);
    CHECK(playback.snapshot().active.size() == 1);
    CHECK(playback.snapshot().active[0].placementId == 2);
    CHECK(playback.snapshot().active[0].localTick == 5000 - 3840);
    // Advancing while scrubbing is a no-op: the clock is held.
    playback.advanceTicks(500.0);
    CHECK(playback.tick() == 5000);
    playback.endScrub();
    CHECK_FALSE(playback.scrubbing());
    CHECK(playback.playing());
    playback.advanceTicks(100.0);
    CHECK(playback.tick() == 5100);
    // Scrubbing while stopped must not start playback on release.
    playback.stop();
    CHECK_FALSE(playback.playing());
    playback.beginScrub();
    playback.scrubTo(960);
    playback.endScrub();
    CHECK_FALSE(playback.playing());
    CHECK(playback.tick() == 960);
}

TEST_CASE("TimelinePlayback switches pages immediately, quantized at bar and loop end") {
    Composition comp = Composition::create_default();
    comp.layers.resize(1);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    Clip clip;
    clip.id = 10;
    clip.name = "Clip";
    clip.source = {{"id", "plasma"}};
    comp.clips[10] = clip;
    comp.next_id = 11;

    const uint64_t page1 = ensureTimelinePages(comp);
    activeTimeline(comp).placements = {Placement{1, 10, layerA, 0, 1920, 0, false, "P1"}};
    syncActiveTimeline(comp);
    const uint64_t page2 = addTimelinePage(comp, "Two");
    activeTimeline(comp).loop = TimelineLoop{true, 1920, 5760};
    activeTimeline(comp).placements = {Placement{2, 10, layerA, 1920, 3840, 0, false, "P2"}};
    syncActiveTimeline(comp);
    REQUIRE(setActiveTimelinePage(comp, page1));

    // Stopped switch: PageSwitched event, new page mirrored in player, no Started.
    TimelinePlayback playback;
    playback.configure(comp);
    CHECK(playback.pageId() == page1);
    CHECK((playback.pageIds() == std::vector<uint64_t>{page1, page2}));
    CHECK(playback.hasPage(page2));
    CHECK_FALSE(playback.hasPage(999999));
    auto events = playback.requestPageSwitch(page2, true);
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == TimelinePlaybackEvent::Kind::PageSwitched);
    CHECK(events[0].fromPageId == page1);
    CHECK(events[0].toPageId == page2);
    CHECK(events[0].newPageTick == 1920);
    CHECK_FALSE(events[0].quantized);
    CHECK(playback.pageId() == page2);
    CHECK(playback.tick() == 1920);
    CHECK(playback.timeline() == findTimelinePage(comp, page2)->timeline);
    CHECK_FALSE(playback.playing());
    CHECK(playback.activePlacementIds().empty());

    // Immediate playing switch: stop old, PageSwitched, start new at page loop start.
    REQUIRE(setActiveTimelinePage(comp, page1));
    playback.configure(comp);
    REQUIRE(playback.play().size() == 1);
    CHECK(playback.tick() == 0);
    playback.advanceTicks(100);
    events = playback.requestPageSwitch(page2, false);
    REQUIRE(events.size() == 3);
    CHECK(events[0].kind == TimelinePlaybackEvent::Kind::Stopped);
    CHECK(events[0].placementId == 1);
    CHECK(events[1].kind == TimelinePlaybackEvent::Kind::PageSwitched);
    CHECK(events[1].fromPageId == page1);
    CHECK(events[1].toPageId == page2);
    CHECK_FALSE(events[1].quantized);
    CHECK(events[2].kind == TimelinePlaybackEvent::Kind::Started);
    CHECK(events[2].placementId == 2);
    CHECK(events[2].tick == 1920);
    CHECK(playback.pageId() == page2);
    CHECK(playback.playing());
    CHECK(playback.tick() == 1920);
    CHECK((playback.activePlacementIds() == std::vector<uint64_t>{2}));

    // Quantized playing switch queues until the next bar boundary.
    REQUIRE(setActiveTimelinePage(comp, page1));
    TimelinePlayback queued;
    queued.configure(comp);
    REQUIRE(queued.play().size() == 1);
    queued.advanceTicks(100);
    events = queued.requestPageSwitch(page2, true);
    CHECK(events.empty());
    CHECK(queued.pageSwitchPending());
    CHECK(queued.pendingPageId() == page2);
    CHECK(queued.pendingPageSwitchTick() == 7680);
    CHECK(queued.pageId() == page1);
    events = queued.advanceTicks(7600); // crosses bar boundary at 7680
    bool sawPageSwitched = false;
    bool sawNewStarted = false;
    for (const TimelinePlaybackEvent& event : events) {
        if (event.kind == TimelinePlaybackEvent::Kind::PageSwitched) {
            sawPageSwitched = true;
            CHECK(event.quantized);
            CHECK(event.tick == 7680);
            CHECK(event.toPageId == page2);
            CHECK(event.newPageTick == 1920);
        }
        if (event.kind == TimelinePlaybackEvent::Kind::Started) {
            CHECK(event.placementId == 2);
            CHECK(event.tick == 1920);
            sawNewStarted = true;
        }
    }
    CHECK(sawPageSwitched);
    CHECK(sawNewStarted);
    CHECK_FALSE(queued.pageSwitchPending());
    CHECK(queued.pageId() == page2);
    CHECK(queued.playing());
    CHECK(queued.tick() == 1920);

    // Old-page loop end is an earlier quantized boundary than the next bar.
    TimelineLoop loop;
    loop.enabled = true;
    loop.startTick = 0;
    loop.endTick = 3840;
    CHECK(setActiveTimelinePage(comp, page1));
    activeTimeline(comp).loop = loop;
    syncActiveTimeline(comp);
    TimelinePlayback loopQueued;
    loopQueued.configure(comp);
    REQUIRE(loopQueued.play().size() == 1);
    loopQueued.advanceTicks(3000);
    events = loopQueued.requestPageSwitch(page2, true);
    CHECK(events.empty());
    CHECK(loopQueued.pendingPageSwitchTick() == 3840);
    events = loopQueued.advanceTicks(1000); // crosses loop end -> pending page switch
    bool loopSwitch = false;
    for (const TimelinePlaybackEvent& event : events) {
        if (event.kind == TimelinePlaybackEvent::Kind::PageSwitched) {
            loopSwitch = true;
            CHECK(event.quantized);
            CHECK(event.tick == 3840);
            CHECK(event.newPageTick == 1920);
        }
    }
    CHECK(loopSwitch);
    CHECK(loopQueued.pageId() == page2);
    CHECK(loopQueued.tick() == 1920);
    CHECK(loopQueued.playing());

    // stop()/seek() cancel a pending page switch.
    REQUIRE(setActiveTimelinePage(comp, page1));
    TimelinePlayback cancel;
    cancel.configure(comp);
    REQUIRE(cancel.play().size() == 1);
    cancel.requestPageSwitch(page2, true);
    CHECK(cancel.pageSwitchPending());
    cancel.stop();
    CHECK_FALSE(cancel.pageSwitchPending());
    cancel.seek(0);
    cancel.requestPageSwitch(page2, true);
    cancel.seek(100);
    CHECK_FALSE(cancel.pageSwitchPending());
    // Explicit cancel keeps the active page and playback position.
    TimelinePlayback cancelPending;
    cancelPending.configure(comp);
    REQUIRE(cancelPending.play().size() == 1);
    const uint64_t beforeCancelPage = cancelPending.pageId();
    const int64_t beforeCancelTick = cancelPending.tick();
    cancelPending.requestPageSwitch(page2, true);
    CHECK(cancelPending.pageSwitchPending());
    cancelPending.cancelPendingPageSwitch();
    CHECK_FALSE(cancelPending.pageSwitchPending());
    CHECK(cancelPending.pageId() == beforeCancelPage);
    CHECK(cancelPending.tick() == beforeCancelTick);
    // Re-selecting the active page while a switch is queued cancels the pending switch.
    cancelPending.requestPageSwitch(page2, true);
    CHECK(cancelPending.pageSwitchPending());
    cancelPending.requestPageSwitch(beforeCancelPage, true);
    CHECK_FALSE(cancelPending.pageSwitchPending());
    CHECK(cancelPending.pageId() == beforeCancelPage);

    // TransportContext carries the page id through PlaybackTick.
    CHECK(PlaybackTick::fromPlayback(queued).pageId == page2);
}

TEST_CASE("TransportScheduler carries Timeline boundary identity and sample offsets") {
    TransportScheduler scheduler;
    scheduler.schedule(TransportEventKind::TimelineStart, 1.0, 2, -1, 11, 77, 5, 3840);
    scheduler.schedule(TransportEventKind::TimelineStop, 1.0, 2, -1, 11, 77, 5, 7680);
    // Re-scheduling the same placement/tick updates timing instead of duplicating.
    scheduler.schedule(TransportEventKind::TimelineStart, 1.0, 2, -1, 11, 77, 5, 3840);
    CHECK(scheduler.size() == 2);
    auto due = scheduler.collectDue(0.5, 1.0, 48000);
    REQUIRE(due.size() == 2);
    CHECK(due[0].event.kind == TransportEventKind::TimelineStart);
    CHECK(due[0].event.placementId == 11);
    CHECK(due[0].event.clipId == 77);
    CHECK(due[0].event.placementLayerId == 5);
    CHECK(due[0].event.layerId == 2);
    CHECK(due[0].event.tick == 3840);
    CHECK(due[0].offsetSamples == 24000);
    CHECK(due[1].event.kind == TransportEventKind::TimelineStop);
    CHECK(due[1].event.tick == 7680);
}

TEST_CASE("LayerRuntime resolves Timeline placement clips from composition pool") {
    Composition comp = Composition::create_default();
    ensureLayerIds(comp);
    Clip clip;
    clip.id = 77;
    clip.name = "Pool Only";
    comp.clips[77] = clip; // not stored in any Session grid slot / deck
    rona::render::LayerRuntime rt;
    rt.clip_id = 77;
    rt.placement_id = 9;
    rt.instance_key = placementInstanceKey(9);
    const Clip* active = rona::render::activeClipFor(comp, rt, 0);
    REQUIRE(active != nullptr);
    CHECK(active->id == 77);
    CHECK(active->name == "Pool Only");
    CHECK(rona::render::runtimeActiveInCurrentDeck(rt, comp.current_deck));
    CHECK(rona::render::runtimeActiveInDeck(rt, comp.current_deck, 0) == false);
    // Session runtime without a grid slot must not resolve a pool-only clip via column.
    rt.placement_id = 0;
    rt.active.reset();
    CHECK(rona::render::activeClipFor(comp, rt, 0) == nullptr);
}

TEST_CASE("Failed atomic file replace keeps the previous file intact") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "rona-atomic-replace-test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path target = dir / "project.rona";
    const fs::path temp = dir / "project.rona.tmp";
    const fs::path missingTemp = dir / "missing.tmp";
    auto writeText = [](const fs::path& p, const std::string& text) {
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        out << text;
    };
    auto readText = [](const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        std::string data;
        std::getline(in, data);
        return data;
    };
    writeText(target, "old-data");
    // Simulate a failed replace: the temp file does not exist. The old target must survive.
    CHECK_FALSE(rona::replaceFilePreservingOld(missingTemp, target, ec));
    CHECK(fs::exists(target));
    CHECK(readText(target) == "old-data");

    writeText(temp, "new-data");
    CHECK(rona::replaceFilePreservingOld(temp, target, ec));
    CHECK_FALSE(fs::exists(temp));
    CHECK(readText(target) == "new-data");
    fs::remove_all(dir, ec);
}

TEST_CASE("Legacy opaque HAP cooks are remapped to HAP Alpha for recook") {
    using namespace rona::core;
    CookMeta visual;
    visual.enabled = true;
    visual.file = "42-0123456789abcdef.mov";
    visual.width = 1280;
    visual.height = 720;
    visual.fps = 60.0;
    visual.cook_key = "0123456789abcdef";
    visual.codec = "hapq";
    CHECK(cookRecipeFromMeta(visual).codec == "hap_alpha");
    visual.codec = "hap";
    CHECK(cookRecipeFromMeta(visual).codec == "hap_alpha");
    visual.codec = "hap_alpha";
    CHECK(cookRecipeFromMeta(visual).codec == "hap_alpha");

    // Audio-only legacy cooks have no video output and keep their recipe codec/key.
    CookMeta audio = visual;
    audio.file.clear();
    audio.has_audio = true;
    audio.audio_file = "42-0123456789abcdef.f32";
    audio.codec = "hapq";
    CHECK(cookRecipeFromMeta(audio).codec == "hapq");
}

TEST_CASE("ClipRuntimePlan lane providers cover media, MIDI, graph, 3D and HTML clips") {
    using namespace rona::core;
    Composition comp = Composition::create_default();
    comp.bpm = 120.0f;

    // Legacy audio-only media -> media.audio lane, audio preview.
    Clip audioOnly;
    audioOnly.id = 30;
    audioOnly.source = json{{"id", "ffmpeg_source"},
                            {"type", "obs"},
                            {"settings", json{{"local_file", "C:/tmp/song.mp3"}}}};
    audioOnly.media_secs = 3.0;
    const ClipRuntimePlan audioPlan = compileClipRuntimePlan(comp, audioOnly);
    CHECK_FALSE(audioPlan.hasVisual);
    CHECK(audioPlan.hasAudio);
    CHECK_FALSE(audioPlan.hasMidi);
    REQUIRE(audioPlan.lanes.size() == 1);
    CHECK((audioPlan.lanes[0] == ClipLaneSpec{"audio.0", "media.audio", "audio"}));
    CHECK(clipPlanPreviewKind(audioPlan) == ClipPreviewKind::Audio);

    // Browser/HTML source -> generic.visual lane, generator preview.
    Clip html;
    html.id = 31;
    html.source = json{{"id", "browser_source"},
                       {"type", "obs"},
                       {"settings", json{{"local_file", false},
                                         {"url", "https://example.com"}}}};
    const ClipRuntimePlan htmlPlan = compileClipRuntimePlan(comp, html);
    CHECK(htmlPlan.hasVisual);
    REQUIRE(htmlPlan.lanes.size() == 1);
    CHECK((htmlPlan.lanes[0] == ClipLaneSpec{"visual", "generic.visual", "visual"}));
    CHECK(clipPlanPreviewKind(htmlPlan) == ClipPreviewKind::Generator);

    // 3D glTF node graph (rona_nodes) -> graph.visual, not generic.visual.
    Clip gltf;
    gltf.id = 32;
    gltf.source = json{
        {"id", "rona_nodes"},
        {"type", "obs"},
        {"settings",
         json{{"graph",
               json{{"nodes", json::array({json{{"id", 1},
                                                {"type", "gltf_mesh"},
                                                {"params", {{"path", "C:/tmp/model.glb"}}}},
                                           json{{"id", 2}, {"type", "output"}}})}}}}}};
    const ClipRuntimePlan gltfPlan = compileClipRuntimePlan(comp, gltf);
    CHECK(gltfPlan.hasVisual);
    REQUIRE(gltfPlan.lanes.size() == 1);
    CHECK((gltfPlan.lanes[0] == ClipLaneSpec{"visual", "graph.visual", "visual"}));
    CHECK(clipPlanPreviewKind(gltfPlan) == ClipPreviewKind::Generator);

    // ClipGraph with media + visual effect node -> graph.visual + graph.audio lanes.
    Clip clipGraph;
    clipGraph.id = 33;
    clipGraph.source = json{{"id", "rona_media"}, {"type", "obs"}, {"path", "C:/tmp/clip.mp4"}};
    clipGraph.media_secs = 4.0;
    REQUIRE(ensureClipGraph(clipGraph));
    REQUIRE(clipGraph.clip_graph.has_value());
    NodeGraphNode fx;
    fx.id = clipGraph.clip_graph->graph.nextNodeId();
    fx.type = "gltf_mesh";
    fx.params = json{{"path", "C:/tmp/model.glb"}};
    clipGraph.clip_graph->graph.nodes.push_back(fx);
    const ClipRuntimePlan graphPlan = compileClipRuntimePlan(comp, clipGraph);
    CHECK(graphPlan.hasVisual);
    CHECK(graphPlan.hasAudio);
    REQUIRE(graphPlan.lanes.size() == 2);
    CHECK((graphPlan.lanes[0] == ClipLaneSpec{"visual", "graph.visual", "visual"}));
    CHECK((graphPlan.lanes[1] == ClipLaneSpec{"audio.0", "graph.audio", "audio"}));
    CHECK(clipPlanPreviewKind(graphPlan) == ClipPreviewKind::Video);
}

TEST_CASE("ClipGraph edit affects every Timeline placement and undo restores it") {
    using namespace rona::core;
    Composition comp = Composition::create_default();
    comp.layers.resize(1);
    ensureLayerIds(comp);
    const uint64_t layerId = comp.layers[0].id;
    Clip clip;
    clip.id = 77;
    clip.name = "Shared Clip";
    clip.source = json{{"id", "rona_media"}, {"type", "obs"}, {"path", "C:/tmp/clip.mp4"}};
    clip.media_secs = 4.0;
    REQUIRE(ensureClipGraph(clip));
    REQUIRE(clip.clip_graph.has_value());
    NodeGraphNode fx;
    fx.id = clip.clip_graph->graph.nextNodeId();
    fx.type = "gltf_mesh";
    fx.params = json{{"path", "C:/tmp/model.glb"}, {"scale", 1.0f}};
    clip.clip_graph->graph.nodes.push_back(fx);
    syncClipGraphFromClip(clip);
    comp.layers[0].clips[0] = clip;
    comp.clips[clip.id] = clip;
    // Two placements reference the same pool clip at different times.
    comp.timeline.placements = {
        Placement{1, clip.id, layerId, 0, 1920, 0, false, "A"},
        Placement{2, clip.id, layerId, 3840, 1920, 0, false, "B"},
    };
    ensureTimelinePages(comp);
    for (int64_t tick : {int64_t{480}, int64_t{4200}}) {
        const TimelineSnapshot snap = timelineSnapshot(comp, tick);
        REQUIRE(snap.active.size() == 1);
        CHECK(snap.active[0].clipId == clip.id);
    }

    const UndoSnapshot before = UndoSnapshot::capture(comp);
    // Simulate a Node Editor/command ClipGraph edit: mutate the graph node param, sync mirror.
    {
        Clip& live = *comp.layers[0].clips[0];
        REQUIRE(live.clip_graph.has_value());
        for (NodeGraphNode& node : live.clip_graph->graph.nodes)
            if (node.id == fx.id) node.params["scale"] = 2.5f;
        syncClipFromClipGraph(live);
        comp.clips[live.id] = live;
        commitActiveTimeline(comp);
    }
    auto graphScaleAt = [&](const Composition& c) {
        const Clip& current = *c.layers[0].clips[0];
        for (const NodeGraphNode& node : current.clip_graph->graph.nodes)
            if (node.id == fx.id) return node.params.value("scale", 0.0f);
        return 0.0f;
    };
    CHECK(graphScaleAt(comp) == Catch::Approx(2.5f));
    // Both placements still resolve to the same edited pool clip.
    for (int64_t tick : {int64_t{480}, int64_t{4200}}) {
        const TimelineSnapshot snap = timelineSnapshot(comp, tick);
        REQUIRE(snap.active.size() == 1);
        CHECK(snap.active[0].clipId == clip.id);
    }
    // Undo snapshot restores the pre-edit graph parameter (ClipGraph source of truth).
    comp = before.materialize();
    CHECK(graphScaleAt(comp) == Catch::Approx(1.0f));
}

TEST_CASE("TimelinePlayback advances a dense looped timeline without dropping boundaries") {
    using namespace rona::core;
    Composition comp = Composition::create_default();
    comp.layers.resize(4);
    ensureLayerIds(comp);
    Clip clip;
    clip.id = 5;
    clip.name = "Dense";
    clip.source = json{{"id", "plasma"}};
    comp.clips[5] = clip;
    int64_t nextId = 1;
    // 4 layers x 16 sequential placements inside a 64-beat timeline, looped over 32 beats.
    for (int l = 0; l < 4; ++l) {
        const uint64_t layerId = comp.layers[static_cast<size_t>(l)].id;
        comp.layers[static_cast<size_t>(l)].clips.resize(comp.columns.size());
        for (int i = 0; i < 16; ++i) {
            comp.timeline.placements.push_back(Placement{
                static_cast<uint64_t>(nextId++), 5, layerId,
                static_cast<int64_t>(i) * 1920, 1920, 0, true, "C"});
        }
        comp.layers[static_cast<size_t>(l)].clips[0] = clip;
    }
    comp.timeline.loop = TimelineLoop{true, 0, 32 * 1920};
    ensureTimelinePages(comp);

    TimelinePlayback playback;
    playback.configure(comp);
    REQUIRE_FALSE(playback.play().empty());
    int started = 0;
    int stopped = 0;
    int looped = 0;
    // Advance 60 seconds at 60 Hz (64 ticks per frame at 120 BPM): multiple loop wraps.
    for (int frame = 0; frame < 3600; ++frame) {
        for (const TimelinePlaybackEvent& ev : playback.advanceTicks(64.0)) {
            if (ev.kind == TimelinePlaybackEvent::Kind::Started) ++started;
            else if (ev.kind == TimelinePlaybackEvent::Kind::Stopped) ++stopped;
            else if (ev.kind == TimelinePlaybackEvent::Kind::Looped) ++looped;
        }
        CHECK(playback.tick() >= 0);
        CHECK(playback.tick() < 32 * 1920);
    }
    // Each wrap restarts the 4 placements active at loop start; boundaries never fire zero.
    CHECK(looped >= 1);
    CHECK(started > 0);
    CHECK(stopped > 0);
    CHECK(playback.pageId() != 0);
    playback.stop();
    CHECK(playback.tick() == 0);
    CHECK(playback.activePlacementIds().empty());
}

TEST_CASE("TimelinePlayback loop wrap keeps tail boundaries and page switch avoids double wrap") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    const uint64_t layerB = comp.layers[1].id;
    Clip clip;
    clip.id = 10;
    clip.name = "Clip";
    clip.source = {{"id", "plasma"}};
    comp.clips[10] = clip;
    comp.next_id = 11;
    const uint64_t page1 = ensureTimelinePages(comp);
    activeTimeline(comp).loop = TimelineLoop{true, 0, 3840};
    activeTimeline(comp).placements = {
        Placement{1, 10, layerA, 0, 3840, 0, false, "A"},
        Placement{2, 10, layerB, 3600, 240, 0, false, "B"},
    };
    syncActiveTimeline(comp);
    const uint64_t page2 = addTimelinePage(comp, "Two");
    activeTimeline(comp).placements = {Placement{3, 10, layerA, 0, 1920, 0, false, "C"}};
    syncActiveTimeline(comp);
    REQUIRE(setActiveTimelinePage(comp, page1));

    TimelinePlayback playback;
    playback.configure(comp);
    REQUIRE_FALSE(playback.play().empty());
    playback.advanceTicks(3000);
    auto events = playback.advanceTicks(1000);
    bool tailStarted = false;
    bool stoppedAtLoopEnd = false;
    bool looped = false;
    for (const auto& ev : events) {
        if (ev.kind == TimelinePlaybackEvent::Kind::Started && ev.placementId == 2)
            tailStarted = ev.tick == 3600;
        if (ev.kind == TimelinePlaybackEvent::Kind::Stopped) {
            CHECK(ev.tick == 3840);
            stoppedAtLoopEnd = true;
        }
        if (ev.kind == TimelinePlaybackEvent::Kind::Looped) looped = true;
    }
    CHECK(tailStarted);
    CHECK(stoppedAtLoopEnd);
    CHECK(looped);

    // A quantized page switch at old-page loop end must not wrap/replay the old page.
    TimelinePlayback switching;
    switching.configure(comp);
    REQUIRE_FALSE(switching.play().empty());
    switching.advanceTicks(3000);
    CHECK(switching.requestPageSwitch(page2, true).empty());
    events = switching.advanceTicks(1000);
    bool pageSwitched = false;
    bool oldLooped = false;
    for (const auto& ev : events) {
        if (ev.kind == TimelinePlaybackEvent::Kind::Looped) oldLooped = true;
        if (ev.kind == TimelinePlaybackEvent::Kind::PageSwitched) {
            pageSwitched = ev.tick == 3840 && ev.toPageId == page2 && ev.quantized;
        }
    }
    CHECK(pageSwitched);
    CHECK_FALSE(oldLooped);
    CHECK(switching.pageId() == page2);
}

TEST_CASE("TimelinePlayback restarts after a non-looping end and seeds correctly") {
    Composition comp = Composition::create_default();
    comp.layers.resize(1);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    Clip clip;
    clip.id = 10;
    comp.clips[10] = clip;
    comp.next_id = 11;
    ensureTimelinePages(comp);
    activeTimeline(comp).placements = {Placement{1, 10, layerA, 0, 1920, 0, false, "A"}};
    syncActiveTimeline(comp);

    TimelinePlayback playback;
    playback.configure(comp);
    REQUIRE_FALSE(playback.play().empty());
    playback.advanceTicks(5000);
    CHECK_FALSE(playback.playing());
    CHECK(playback.tick() == 1920);
    auto events = playback.play();
    CHECK(playback.playing());
    CHECK(playback.tick() == 0);
    bool restarted = false;
    for (const auto& ev : events)
        if (ev.kind == TimelinePlaybackEvent::Kind::Started && ev.placementId == 1)
            restarted = ev.tick == 0;
    CHECK(restarted);

    TimelinePlayer player;
    player.configure(comp);
    player.stop(1000);
    events = player.advanceTo(1500);
    REQUIRE_FALSE(events.empty());
    CHECK(events[0].kind == TimelinePlaybackEvent::Kind::Started);
    CHECK(events[0].tick == 1000);
}

TEST_CASE("PlacementRuntimeService promotes seek after override and keeps offset at tick zero") {
    Composition comp = Composition::create_default();
    comp.layers.resize(1);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    Clip clip;
    clip.id = 10;
    clip.source = {{"id", "plasma"}};
    comp.clips[10] = clip;
    comp.timeline.placements = {Placement{1, 10, layerA, 0, 3840, 480, true, "A"}};
    PlacementRuntimeService service;
    PlaybackTick tick;
    tick.pageId = comp.active_timeline_id;
    tick.playing = true;
    TimelinePlaybackEvent started;
    started.kind = TimelinePlaybackEvent::Kind::Started;
    started.placementId = 1;
    started.clipId = 10;
    started.layerId = layerA;
    started.layerIndex = 0;
    started.tick = 0;
    started.clipTick = 0;
    auto changes = service.apply(comp, {started}, tick);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].kind == PlacementRuntimeChange::Kind::Started);
    CHECK(changes[0].placementClipStartTick == 480);

    service.releaseLayer(layerA);
    CHECK_FALSE(service.hasActivePlacement(layerA));
    TimelinePlaybackEvent seeked;
    seeked.kind = TimelinePlaybackEvent::Kind::Seeked;
    seeked.placementId = 1;
    seeked.clipId = 10;
    seeked.layerId = layerA;
    seeked.layerIndex = 0;
    seeked.tick = 960;
    seeked.clipTick = 0;
    changes = service.apply(comp, {seeked}, tick);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].kind == PlacementRuntimeChange::Kind::Started);
    CHECK(changes[0].placementClipStartTick == 1440);
    CHECK(service.hasActivePlacement(layerA));
}

TEST_CASE("SessionController column launch skips disallowed layers and clears old queues") {
    SessionController locked(0);
    CHECK_FALSE(locked.applyTransportEvent(SessionBoundaryKind::LaunchColumn, 0, 0, 0.0));

    SessionController controller(2);
    SessionLayerConfig l0;
    l0.cells.resize(2);
    l0.cells[0].hasClip = true;
    l0.cells[0].clipId = 10;
    SessionLayerConfig l1 = l0;
    l1.cells[0].clipId = 20;
    controller.configureLayer(0, l0);
    controller.configureLayer(1, l1);
    controller.setLaunchQuantise(LaunchQuantise::Beat);
    controller.launchColumn(0, 0.0);
    CHECK(controller.layerState(0).queuedColumn == 0);
    CHECK(controller.layerState(1).queuedColumn == 0);
    controller.launchColumn(0, 0.1, [](int layer) { return layer == 1; });
    CHECK_FALSE(controller.layerState(0).queuedColumn.has_value());
    CHECK(controller.layerState(1).queuedColumn == 0);

    controller.setLaunchQuantise(LaunchQuantise::Off);
    controller.launchColumn(0, 0.2, [](int) { return false; });
    CHECK_FALSE(controller.layerState(0).activeColumn.has_value());
    CHECK_FALSE(controller.layerState(1).activeColumn.has_value());
}

TEST_CASE("Timeline edits reject cross-layer clips and repair drops them") {
    Composition comp = Composition::create_default();
    comp.layers.resize(2);
    ensureLayerIds(comp);
    const uint64_t layerA = comp.layers[0].id;
    const uint64_t layerB = comp.layers[1].id;
    Clip clip;
    clip.id = 10;
    comp.layers[0].clips.resize(1);
    comp.layers[0].clips[0] = clip;
    comp.clips[10] = clip;
    Timeline timeline;
    timeline.placements = {Placement{1, 10, layerA, 0, 1920, 0, false, "A"}};
    CHECK_FALSE(timelineMovePlacement(timeline, comp, 1, layerB, 0).ok);
    CHECK_FALSE(timelineDuplicatePlacement(timeline, comp, 1, 1920, 0, layerB).ok);
    timeline.placements[0].layerId = layerB;
    repairTimeline(timeline, comp, nullptr);
    CHECK(timeline.placements.empty());
}
