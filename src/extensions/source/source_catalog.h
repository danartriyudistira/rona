#pragma once

#include <string>
#include <vector>

#include "rona/domain/model.h"
#include "nodes/core/node_graph.h"

namespace rona::core {

/// A named parameter variant of a built-in source family. This mirrors how a VJ source
/// browser groups a source ("Lines") with its presets ("45 Degree Pan", "Neon Up"):
/// the family owns the engine, a preset only replaces parameter values.
struct SourceFamilyPreset {
    std::string id;
    std::string name;
    json params;
};

/// A source family is one generator (a node type or, later, an inline page) plus the
/// defaults and presets offered under it in the Sources panel. Families live in code so
/// the browser always matches the renderer that ships with the app.
struct SourceFamily {
    std::string id;
    std::string name;
    std::string section;   ///< "video" for generators; other sections stay curated
    std::string engine;    ///< "nodes" (only engine for now)
    std::string generator; ///< node type that produces the family's image
    json defaults = json::object();
    std::vector<SourceFamilyPreset> presets;
};

const std::vector<SourceFamily>& sourceFamilies();
const SourceFamily* findSourceFamily(const std::string& id);

/// Family defaults with a preset's values applied. An empty `presetId` (or an unknown
/// one) returns just the defaults, which is what clicking the family row does.
json familyPresetParams(const SourceFamily& family, const std::string& presetId);

/// Builds the `settings` object of a Nodes source: a generator node wired to Output,
/// with the merged parameters, at the given canvas size.
json familySettings(const SourceFamily& family, const std::string& presetId, double bpm,
                    int width, int height);

/// Clip name for a family/preset pair: the preset name when one is applied.
std::string familyClipName(const SourceFamily& family, const std::string& presetId);

/// A source saved by the user from a clip. Unlike a family preset this keeps the whole
/// source (a node graph or an inline code page), so it can be anything the editor built.
struct UserSourcePreset {
    std::string key;
    std::string name;
    std::string engine; ///< "nodes" or "website"
    json source = json::object();
};

/// Captures the source of `clip` as a user preset. Fails for sources that are not a node
/// graph or an inline Website page, and strips runtime fields (page token, served URL,
/// code version, clip ids) so the stored preset is portable.
bool captureUserPreset(const Clip& clip, UserSourcePreset& out, std::string* error);

/// Expands a stored preset into a source object for a new clip. Inline pages get an empty
/// token/URL; the caller registers them with the local server afterwards.
bool instantiateUserPreset(const UserSourcePreset& preset, json& source, std::string* error);

/// Reads every `<directory>/*.json` preset. Missing or malformed files are skipped.
std::vector<UserSourcePreset> loadUserPresets(const std::string& directory);

/// Writes `<directory>/<slug>-<key>.json`, creating the directory when needed.
bool saveUserPreset(const std::string& directory, const UserSourcePreset& preset,
                    std::string* error);

/// Removes the file whose stored key matches `key`. Returns false when it was not found.
bool deleteUserPreset(const std::string& directory, const std::string& key);

} // namespace rona::core
