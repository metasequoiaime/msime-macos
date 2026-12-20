#include "tip_config.h"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <utility>
#include <vector>

#include "tip_globals.h"

namespace FanyUtils
{
namespace
{
std::string TrimAscii(const std::string &value)
{
    size_t begin = 0;
    while (begin < value.size() && (value[begin] == ' ' || value[begin] == '\t' || value[begin] == '\r'))
        ++begin;
    size_t end = value.size();
    while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t' || value[end - 1] == '\r'))
        --end;
    return value.substr(begin, end - begin);
}

std::string ToLower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + 32) : ch; });
    return value;
}

std::string UnquoteTomlBasicString(const std::string &value)
{
    if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
        return value.substr(1, value.size() - 2);
    return value;
}

bool ParseTomlBool(const std::string &raw, bool fallback)
{
    const std::string value = ToLower(UnquoteTomlBasicString(TrimAscii(raw)));
    if (value == "true" || value == "1")
        return true;
    if (value == "false" || value == "0")
        return false;
    return fallback;
}

std::string EnvironmentValue(const char *name)
{
    const char *value = std::getenv(name);
    return value ? std::string(value) : std::string();
}

// config.toml 的一份解析结果：section → key → 原始值（# 之后的注释已去掉）。只认按键路径用到的
// 一行一个键的写法，与参考实现的读法一致。
struct ConfigSnapshot
{
    std::map<std::string, std::map<std::string, std::string>> sections;
    std::string text;
    bool exists = false;
};

std::mutex g_config_mutex;
ConfigSnapshot g_config;
bool g_config_loaded = false;
struct timespec g_config_mtime = {};
off_t g_config_size = -1;
std::string g_config_path;

ConfigSnapshot Parse(const std::string &text)
{
    ConfigSnapshot snapshot;
    snapshot.exists = true;
    snapshot.text = text;
    std::istringstream input(text);
    std::string section;
    std::string line;
    while (std::getline(input, line))
    {
        const size_t comment = line.find('#');
        if (comment != std::string::npos)
            line = line.substr(0, comment);
        line = TrimAscii(line);
        if (line.empty())
            continue;
        if (line.front() == '[' && line.back() == ']')
        {
            section = line.substr(1, line.size() - 2);
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        snapshot.sections[section][TrimAscii(line.substr(0, eq))] = line.substr(eq + 1);
    }
    return snapshot;
}

// 文件没变就复用上一份解析结果（参考实现按时间戳与大小缓存）。
ConfigSnapshot Snapshot()
{
    const std::string path = ConfigFilePath();
    struct stat info = {};
    const bool exists = !path.empty() && ::stat(path.c_str(), &info) == 0;
    std::lock_guard lock(g_config_mutex);
    if (!exists)
    {
        g_config = {};
        g_config_loaded = true;
        g_config_size = -1;
        return g_config;
    }
    if (g_config_loaded && path == g_config_path && info.st_size == g_config_size &&
        info.st_mtimespec.tv_sec == g_config_mtime.tv_sec && info.st_mtimespec.tv_nsec == g_config_mtime.tv_nsec)
    {
        return g_config;
    }
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        g_config = {};
        g_config_loaded = false;
        return g_config;
    }
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0)
        text.erase(0, 3);
    g_config = Parse(text);
    g_config_loaded = true;
    g_config_path = path;
    g_config_size = info.st_size;
    g_config_mtime = info.st_mtimespec;
    return g_config;
}

const std::string *Find(const ConfigSnapshot &snapshot, const std::string &section, const std::string &key)
{
    const auto s = snapshot.sections.find(section);
    if (s == snapshot.sections.end())
        return nullptr;
    const auto k = s->second.find(key);
    return k == s->second.end() ? nullptr : &k->second;
}

std::string FoldExecutableName(std::string name)
{
    return ToLower(std::move(name));
}

// VimMode.cpp：多行的 TOML 字符串数组。
bool ParseStringArray(const std::string &text, size_t pos, std::vector<std::string> &items)
{
    if (pos >= text.size() || text[pos] != '[')
        return false;
    ++pos;
    bool expectItem = true;
    while (pos < text.size())
    {
        const char ch = text[pos];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')
        {
            ++pos;
            continue;
        }
        if (ch == '#')
        {
            pos = text.find('\n', pos);
            if (pos == std::string::npos)
                return false;
            continue;
        }
        if (ch == ']')
            return true;
        if (ch == ',')
        {
            if (expectItem)
                return false;
            expectItem = true;
            ++pos;
            continue;
        }
        if (!expectItem || (ch != '"' && ch != '\''))
            return false;
        const char quote = ch;
        std::string item;
        bool closed = false;
        ++pos;
        while (pos < text.size() && text[pos] != '\n')
        {
            const char c = text[pos++];
            if (c == quote)
            {
                closed = true;
                break;
            }
            if (quote == '"' && c == '\\')
            {
                if (pos >= text.size() || (text[pos] != '\\' && text[pos] != '"'))
                    return false;
                item.push_back(text[pos++]);
                continue;
            }
            item.push_back(c);
        }
        if (!closed)
            return false;
        items.push_back(std::move(item));
        expectItem = false;
    }
    return false;
}
} // namespace

std::string ConfigFilePath()
{
    std::string dir = EnvironmentValue("METASEQUOIA_IME_CONFIG_DIR");
    if (dir.empty() || dir.front() != '/')
    {
        dir = EnvironmentValue("METASEQUOIA_IME_DATA_DIR");
    }
    if (dir.empty() || dir.front() != '/')
    {
        const std::string home = EnvironmentValue("HOME");
        if (home.empty())
            return {};
        dir = home + "/Library/Application Support/metasequoiaime";
    }
    return dir + "/config.toml";
}

BOOL ReadConfiguredDefaultImeModeChinese()
{
    const ConfigSnapshot config = Snapshot();
    const std::string *value = Find(config, "input", "default_ime_mode");
    if (!value)
        return TRUE;
    return ToLower(UnquoteTomlBasicString(TrimAscii(*value))) != "english";
}

BOOL ReadConfiguredJapaneseInputMode()
{
    const ConfigSnapshot config = Snapshot();
    const std::string *value = Find(config, "input", "mode");
    return value && ToLower(UnquoteTomlBasicString(TrimAscii(*value))) == "japanese";
}

int ReadConfiguredPunctuationLock()
{
    const ConfigSnapshot config = Snapshot();
    const std::string *value = Find(config, "input", "punctuation_lock");
    if (!value)
        return Global::PunctuationLock::Follow;
    const std::string lock = ToLower(UnquoteTomlBasicString(TrimAscii(*value)));
    if (lock == "chinese")
        return Global::PunctuationLock::AlwaysChinese;
    if (lock == "english")
        return Global::PunctuationLock::AlwaysEnglish;
    return Global::PunctuationLock::Follow;
}

void RefreshPunctuationLockFromConfig()
{
    Global::PunctuationLockMode.store(ReadConfiguredPunctuationLock(), std::memory_order_relaxed);
}

SwitchLanguageHotkeys ReadConfiguredSwitchLanguageHotkeys()
{
    SwitchLanguageHotkeys result;
    const ConfigSnapshot config = Snapshot();
    const auto section = config.sections.find("keybindings");
    std::array<std::string, FanyImeInputStateShortcuts::Definitions.size()> shortcutValues;
    auto values = FanyImeInputStateShortcuts::Defaults();
    if (section != config.sections.end())
    {
        bool sawShift = false;
        bool sawCtrlAltSpace = false;
        const auto &keys = section->second;
        if (const auto it = keys.find("switch_language_shift"); it != keys.end())
        {
            result.shift = ParseTomlBool(it->second, true);
            sawShift = true;
        }
        if (const auto it = keys.find("switch_language_ctrl"); it != keys.end())
            result.ctrl = ParseTomlBool(it->second, false);
        if (const auto it = keys.find("switch_language_ctrl_alt_space"); it != keys.end())
        {
            result.ctrl_alt_space = ParseTomlBool(it->second, true);
            sawCtrlAltSpace = true;
        }
        if (const auto it = keys.find("toggle_character_set_ctrl_shift_f"); it != keys.end())
            result.character_set_ctrl_shift_f = ParseTomlBool(it->second, true);
        if (const auto it = keys.find("toggle_japanese_ctrl_shift_r"); it != keys.end())
            result.japanese_ctrl_shift_r = ParseTomlBool(it->second, false);
        if (const auto it = keys.find("commit_pinyin_shift_enter"); it != keys.end())
            result.commit_pinyin_shift_enter = ParseTomlBool(it->second, true);
        if (const auto it = keys.find("switch_language"); it != keys.end() && !sawShift && !sawCtrlAltSpace)
        {
            // Legacy array: switch_language = ["Ctrl+Space", "Shift"]
            result.shift = it->second.find("Shift") != std::string::npos;
            result.ctrl_alt_space = it->second.find("Ctrl+Alt+Space") != std::string::npos ||
                                    it->second.find("Ctrl+Space") != std::string::npos;
        }
        for (std::size_t i = 0; i < values.size(); ++i)
        {
            const auto it = keys.find(std::string(FanyImeInputStateShortcuts::Definitions[i].key));
            if (it != keys.end())
            {
                shortcutValues[i] = std::string(FanyImeKeyChord::TomlString(it->second));
                values[i] = shortcutValues[i];
            }
        }
    }
    result.input_state = FanyImeInputStateShortcuts::Resolve(values);
    return result;
}

bool ReadConfiguredVimMode(const std::string &hostIdentifier, const std::string &hostName)
{
    const ConfigSnapshot config = Snapshot();
    if (!config.exists)
        return false;
    return VimModeConfig::EnabledForProcess(config.text, hostIdentifier) ||
           VimModeConfig::EnabledForProcess(config.text, hostName);
}

bool ReadConfiguredCandidateTranslationsEnabled()
{
    const ConfigSnapshot config = Snapshot();
    const std::string *value = Find(config, "general", "candidate_translations");
    return value && ParseTomlBool(*value, false);
}

namespace
{
bool ReadConfiguredDrDictSwitch(const char *key)
{
    const ConfigSnapshot config = Snapshot();
    const std::string *enabled = Find(config, "dr_dict", "enabled");
    if (!enabled || !ParseTomlBool(*enabled, false))
        return false;
    const std::string *value = Find(config, "dr_dict", key);
    return value && ParseTomlBool(*value, false);
}
} // namespace

bool ReadConfiguredDrDictLookupCandidateHotkey()
{
    return ReadConfiguredDrDictSwitch("lookup_candidate_ctrl_shift_enter");
}

bool ReadConfiguredDrDictLookupPreeditHotkey()
{
    return ReadConfiguredDrDictSwitch("lookup_preedit_ctrl_alt_enter");
}

bool VimModeConfig::EnabledForProcess(const std::string &configToml, const std::string &processName)
{
    if (processName.empty())
        return false;

    size_t lineStart = 0;
    bool inInputSection = false;
    while (lineStart < configToml.size())
    {
        size_t lineEnd = configToml.find('\n', lineStart);
        if (lineEnd == std::string::npos)
            lineEnd = configToml.size();
        const std::string rawLine = configToml.substr(lineStart, lineEnd - lineStart);
        const size_t rawLineStart = lineStart;
        lineStart = lineEnd + 1;

        const std::string line = TrimAscii(rawLine.substr(0, rawLine.find('#')));
        if (line.empty())
            continue;
        if (line.front() == '[' && line.back() == ']')
        {
            inInputSection = line == "[input]";
            continue;
        }
        if (!inInputSection)
            continue;
        const size_t eq = rawLine.find('=');
        if (eq == std::string::npos || TrimAscii(rawLine.substr(0, eq)) != "vim_mode_apps")
            continue;

        const size_t valueStart = configToml.find_first_not_of(" \t", rawLineStart + eq + 1);
        std::vector<std::string> apps;
        if (valueStart == std::string::npos || !ParseStringArray(configToml, valueStart, apps))
            return false;
        const std::string process = FoldExecutableName(processName);
        return std::any_of(apps.begin(), apps.end(),
                           [&](const std::string &app) { return FoldExecutableName(app) == process; });
    }
    return false;
}
} // namespace FanyUtils
