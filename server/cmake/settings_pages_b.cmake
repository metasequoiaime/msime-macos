# 设置窗口 B 部分的页面（负责人：settings part B，见 docs/porting-log.md「settings」）。
# 由 settings.cmake include，源文件追加到 MSIME_SETTINGS_PAGES_B_SOURCES（绝对路径），编进 MetasequoiaImeSettings.app。
get_filename_component(_msime_settings_b_dir ${CMAKE_CURRENT_LIST_DIR}/../src/settings/native ABSOLUTE)
list(APPEND MSIME_SETTINGS_PAGES_B_SOURCES
    ${_msime_settings_b_dir}/native_page_input.cpp
    ${_msime_settings_b_dir}/native_page_helpcode.cpp
    ${_msime_settings_b_dir}/native_page_shortcut.cpp
    ${_msime_settings_b_dir}/native_page_skin.cpp
    ${_msime_settings_b_dir}/native_page_skin_common.cpp
    ${_msime_settings_b_dir}/native_page_skin_widgets.cpp
    ${_msime_settings_b_dir}/native_page_stats.cpp
    ${_msime_settings_b_dir}/native_page_tools.cpp
    ${_msime_settings_b_dir}/native_page_voice.cpp
    ${_msime_settings_b_dir}/native_page_voice_fields.cpp
    ${_msime_settings_b_dir}/native_page_help.cpp
    ${_msime_settings_b_dir}/native_page_help_widgets.cpp
    ${_msime_settings_b_dir}/native_page_model_combo.cpp
    # IsIconic / GetForegroundWindow 的 AppKit 版本（ObjC++ 胶水）。
    ${_msime_settings_b_dir}/native_page_host_mac.mm
)
unset(_msime_settings_b_dir)
