#include <catch_amalgamated.hpp>

#include <string>
#include <vector>

#include "rona/domain/audio_idle.h"
#include "rona/domain/clip_index.h"
#include "rona/domain/instance_key.h"
#include "rona/domain/session_controller.h"
#include "rona/engine/mix_state.h"
#include "syntetika/core/transport_scheduler.h"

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
