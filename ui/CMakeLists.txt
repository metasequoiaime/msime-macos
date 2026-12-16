# msimeui：参考实现 ui/ 的 macOS 版。控件、布局、渲染逻辑原样保留；2D 绘图 / 文字排版 / 图片解码由
# include/msimeui/apple + src/apple 在 Quartz（CoreGraphics）/ CoreText / ImageIO 上实现，
# 窗口与输入法接入（NSTextInputClient）在 src/mac/。

file(GLOB MSIMEUI_APPLE_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/apple/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/apple/*.mm)
file(GLOB MSIMEUI_MAC_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/src/mac/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/mac/*.mm)

set(MSIMEUI_SOURCES
    src/Accordion.cpp
    src/AnimatedImage.cpp
    src/Animation.cpp
    src/Button.cpp
    src/CandidateList.cpp
    src/ComboBox.cpp
    src/ControlsInternal.cpp
    src/DebugLog.cpp
    src/DeviceResources.cpp
    src/Fonts.cpp
    src/Image.cpp
    src/ImageMask.cpp
    src/Layout.cpp
    src/ListView.cpp
    src/Menu.cpp
    src/PagerArrows.cpp
    src/Popup.cpp
    src/RangeControls.cpp
    src/Scene.cpp
    src/ScrollAxis.cpp
    src/Separator.cpp
    src/TabControl.cpp
    src/TextBox.cpp
    src/Theme.cpp
    src/TreeView.cpp
    src/Window.cpp
    # 编辑器与排版保留；TSF 的文本存储换成 NSTextInputClient（src/mac/TextStore.mm）。
    src/tsf/TextContainer.cpp
    src/tsf/TextEditor.cpp
    src/tsf/TextLayout.cpp
)

add_library(msimeui STATIC ${MSIMEUI_SOURCES} ${MSIMEUI_APPLE_SOURCES} ${MSIMEUI_MAC_SOURCES})
target_include_directories(msimeui
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/src/tsf)
target_link_libraries(msimeui
    PUBLIC
        msime_winshim
        msime_platform
        "-framework AppKit"
        "-framework CoreText"
        "-framework CoreGraphics"
        "-framework ImageIO"
        "-framework QuartzCore"
        "-framework CoreVideo"
        "-framework UniformTypeIdentifiers")
# CFPlugInCOM.h 的 COM 定义和 AppleRef.h 冲突，见 platform/winshim/msime_win_ui.h。
target_compile_definitions(msimeui PUBLIC __COREFOUNDATION_CFPLUGINCOM__=1
    "IUNKNOWN_C_GUTS=void *msime_iunknown_guts[4]")
target_compile_options(msimeui PRIVATE
    $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>
    -Wno-nested-anon-types -Wno-gnu-anonymous-struct)
target_compile_options(msimeui PUBLIC
    $<$<COMPILE_LANGUAGE:CXX,OBJCXX>:-Wno-nested-anon-types -Wno-gnu-anonymous-struct>)

# ---- demos（.app） ---------------------------------------------------------------------------
function(msimeui_add_demo name)
    add_executable(${name} MACOSX_BUNDLE ${ARGN} ${CMAKE_CURRENT_SOURCE_DIR}/demos/mac_main.cpp)
    target_link_libraries(${name} PRIVATE msimeui)
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/demos/${name})
    set_target_properties(${name} PROPERTIES
        MACOSX_BUNDLE_BUNDLE_NAME ${name}
        MACOSX_BUNDLE_GUI_IDENTIFIER com.metasequoiaime.${name}
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/demos/Info.plist.in)
    # dict.txt（Ctrl/Cmd+Backspace 的分词词表）放进 Resources/assets，TextEditor 按 bundle 路径找。
    target_sources(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/assets/dict.txt)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/assets/dict.txt PROPERTIES
        MACOSX_PACKAGE_LOCATION Resources/assets)
endfunction()

msimeui_add_demo(msimeui-demo
    demos/msimeui-demo/main.cpp
    demos/msimeui-demo/DemoScene.cpp)
target_compile_definitions(msimeui-demo PRIVATE MSIMEUI_ASSET_DIR=L\"${CMAKE_CURRENT_SOURCE_DIR}/assets\")
msimeui_add_demo(msimeui-emoji-panel
    demos/msimeui-emoji-panel/main.cpp
    demos/msimeui-emoji-panel/EmojiPanel.cpp)
msimeui_add_demo(msimeui-handwriting-demo
    demos/msimeui-handwriting-demo/main.cpp
    demos/msimeui-handwriting-demo/HandwritingPanel.cpp
    demos/msimeui-handwriting-demo/MacInkRecognizer.mm)
target_link_libraries(msimeui-handwriting-demo PRIVATE "-framework Vision")
target_compile_options(msimeui-handwriting-demo PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
msimeui_add_demo(msimeui-keyboard-demo
    demos/msimeui-keyboard-demo/main.cpp
    demos/msimeui-keyboard-demo/KeyboardPanel.cpp)

if(BUILD_TESTING AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt)
    add_subdirectory(tests)
endif()
