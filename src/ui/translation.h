#pragma once
#include "../UiAppearance.h"

#include "ll/api/i18n/I18n.h"
#include "ll/api/service/TargetedBedrock.h"
#include "mc/client/game/ClientInstance.h"
#include "mc/client/options/IOptionRegistry.h"

#include <fmt/format.h>
#include <string>
#include <string_view>
#include <utility>

namespace notebot::ui {

inline thread_local std::string_view forcedLocale;

inline std::string_view minecraftLocaleCode() {
    if (!forcedLocale.empty()) return forcedLocale;
    switch (uiLanguageOverride.load(std::memory_order_relaxed)) {
    case 1: return "zh_CN";
    case 2: return "en_US";
    default: break;
    }
    const auto client = ll::service::getClientInstance();
    if (!client) return "en_US";
    const auto language = client->getOptions().getLanguage();
    if (language == "zh" || language.starts_with("zh_") || language.starts_with("zh-"))
        return "zh_CN";
    return "en_US";
}

struct ScopedLocaleOverride {
    std::string_view previous;
    explicit ScopedLocaleOverride(std::string_view locale) : previous(forcedLocale) { forcedLocale = locale; }
    ~ScopedLocaleOverride() { forcedLocale = previous; }
    ScopedLocaleOverride(const ScopedLocaleOverride&) = delete;
    ScopedLocaleOverride& operator=(const ScopedLocaleOverride&) = delete;
};

inline std::string translate(std::string_view key) {
    const auto& i18n = ll::i18n::getInstance();
    auto value = i18n.get(key, minecraftLocaleCode());
    if (value.empty() || value == key) value = i18n.get(key, "en_US");
    return value.empty() || value == key ? std::string(key) : std::string(value);
}

template <typename... Args>
inline std::string format(std::string_view key, Args&&... args) {
    return fmt::format(fmt::runtime(translate(key)), std::forward<Args>(args)...);
}

} // namespace notebot::ui
