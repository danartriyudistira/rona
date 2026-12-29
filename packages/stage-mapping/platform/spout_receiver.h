#pragma once

#include <memory>
#include <string>
#include <vector>

#include "stage_mapping/types.h"

namespace rona::stage {

/// Optional Spout2 receiver for Standalone Mode / Embedded UI. When RONA was configured
/// with RONA_SPOUT_SDK this receives real Spout senders on the same machine; otherwise
/// `available()` is false and sources fall back to the shared-memory bridge contract.
class SpoutReceiver {
public:
    explicit SpoutReceiver(const std::string& senderName);
    ~SpoutReceiver();
    SpoutReceiver(const SpoutReceiver&) = delete;
    SpoutReceiver& operator=(const SpoutReceiver&) = delete;

    static bool available();
    static std::vector<std::string> enumerateSenders();

    /// Returns true only when a new sender frame was copied into `out`.
    bool receive(Image& out);
    void close();
    const std::string& senderName() const { return senderName_; }
    const std::string& status() const { return status_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string senderName_;
    std::string status_;
};

} // namespace rona::stage
