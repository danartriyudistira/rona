#include "rona/platform/preferences.h"
#include "nodes/core/node_graph.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

#include "rona/platform/atomic_file.h"
#include "rona/platform/paths.h"

namespace rona {
namespace {

/// Version 3 changes the defaults of MIDI DAW and Timeline Editor to disabled. Older
/// preference files keep those two toggles at the new default once; the user can still
/// re-enable them from Preferences > Features, which saves version 3.
constexpr int kPreferencesVersion = 3;

std::string jsonString(const nlohmann::json& object, const char* key) {
    if (!object.is_object()) return {};
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) return {};
    return it->get<std::string>();
}

} // namespace

Preferences& Preferences::instance() {
    static Preferences preferences;
    return preferences;
}

std::string Preferences::filePath() {
    return (std::filesystem::path(Paths::settingsDir().toStdString()) / "preferences.json")
        .string();
}

void Preferences::load() {
    theme = "rona_monochrome";
    defaultProjectOpened = false;
    audio = {};
    video = {};
    daw = {};
    timeline = {};
    nodeEditor = {};
    resolume = {};
    version = kPreferencesVersion;

    std::ifstream input(filePath(), std::ios::binary);
    if (!input) return;

    try {
        nlohmann::json root;
        input >> root;
        if (!root.is_object()) return;
        int savedVersion = 0;
        if (const auto it = root.find("version"); it != root.end() && it->is_number_integer()) {
            savedVersion = it->get<int>();
            version = savedVersion;
        }
        if (const std::string savedTheme = jsonString(root, "theme"); !savedTheme.empty())
            theme = savedTheme;
        if (const auto it = root.find("defaultProjectOpened");
            it != root.end() && it->is_boolean())
            defaultProjectOpened = it->get<bool>();
        if (const auto it = root.find("audio"); it != root.end() && it->is_object()) {
            const std::string savedBackend = jsonString(*it, "backend");
            if (savedBackend == "asio" || savedBackend == "obs") audio.backend = savedBackend;
            audio.monitorDeviceId = jsonString(*it, "monitorDeviceId");
            audio.monitorDeviceName = jsonString(*it, "monitorDeviceName");
            audio.asioDeviceName = jsonString(*it, "asioDeviceName");
            if (const auto rate = it->find("asioSampleRate");
                rate != it->end() && rate->is_number_integer())
                audio.asioSampleRate = rate->get<int>();
            if (const auto frames = it->find("asioBufferFrames");
                frames != it->end() && frames->is_number_integer())
                audio.asioBufferFrames = frames->get<int>();
            if (const auto channels = it->find("asioInputChannels");
                channels != it->end() && channels->is_array())
                audio.asioInputChannels = channels->get<std::vector<int>>();
            if (const auto channels = it->find("asioOutputChannels");
                channels != it->end() && channels->is_array())
                audio.asioOutputChannels = channels->get<std::vector<int>>();
            if (const auto pair = it->find("asioMasterOutputPair");
                pair != it->end() && pair->is_number_integer())
                audio.asioMasterOutputPair = pair->get<int>();
            audio.inputDeviceId = jsonString(*it, "inputDeviceId");
            audio.inputDeviceName = jsonString(*it, "inputDeviceName");
            if (const auto monitor = it->find("monitorInputs");
                monitor != it->end() && monitor->is_boolean())
                audio.monitorInputs = monitor->get<bool>();
        }
        if (const auto it = root.find("video"); it != root.end() && it->is_object()) {
            if (const auto stage = it->find("stageOutputEnabled");
                stage != it->end() && stage->is_boolean())
                video.stageOutputEnabled = stage->get<bool>();
            if (const auto spout = it->find("spoutEnabled");
                spout != it->end() && spout->is_boolean())
                video.spoutEnabled = spout->get<bool>();
            if (const std::string name = jsonString(*it, "spoutSenderName"); !name.empty())
                video.spoutSenderName = name;
            if (const auto enable3d = it->find("enable3D");
                enable3d != it->end() && enable3d->is_boolean())
                video.enable3D = enable3d->get<bool>();
        }
        rona::core::setEngine3DEnabled(video.enable3D);
        if (savedVersion >= 3) {
            if (const auto it = root.find("daw"); it != root.end() && it->is_object()) {
                if (const auto enabled = it->find("enabled");
                    enabled != it->end() && enabled->is_boolean())
                    daw.enabled = enabled->get<bool>();
            }
            if (const auto it = root.find("timeline"); it != root.end() && it->is_object()) {
                if (const auto enabled = it->find("editorEnabled");
                    enabled != it->end() && enabled->is_boolean())
                    timeline.editorEnabled = enabled->get<bool>();
            }
        }
        rona::core::setMidiDawEnabled(daw.enabled);
        if (const auto it = root.find("nodeEditor"); it != root.end() && it->is_object()) {
            if (const auto enabled = it->find("enabled");
                enabled != it->end() && enabled->is_boolean())
                nodeEditor.enabled = enabled->get<bool>();
        }
        if (const auto it = root.find("resolume"); it != root.end() && it->is_object()) {
            if (const std::string savedHost = jsonString(*it, "host"); !savedHost.empty())
                resolume.host = savedHost;
            if (const auto port = it->find("oscPort");
                port != it->end() && port->is_number_integer())
                resolume.oscPort = std::clamp(port->get<int>(), 1, 65535);
            if (const auto port = it->find("webPort");
                port != it->end() && port->is_number_integer())
                resolume.webPort = std::clamp(port->get<int>(), 1, 65535);
            if (const auto layers = it->find("fallbackLayers");
                layers != it->end() && layers->is_number_integer())
                resolume.fallbackLayers = std::clamp(layers->get<int>(), 1, 512);
            if (const auto cols = it->find("fallbackColumns");
                cols != it->end() && cols->is_number_integer())
                resolume.fallbackColumns = std::clamp(cols->get<int>(), 1, 1024);
            auto readBool = [&](const char* key, bool& target) {
                if (const auto flag = it->find(key); flag != it->end() && flag->is_boolean())
                    target = flag->get<bool>();
            };
            readBool("linkTriggers", resolume.linkTriggers);
            readBool("linkBpm", resolume.linkBpm);
            readBool("clearUnused", resolume.clearUnused);
            readBool("takeOverOnConnect", resolume.takeOverOnConnect);
            readBool("enabled", resolume.enabled);
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "rona: preferences load failed: %s\n", error.what());
    }
}

bool Preferences::save() const {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path path(filePath());
    fs::create_directories(path.parent_path(), ec);

    nlohmann::json audioJson = nlohmann::json::object();
    audioJson["backend"] = audio.backend;
    audioJson["monitorDeviceId"] = audio.monitorDeviceId;
    audioJson["monitorDeviceName"] = audio.monitorDeviceName;
    audioJson["asioDeviceName"] = audio.asioDeviceName;
    audioJson["asioSampleRate"] = audio.asioSampleRate;
    audioJson["asioBufferFrames"] = audio.asioBufferFrames;
    audioJson["asioInputChannels"] = audio.asioInputChannels;
    audioJson["asioOutputChannels"] = audio.asioOutputChannels;
    audioJson["asioMasterOutputPair"] = audio.asioMasterOutputPair;
    audioJson["inputDeviceId"] = audio.inputDeviceId;
    audioJson["inputDeviceName"] = audio.inputDeviceName;
    audioJson["monitorInputs"] = audio.monitorInputs;

    nlohmann::json root = nlohmann::json::object();
    root["version"] = kPreferencesVersion;
    root["theme"] = theme.empty() ? std::string("rona_monochrome") : theme;
    root["defaultProjectOpened"] = defaultProjectOpened;
    root["audio"] = std::move(audioJson);
    nlohmann::json videoJson = nlohmann::json::object();
    videoJson["stageOutputEnabled"] = video.stageOutputEnabled;
    videoJson["spoutEnabled"] = video.spoutEnabled;
    videoJson["spoutSenderName"] =
        video.spoutSenderName.empty() ? std::string("Rona Output") : video.spoutSenderName;
    videoJson["enable3D"] = video.enable3D;
    root["video"] = std::move(videoJson);
    nlohmann::json dawJson = nlohmann::json::object();
    dawJson["enabled"] = daw.enabled;
    root["daw"] = std::move(dawJson);
    nlohmann::json timelineJson = nlohmann::json::object();
    timelineJson["editorEnabled"] = timeline.editorEnabled;
    root["timeline"] = std::move(timelineJson);
    nlohmann::json nodeEditorJson = nlohmann::json::object();
    nodeEditorJson["enabled"] = nodeEditor.enabled;
    root["nodeEditor"] = std::move(nodeEditorJson);
    nlohmann::json resolumeJson = nlohmann::json::object();
    resolumeJson["host"] = resolume.host.empty() ? std::string("127.0.0.1") : resolume.host;
    resolumeJson["oscPort"] = std::clamp(resolume.oscPort, 1, 65535);
    resolumeJson["webPort"] = std::clamp(resolume.webPort, 1, 65535);
    resolumeJson["fallbackLayers"] = std::clamp(resolume.fallbackLayers, 1, 512);
    resolumeJson["fallbackColumns"] = std::clamp(resolume.fallbackColumns, 1, 1024);
    resolumeJson["linkTriggers"] = resolume.linkTriggers;
    resolumeJson["linkBpm"] = resolume.linkBpm;
    resolumeJson["clearUnused"] = resolume.clearUnused;
    resolumeJson["takeOverOnConnect"] = resolume.takeOverOnConnect;
    resolumeJson["enabled"] = resolume.enabled;
    root["resolume"] = std::move(resolumeJson);

    const fs::path temporary = path.string() + ".tmp";
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) {
            std::fprintf(stderr, "rona: preferences save failed: cannot open %s\n",
                         temporary.string().c_str());
            return false;
        }
        output << root.dump(2) << '\n';
        output.flush();
        if (!output) {
            std::fprintf(stderr, "rona: preferences save failed: write error\n");
            return false;
        }
    }

    if (!replaceFilePreservingOld(temporary, path, ec)) {
        const std::string error = ec.message();
        std::fprintf(stderr, "rona: preferences save failed: %s\n", error.c_str());
        std::error_code cleanupEc;
        fs::remove(temporary, cleanupEc);
        return false;
    }
    return true;
}

} // namespace rona
