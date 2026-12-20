#pragma once

// 参考实现 windows/src/Utils/FanyUtils.{h,cpp} 的配置读取：TSF DLL 不链接 server 的配置模块，自己读
// config.toml 里按键路径要用的几个键。macOS 上前端与 server 在同一进程，但 server 的配置模块只在
// worker 线程上读写，主线程照参考实现自己读文件（按 mtime/size 缓存，改了才重新解析），互不干扰。
// 配置文件位置与 server 一致：METASEQUOIA_IME_CONFIG_DIR，否则数据目录（METASEQUOIA_IME_DATA_DIR，
// 否则 ~/Library/Application Support/metasequoiaime）下的 config.toml。

#include <Windows.h>

#include <string>

#include "engine/contracts/input_state_shortcuts.h"

namespace FanyUtils
{
std::string ConfigFilePath();
// input.default_ime_mode：TRUE 中文（默认），FALSE 英文。
BOOL ReadConfiguredDefaultImeModeChinese();
// input.mode == "japanese"
BOOL ReadConfiguredJapaneseInputMode();
// input.punctuation_lock：0 跟随，1 总是中文标点，2 总是英文标点。
int ReadConfiguredPunctuationLock();
void RefreshPunctuationLockFromConfig();

struct SwitchLanguageHotkeys
{
    bool shift = true;
    bool ctrl = false;
    bool ctrl_alt_space = true;
    bool character_set_ctrl_shift_f = true;
    bool japanese_ctrl_shift_r = false;
    bool commit_pinyin_shift_enter = true;
    FanyImeInputStateShortcuts::Snapshot input_state;
};
// keybindings.switch_language_* / toggle_* / commit_pinyin_shift_enter
SwitchLanguageHotkeys ReadConfiguredSwitchLanguageHotkeys();
// input.vim_mode_apps 是否列出当前宿主（macOS：宿主 bundle id 或应用名，不区分大小写）。
bool ReadConfiguredVimMode(const std::string &hostIdentifier, const std::string &hostName);
// general.candidate_translations
bool ReadConfiguredCandidateTranslationsEnabled();
// dr_dict.* 词典联动开关
bool ReadConfiguredDrDictLookupCandidateHotkey();
bool ReadConfiguredDrDictLookupPreeditHotkey();

namespace VimModeConfig
{
bool EnabledForProcess(const std::string &configToml, const std::string &processName);
}
} // namespace FanyUtils
