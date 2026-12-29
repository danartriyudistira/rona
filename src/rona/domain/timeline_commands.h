#pragma once

#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace rona::core {

using json = nlohmann::json;

/// Typed parameter kinds accepted by TimelineCommandRegistry. Keeping this in domain
/// means UI, Node Editor bridge and MCP validate the same schema before invoking a handler.
enum class TimelineCommandParamType {
    Tick,
    Int,
    Number,
    Bool,
    String,
    Id,
    IdList,
    StringList,
};

struct TimelineCommandParam {
    std::string name;
    TimelineCommandParamType type = TimelineCommandParamType::String;
    bool required = false;
    std::string description;
};

struct TimelineCommandResult {
    bool ok = false;
    std::string error;
    json data = json::object();
};

using TimelineCommandHandler = std::function<TimelineCommandResult(const json& params)>;

struct TimelineCommandSpec {
    std::string id;          ///< e.g. "timeline.transport.play", "timeline.edit.move"
    std::string label;       ///< human-readable label
    std::string category;    ///< "transport" / "edit" / "clip" / "marker" / "loop"
    std::string shortcut;    ///< display hint; host decides actual key binding
    std::string description;
    std::vector<TimelineCommandParam> params;
    TimelineCommandHandler handler;
};

const char* timelineCommandParamTypeName(TimelineCommandParamType type);

/// Headless command registry shared by UI panels, the Node Editor bridge and MCP.
/// Handlers stay small and pure where possible; the host binds them to its runtime.
class TimelineCommandRegistry {
public:
    /// Returns false when id is empty, handler is missing, or a duplicate exists (unless
    /// replace is true).
    bool registerCommand(TimelineCommandSpec spec, bool replace = false);
    bool unregisterCommand(const std::string& id);
    bool has(const std::string& id) const;
    const TimelineCommandSpec* find(const std::string& id) const;
    /// Registration order is preserved so catalogs/help stay deterministic.
    std::vector<const TimelineCommandSpec*> list() const;
    std::vector<std::string> ids() const;

    /// Validates required/typed parameters, then runs the handler. Never throws.
    TimelineCommandResult execute(const std::string& id,
                                  const json& params = json::object()) const;
    /// JSON catalog (id/label/category/shortcut/description/params) for MCP/docs.
    json describe() const;

private:
    std::vector<TimelineCommandSpec> commands_;
};

} // namespace rona::core
