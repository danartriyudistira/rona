#include "platform/preferences.h"

#include <cstdio>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

#include "platform/paths.h"

namespace rona {
namespace {

constexpr int kPreferencesVersion = 1;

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
    audio = {};
    version = kPreferencesVersion;

    std::ifstream input(filePath(), std::ios::binary);
    if (!input) return;

    try {
        nlohmann::json root;
        input >> root;
        if (!root.is_object()) return;
        if (const auto it = root.find("version"); it != root.end() && it->is_number_integer())
            version = it->get<int>();
        if (const auto it = root.find("audio"); it != root.end() && it->is_object()) {
            audio.monitorDeviceId = jsonString(*it, "monitorDeviceId");
            audio.monitorDeviceName = jsonString(*it, "monitorDeviceName");
            audio.inputDeviceId = jsonString(*it, "inputDeviceId");
            audio.inputDeviceName = jsonString(*it, "inputDeviceName");
            if (const auto monitor = it->find("monitorInputs");
                monitor != it->end() && monitor->is_boolean())
                audio.monitorInputs = monitor->get<bool>();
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
    audioJson["monitorDeviceId"] = audio.monitorDeviceId;
    audioJson["monitorDeviceName"] = audio.monitorDeviceName;
    audioJson["inputDeviceId"] = audio.inputDeviceId;
    audioJson["inputDeviceName"] = audio.inputDeviceName;
    audioJson["monitorInputs"] = audio.monitorInputs;

    nlohmann::json root = nlohmann::json::object();
    root["version"] = kPreferencesVersion;
    root["audio"] = std::move(audioJson);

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
