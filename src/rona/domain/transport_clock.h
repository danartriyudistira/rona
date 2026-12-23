#pragma once

// Compatibility header: the transport clock now lives in the Syntetika framework core.
// RONA code keeps using rona::core names while the framework becomes the single owner.
#include "syntetika/core/transport_clock.h"

namespace rona::core {

using ClockMode = ::syntetika::core::ClockMode;
using TransportClock = ::syntetika::core::TransportClock;

} // namespace rona::core
