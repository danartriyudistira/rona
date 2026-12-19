#include "platform/preferences.h"

#include <cstdio>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

#include "platform/paths.h"

namespace rona {
namespace {

constexpr int kPreferencesVersion = 2;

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
    audio = {};
    video = {};
    plugins.clear();
    version = kPreferencesVersion;

    std::ifstream input(filePath(), std::ios::binary);
    if (!input) return;

    try {
        nlohmann::json root;
        input >> root;
        if (!root.is_object()) return;
        if (const auto it = root.find("version"); it != root.end() && it->is_number_integer())
            version = it->get<int>();
        if (const std::string savedTheme = jsonString(root, "theme"); !savedTheme.empty())
            theme = savedTheme;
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
            if (const auto spout = it->find("spoutEnabled");
                spout != it->end() && spout->is_boolean())
                video.spoutEnabled = spout->get<bool>();
            if (const std::string name = jsonString(*it, "spoutSenderName"); !name.empty())
                video.spoutSenderName = name;
        }
        if (const auto it = root.find("plugins"); it != root.end() && it->is_object()) {
            for (const auto& [id, value] : it->items()) {
                if (!value.is_object()) continue;
                PluginPreferences state;
                if (const auto enabled = value.find("enabled");
                    enabled != value.end() && enabled->is_boolean())
                    state.enabled = enabled->get<bool>();
                state.version = jsonString(value, "version");
                state.remindedVersion = jsonString(value, "remindedVersion");
                plugins[id] = state;
            }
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
    root["audio"] = std::move(audioJson);
    nlohmann::json videoJson = nlohmann::json::object();
    videoJson["spoutEnabled"] = video.spoutEnabled;
    videoJson["spoutSenderName"] =
        video.spoutSenderName.empty() ? std::string("Rona Output") : video.spoutSenderName;
    root["video"] = std::move(videoJson);
    nlohmann::json pluginsJson = nlohmann::json::object();
    for (const auto& [id, state] : plugins) {
        nlohmann::json pluginJson = nlohmann::json::object();
        pluginJson["enabled"] = state.enabled;
        pluginJson["version"] = state.version;
        pluginJson["remindedVersion"] = state.remindedVersion;
        pluginsJson[id] = std::move(pluginJson);
    }
    root["plugins"] = std::move(pluginsJson);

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

    // std::filesystem::rename does not replace an existing file on Windows.
    fs::remove(path, ec);
    fs::rename(temporary, path, ec);
    if (ec) {
        std::fprintf(stderr, "rona: preferences save failed: %s\n", ec.message().c_str());
        fs::remove(temporary, ec);
        return false;
    }
    return true;
}

} // namespace rona
