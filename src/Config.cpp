#include "Config.h"
#include "Main.h"

#include "ll/api/Config.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <stdexcept>
#include <vector>

namespace notebot {

NoteBotConfig& getConfig() {
    static NoteBotConfig cfg;
    return cfg;
}

std::filesystem::path getConfigPath() {
    return NoteBot::getInstance().getSelf().getConfigDir() / "config.json";
}

std::filesystem::path getDataDir() {
    return NoteBot::getInstance().getSelf().getDataDir();
}

std::filesystem::path getSongDir() {
    auto folderText = getConfig().general.songFolder;
    if (folderText.empty()) folderText = "songs";
    const std::u8string utf8Folder(folderText.begin(), folderText.end());
    std::filesystem::path folder(utf8Folder);
    if (folder.is_relative())
        folder = NoteBot::getInstance().getSelf().getModDir() / folder;
    return folder.lexically_normal();
}

static std::filesystem::path getPersistentConfigPath() {
    return getDataDir() / "config-backup.json";
}

static void upgradeUiPalette(nlohmann::ordered_json& data) {
    if (!data.contains("ui") || !data["ui"].is_object()) return;
    auto& ui = data["ui"];
    if (ui.contains("colors") && ui["colors"].is_array() && ui["colors"].size() == 21) {
        const UiAppearance defaults;
        for (size_t i = 21; i < defaults.colors.size(); ++i) ui["colors"].push_back(defaults.colors[i]);
    }
}

void migratePitchConversion(nlohmann::ordered_json& data) {
    if (const auto legacy = data.find("transposeOutOfRange"); legacy != data.end()) {
        if (legacy->is_boolean()) {
            PitchConversion settings;
            settings.mode = legacy->get<bool>() ? PitchMode::FoldNotes : PitchMode::Off;
            data["pitchConversion"] = ll::reflection::serialize<nlohmann::ordered_json>(settings).value();
        }
        data.erase("transposeOutOfRange");
    }
    if (!data.contains("pitchConversion")) {
        data["pitchConversion"] = ll::reflection::serialize<nlohmann::ordered_json>(PitchConversion{}).value();
    }
}

bool sanitizeConfig(NoteBotConfig& cfg) {
    const NoteBotConfig defaults;
    bool changed = sanitizeUiAppearance(cfg.ui);
    const auto clampInt = [&changed](int& value, int minimum, int maximum) {
        const int valid = std::clamp(value, minimum, maximum);
        if (value != valid) {
            value = valid;
            changed = true;
        }
    };
    const auto clampFloat = [&changed](float& value, float minimum, float maximum, float fallback) {
        const float valid = std::isfinite(value) ? std::clamp(value, minimum, maximum) : fallback;
        if (value != valid) {
            value = valid;
            changed = true;
        }
    };
    const auto clampColor = [&clampFloat](std::array<float, 4>& color,
                                          const std::array<float, 4>& fallback) {
        for (size_t index = 0; index < color.size(); ++index) {
            clampFloat(color[index], 0.0f, 1.0f, fallback[index]);
        }
    };

    if (cfg.version != defaults.version) {
        cfg.version = defaults.version;
        changed = true;
    }
    if (cfg.general.songFolder.empty()) {
        cfg.general.songFolder = defaults.general.songFolder;
        changed = true;
    }
    clampInt(cfg.general.scanRadius, 1, 6);
    if (cfg.pitchConversion.mode < PitchMode::Off || cfg.pitchConversion.mode > PitchMode::ShiftSemitones) {
        cfg.pitchConversion.mode = defaults.pitchConversion.mode;
        changed = true;
    }
    if (cfg.mode != NoteBotConfig::NotebotMode::Manual &&
        cfg.mode != NoteBotConfig::NotebotMode::Auto) {
        cfg.mode = defaults.mode;
        changed = true;
    }
    if (cfg.playingMode != NoteBotConfig::PlayingMode::Sequential &&
        cfg.playingMode != NoteBotConfig::PlayingMode::Polyphonic) {
        cfg.playingMode = defaults.playingMode;
        changed = true;
    }
    for (int& instrument : cfg.noteMap) {
        clampInt(instrument, 0, static_cast<int>(kMappedInstrumentCount));
    }
    clampInt(cfg.checkNoteblocksDelay, 1, 100);
    clampFloat(cfg.playbackSpeed, 0.02f, 2.0f, defaults.playbackSpeed);
    clampInt(cfg.tuneIntervalTicks, 0, 20);
    clampInt(cfg.concurrentTuneBlocks, 1, 20);
    clampInt(cfg.keybinds.hotkey, 0, 255);
    clampInt(cfg.keybinds.playPause, 0, 255);
    clampFloat(cfg.noteTextScale, 0.5f, 3.0f, defaults.noteTextScale);
    clampFloat(cfg.noteTextHeight, 0.5f, 2.5f, defaults.noteTextHeight);
    clampFloat(cfg.boxExpansion, 0.0f, 0.08f, defaults.boxExpansion);
    clampFloat(cfg.hitFadeSeconds, 0.0f, 5.0f, defaults.hitFadeSeconds);

    clampColor(cfg.colors.scannedSide, defaults.colors.scannedSide);
    clampColor(cfg.colors.scannedLine, defaults.colors.scannedLine);
    clampColor(cfg.colors.tuneHitSide, defaults.colors.tuneHitSide);
    clampColor(cfg.colors.tuneHitLine, defaults.colors.tuneHitLine);
    clampColor(cfg.colors.tunedSide, defaults.colors.tunedSide);
    clampColor(cfg.colors.tunedLine, defaults.colors.tunedLine);
    clampColor(cfg.colors.untunedSide, defaults.colors.untunedSide);
    clampColor(cfg.colors.untunedLine, defaults.colors.untunedLine);
    clampColor(cfg.colors.playingSide, defaults.colors.playingSide);
    clampColor(cfg.colors.playingLine, defaults.colors.playingLine);
    clampColor(cfg.pitchTextColor, defaults.pitchTextColor);
    clampColor(cfg.remainingTextColor, defaults.remainingTextColor);
    return changed;
}

void loadConfig() {
    namespace fs = std::filesystem;

    const auto path = getConfigPath();
    const auto mirror = getPersistentConfigPath();
    const bool hasPrimary = fs::exists(path);
    const bool hasMirror = fs::exists(mirror);
    if (!hasPrimary && !hasMirror) {
        saveConfig();
        return;
    }

    std::vector<fs::path> candidates;
    if (hasPrimary) candidates.push_back(path);
    if (hasMirror) candidates.push_back(mirror);
    if (hasPrimary && hasMirror && fs::last_write_time(mirror) > fs::last_write_time(path)) {
        std::swap(candidates[0], candidates[1]);
    }

    for (const auto& candidate : candidates) {
        NoteBotConfig loaded;
        int sourceVersion = loaded.version;
        bool updaterCalled = false;
        bool currentVersion = false;
        try {
            currentVersion = ll::config::loadConfig(loaded, candidate,
                [&](NoteBotConfig& defaults, auto& data) {
                    updaterCalled = true;
                    const auto version = data.find("version");
                    sourceVersion = version != data.end() && version->is_number_integer()
                        ? version->template get<int>() : 0;
                    if (sourceVersion == 15) upgradeUiPalette(data);
                    data.erase("ignoreDistanceLimit");
                    migratePitchConversion(data);
                    return ll::config::defaultConfigUpdater(defaults, data);
                });
            if (!currentVersion && !updaterCalled) {
                throw std::runtime_error("Config is empty");
            }
            if (sourceVersion < 4 && loaded.checkNoteblocksDelay == 100) {
                loaded.checkNoteblocksDelay = 3;
            }
            if (sourceVersion < 9) {
                // Carry the new defaults forward when an older config still
                // contains the previous defaults rather than a custom value.
                if (loaded.checkNoteblocksDelay == 3) loaded.checkNoteblocksDelay = 1;
                if (loaded.renderBoxLines && !loaded.renderBoxFaces) {
                    loaded.renderBoxLines = false;
                    loaded.renderBoxFaces = true;
                }
                loaded.showUnmappedBoxes = false;
                if (std::abs(loaded.boxExpansion - 0.01f) < 0.000001f)
                    loaded.boxExpansion = 0.0f;
            }
        } catch (const std::exception& error) {
            auto backup = candidate;
            backup += ".invalid.bak";
            std::error_code ec;
            fs::copy_file(candidate, backup, fs::copy_options::overwrite_existing, ec);
            NoteBot::getInstance().getSelf().getLogger().warn(
                "Invalid config ({}); backup: {}", error.what(), backup.string());
            continue;
        }

        const bool repaired = sanitizeConfig(loaded);
        getConfig() = std::move(loaded);
        if (candidate == mirror || !currentVersion || repaired) {
            NoteBot::getInstance().getSelf().getLogger().warn(
                "Config restored, migrated, or out-of-range values were repaired");
            saveConfig();
        }
        return;
    }

    NoteBot::getInstance().getSelf().getLogger().warn("No valid config found; using defaults");
    getConfig() = NoteBotConfig{};
    saveConfig();
}

void saveConfig() {
    namespace fs = std::filesystem;
    auto path = getConfigPath();
    auto mirror = getPersistentConfigPath();

    if (!fs::exists(path.parent_path())) {
        fs::create_directories(path.parent_path());
    }
    if (!fs::exists(mirror.parent_path())) {
        fs::create_directories(mirror.parent_path());
    }

    sanitizeConfig(getConfig());
    if (!ll::config::saveConfig(getConfig(), mirror)) {
        throw std::runtime_error("Failed to save persistent config: " + mirror.string());
    }
    if (!ll::config::saveConfig(getConfig(), path)) {
        throw std::runtime_error("Failed to save config: " + path.string());
    }
}

NoteBotConfig readConfigForImport(const std::filesystem::path& path) {
    if (std::filesystem::file_size(path) > 4 * 1024 * 1024)
        throw std::runtime_error("Imported config.json is too large");
    const auto content = ll::file_utils::readFile(path);
    if (!content || content->empty()) throw std::runtime_error("Imported config.json is empty");
    auto data = nlohmann::ordered_json::parse(*content);
    NoteBotConfig config;
    if (!data.is_object() || !data.contains("version") || !data["version"].is_number_integer() ||
        (data["version"].get<int>() != config.version && data["version"].get<int>() != 19 &&
         data["version"].get<int>() != 18 &&
         data["version"].get<int>() != 17 &&
         data["version"].get<int>() != 16 && data["version"].get<int>() != 15 &&
         data["version"].get<int>() != 14) || !data.contains("general") ||
        !data["general"].is_object())
        throw std::runtime_error("Backup config.json is invalid or uses a different config version");
    // Add newly introduced fields without replacing the user's existing settings.
    const auto sourceVersion = data["version"].get<int>();
    if (sourceVersion == 14) {
        data["version"] = config.version;
        data["ui"] = ll::reflection::serialize<nlohmann::ordered_json>(config.ui).value();
    }
    if (sourceVersion == 15) {
        if (!data.contains("ui") || !data["ui"].is_object())
            throw std::runtime_error("Backup UI settings are invalid");
        data["version"] = config.version;
        data["ui"]["rainbowColors"] = config.ui.rainbowColors;
        upgradeUiPalette(data);
    }
    if (sourceVersion < 17) {
        data["renderRainbowColors"] = config.renderRainbowColors;
    }
    if (sourceVersion < config.version) {
        data["version"] = config.version;
    }
    data.erase("ignoreDistanceLimit");
    if (sourceVersion < config.version) migratePitchConversion(data);
    ll::reflection::deserialize(config, data).value();
    sanitizeConfig(config);
    return config;
}

} // namespace notebot
