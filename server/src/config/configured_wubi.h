#pragma once

#include "config/ime_config.h"
#include "engine/core/wubi_profile.h"
#include "engine/user_dictionary/user_dictionary_journal.h"

inline metasequoia::WubiProfile ConfiguredWubiProfile()
{
    return metasequoia::wubi_profile_from_name(GetConfiguredWubiSchema()).value_or(metasequoia::WubiProfile::Wubi86);
}

inline user_dictionary::DictionaryKind ConfiguredWubiDictionaryKind()
{
    return user_dictionary::wubi_dictionary_kind(ConfiguredWubiProfile());
}

inline std::string WubiRankingContextKey(const std::string &code)
{
    const auto profile = ConfiguredWubiProfile();
    if (profile == metasequoia::WubiProfile::Wubi86)
        return code;
    return std::string(metasequoia::wubi_profile_name(profile)) + ":" + code;
}
