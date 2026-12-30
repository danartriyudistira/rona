#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "nodes/core/node_graph.h"

namespace rona::core {

/// A node spec module contributes one or more NodeTypeSpec entries to the global catalog.
/// Implementations live under `src/nodes/modules/...`; later `.ronaplugin`/native modules can
/// register through the same boundary.
using NodeSpecRegistrar = void (*)(std::vector<NodeTypeSpec>& out);

/// Global node-type catalog. Built-in module spec registrars are registered explicitly in
/// `node_registry.cpp` so static initialization order never affects the catalog.
class NodeRegistry {
public:
    static NodeRegistry& instance();

    /// Built-in specs plus any registered module specs, with final categories applied.
    const std::vector<NodeTypeSpec>& specs();
    const NodeTypeSpec* find(const std::string& type);

    /// Direct registration for future modules/tests. Invalidates the cached catalog.
    void registerSpecModule(const char* moduleId, NodeSpecRegistrar registrar);
    /// Replaces all dynamic specs for `moduleId` (used by add-ons/templates). An empty
    /// vector removes the module's specs. Invalidates the cached catalog.
    void setDynamicSpecs(const std::string& moduleId, std::vector<NodeTypeSpec> specs);

private:
    NodeRegistry() = default;
    void rebuild();

    struct ModuleEntry {
        std::string id;
        NodeSpecRegistrar registrar = nullptr;
    };
    struct DynamicModule {
        std::string id;
        std::vector<NodeTypeSpec> specs;
    };
    std::vector<ModuleEntry> modules_;
    std::vector<DynamicModule> dynamicModules_;
    std::vector<NodeTypeSpec> specs_;
    std::unordered_map<std::string, const NodeTypeSpec*> byType_;
    bool built_ = false;
};

/// Declarative visual source contributed by an installed add-on manifest. The renderer key
/// selects a built-in generic renderer (currently "grid") and `params` controls the node
/// parameter panel/pins; the node type is registered dynamically in NodeRegistry.
struct AddonVisualSourceDesc {
    std::string addonId;
    std::string type;
    std::string label;
    std::string renderer;
    std::string description;
    std::vector<NodeParamSpec> params;
};

/// Replaces the active add-on visual source node set and rebuilds NodeRegistry dynamic
/// specs. Called by AddonManager after install/enable/disable/uninstall/load.
void setAddonVisualSources(std::vector<AddonVisualSourceDesc> sources);
const std::vector<AddonVisualSourceDesc>& addonVisualSources();
const AddonVisualSourceDesc* findAddonVisualSource(const std::string& type);

// Built-in node spec module registrars (implemented in nodes/modules/...).
void registerVisualSourceNodeSpecs(std::vector<NodeTypeSpec>& out);
void registerVisualFxNodeSpecs(std::vector<NodeTypeSpec>& out);
void registerVisual3DNodeSpecs(std::vector<NodeTypeSpec>& out);
void registerParticleNodeSpecs(std::vector<NodeTypeSpec>& out);
void registerAudioInstrumentNodeSpecs(std::vector<NodeTypeSpec>& out);
void registerAudioFxNodeSpecs(std::vector<NodeTypeSpec>& out);
void registerUtilityNodeSpecs(std::vector<NodeTypeSpec>& out);
void registerMidiNodeSpecs(std::vector<NodeTypeSpec>& out);

} // namespace rona::core
