#include "rona/domain/timeline_commands.h"

#include <algorithm>
#include <exception>

namespace rona::core {
namespace {

bool isInteger(const json& value) {
    return value.is_number_integer() || value.is_number_unsigned();
}

bool matchesType(const json& value, TimelineCommandParamType type) {
    switch (type) {
        case TimelineCommandParamType::Tick:
        case TimelineCommandParamType::Int:
        case TimelineCommandParamType::Id:
            return isInteger(value);
        case TimelineCommandParamType::Number:
            return value.is_number();
        case TimelineCommandParamType::Bool:
            return value.is_boolean();
        case TimelineCommandParamType::String:
            return value.is_string();
        case TimelineCommandParamType::IdList:
            if (!value.is_array()) return false;
            return std::all_of(value.begin(), value.end(),
                               [](const json& item) { return isInteger(item); });
        case TimelineCommandParamType::StringList:
            if (!value.is_array()) return false;
            return std::all_of(value.begin(), value.end(),
                               [](const json& item) { return item.is_string(); });
    }
    return false;
}

} // namespace

const char* timelineCommandParamTypeName(TimelineCommandParamType type) {
    switch (type) {
        case TimelineCommandParamType::Tick: return "tick";
        case TimelineCommandParamType::Int: return "int";
        case TimelineCommandParamType::Number: return "number";
        case TimelineCommandParamType::Bool: return "bool";
        case TimelineCommandParamType::String: return "string";
        case TimelineCommandParamType::Id: return "id";
        case TimelineCommandParamType::IdList: return "id_list";
        case TimelineCommandParamType::StringList: return "string_list";
    }
    return "string";
}

bool TimelineCommandRegistry::registerCommand(TimelineCommandSpec spec, bool replace) {
    if (spec.id.empty() || !spec.handler) return false;
    for (auto& existing : commands_) {
        if (existing.id != spec.id) continue;
        if (!replace) return false;
        existing = std::move(spec);
        return true;
    }
    commands_.push_back(std::move(spec));
    return true;
}

bool TimelineCommandRegistry::unregisterCommand(const std::string& id) {
    const auto it = std::find_if(commands_.begin(), commands_.end(),
                                 [&](const TimelineCommandSpec& spec) { return spec.id == id; });
    if (it == commands_.end()) return false;
    commands_.erase(it);
    return true;
}

bool TimelineCommandRegistry::has(const std::string& id) const {
    return find(id) != nullptr;
}

const TimelineCommandSpec* TimelineCommandRegistry::find(const std::string& id) const {
    for (const TimelineCommandSpec& spec : commands_)
        if (spec.id == id) return &spec;
    return nullptr;
}

std::vector<const TimelineCommandSpec*> TimelineCommandRegistry::list() const {
    std::vector<const TimelineCommandSpec*> out;
    out.reserve(commands_.size());
    for (const TimelineCommandSpec& spec : commands_) out.push_back(&spec);
    return out;
}

std::vector<std::string> TimelineCommandRegistry::ids() const {
    std::vector<std::string> out;
    out.reserve(commands_.size());
    for (const TimelineCommandSpec& spec : commands_) out.push_back(spec.id);
    return out;
}

TimelineCommandResult TimelineCommandRegistry::execute(const std::string& id,
                                                       const json& params) const {
    TimelineCommandResult result;
    const TimelineCommandSpec* spec = find(id);
    if (!spec) {
        result.error = "unknown timeline command: " + id;
        return result;
    }
    if (!params.is_object() && !params.is_null()) {
        result.error = "command parameters must be an object";
        return result;
    }
    const json& object = params.is_null() ? json::object() : params;
    for (const TimelineCommandParam& param : spec->params) {
        const auto it = object.find(param.name);
        const bool present = it != object.end() && !it->is_null();
        if (!present) {
            if (param.required) {
                result.error = "missing required parameter '" + param.name + "'";
                return result;
            }
            continue;
        }
        if (!matchesType(*it, param.type)) {
            result.error = "invalid type for parameter '" + param.name + "' (expected " +
                           timelineCommandParamTypeName(param.type) + ")";
            return result;
        }
    }
    try {
        result = spec->handler(object);
    } catch (const std::exception& ex) {
        result.ok = false;
        result.error = std::string("command failed: ") + ex.what();
        result.data = json::object();
    } catch (...) {
        result.ok = false;
        result.error = "command failed: unknown error";
        result.data = json::object();
    }
    return result;
}

json TimelineCommandRegistry::describe() const {
    json out = json::array();
    for (const TimelineCommandSpec& spec : commands_) {
        json item;
        item["id"] = spec.id;
        item["label"] = spec.label;
        item["category"] = spec.category;
        item["shortcut"] = spec.shortcut;
        item["description"] = spec.description;
        json params = json::array();
        for (const TimelineCommandParam& param : spec.params) {
            json p;
            p["name"] = param.name;
            p["type"] = timelineCommandParamTypeName(param.type);
            p["required"] = param.required;
            p["description"] = param.description;
            params.push_back(std::move(p));
        }
        item["params"] = std::move(params);
        out.push_back(std::move(item));
    }
    return out;
}

} // namespace rona::core
