#pragma once

namespace rona::render {

/// Registers Rona's own libobs source types. Call once, after ObsHost::start().
///
/// Phase 0 only has `rona_composition`, a stub that clears to a time-varying colour so
/// the tick/render path can be verified before the real mixer exists.
void registerSources();

} // namespace rona::render
