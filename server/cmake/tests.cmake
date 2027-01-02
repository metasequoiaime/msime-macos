# server 的 ctest 目标。多个模块的负责人共用这个文件：各自只在自己标明的那一节里改。

# ===================================================================================================
# server-core 测试（负责人：server-core）。对应参考实现 server/tests/CMakeLists.txt 里覆盖
# config / utils / log / conversion / english / cloud / ai / statistics / skin / settings 的那部分。
# 需要真实词库的用例跑在 ${CMAKE_BINARY_DIR}/test-data/metasequoiaime 上：fixture
# server_core_test_data 每次 ctest 先从本机词库克隆一份（tests/mac/core/prepare_test_data.sh），
# 绝不写用户真实的数据 / 配置目录。
# ===================================================================================================
if(BUILD_TESTING)
    set(MSIME_CORE_TESTS_DIR ${MSIME_SERVER_DIR}/tests)
    set(MSIME_CORE_MAC_TESTS_DIR ${MSIME_SERVER_DIR}/tests/mac/core)
    set(MSIME_CORE_TEST_DATA_DIR ${CMAKE_BINARY_DIR}/test-data/metasequoiaime)
    set(MSIME_CORE_TEST_TEMP_DIR ${CMAKE_BINARY_DIR}/test-data/tmp)
    file(MAKE_DIRECTORY ${MSIME_CORE_TEST_TEMP_DIR})
    # 所有 server-core 用例共用的环境：数据目录指向克隆出来的测试数据，钥匙串用测试专用的 service，
    # Aux 端口用测试专用的名字，临时文件落在构建目录里。直接运行测试程序时也要带上这组环境
# （或者用 ctest），否则凭证用例会去用户的登录钥匙串里建测试密钥。
    set(MSIME_CORE_TEST_ENV
        "METASEQUOIA_IME_DATA_DIR=${MSIME_CORE_TEST_DATA_DIR}"
        "METASEQUOIA_IME_TEST_TEMP=${MSIME_CORE_TEST_TEMP_DIR}"
        "METASEQUOIA_IME_LOG_DIR=${CMAKE_BINARY_DIR}/test-data/logs"
        "METASEQUOIA_IME_CREDENTIAL_SERVICE=com.metasequoiaime.credential-protection.ctest")

    add_test(NAME server_core_test_data
        COMMAND sh ${MSIME_CORE_MAC_TESTS_DIR}/prepare_test_data.sh ${MSIME_CORE_TEST_DATA_DIR} ${MSIME_REPO_ROOT})
    set_tests_properties(server_core_test_data PROPERTIES FIXTURES_SETUP server_core_data LABELS server-core)

    function(msime_core_test target)
        cmake_parse_arguments(ARG "" "" "SOURCES;LIBS;DEFS" ${ARGN})
        # config/ 调用 voice-input/voice_providers.cpp 里的 VoiceInput::*（产品里在 msime_voice 中）。
        # 测试不链接整个语音库，只把这一个纯逻辑的翻译单元编进来。
        add_executable(${target} ${ARG_SOURCES} ${MSIME_SERVER_DIR}/src/voice-input/voice_providers.cpp)
        target_include_directories(${target} PRIVATE ${MSIME_SERVER_DIR}/.. ${MSIME_SERVER_DIR} ${MSIME_SERVER_DIR}/src
            ${MSIME_CORE_MAC_TESTS_DIR}/include ${MSIME_ENGINE_DIR}/voice/include)
        target_compile_definitions(${target} PRIVATE ${ARG_DEFS})
        target_compile_options(${target} PRIVATE -include ${MSIME_CORE_MAC_TESTS_DIR}/win_test_compat.h)
        target_link_libraries(${target} PRIVATE msime_server_core ${ARG_LIBS})
        set_target_properties(${target} PROPERTIES CXX_STANDARD 17 RUNTIME_OUTPUT_DIRECTORY ${MSIME_SERVER_RUNTIME_DIR})
    endfunction()

    function(msime_core_add_test name target)
        add_test(NAME ${name} COMMAND ${target} ${ARGN})
        # 凭证密钥只进这个用例自己的钥匙串文件（每次 ctest 由 fixture 删掉重建），绝不碰登录钥匙串。
        # 每个可执行文件一份：钥匙串项的访问控制绑定创建它的程序，换个程序读会弹授权框。
        set(_env ${MSIME_CORE_TEST_ENV} "METASEQUOIA_IME_KEYCHAIN_PATH=${CMAKE_BINARY_DIR}/test-data/${name}.keychain-db"
            "METASEQUOIA_IME_AUX_PORT_NAME=com.metasequoiaime.inputmethod.MetasequoiaIME.aux.ctest.${name}")
        set_tests_properties(${name} PROPERTIES ENVIRONMENT "${_env}" FIXTURES_REQUIRED server_core_data
            TIMEOUT 300 LABELS server-core)
    endfunction()

    # 参考实现 MetasequoiaImeServerTests 中属于 server-core 的用例，原样编进一个可执行文件。
    set(MSIME_CORE_TEST_SOURCES
        test_ai_assistant_cache_key test_ai_assistant_cache test_ai_assistant_reply test_ai_assistant_request
        test_chat_cancellation test_ai_provider_store test_ai_translation test_jev_candidates
        test_aliyun_mt test_custom_translation test_niutrans_translation test_translation_gloss
        test_bilibili_translation test_candidate_translation_policy test_candidate_translation_page_visibility
        test_candidate_view_model test_candidate_commit_guard_policy
        test_candidate_mixed_english_preservation test_candidate_requery_policy test_candidate_rescore_budget
        test_candidate_mixed_candidates_policy test_candidate_interaction_latch_policy test_candidate_menu_placement
        test_dr_dict_lookup test_dr_dict_dock
        test_default_config_credentials test_candidate_wubi_code_hint_policy test_chinese_ascii_spacing_policy
        test_candidate_layout_limits test_candidate_ui_state test_candidate_size_estimator test_serial_task_runner test_shuangpin_preedit_display test_network_proxy
        test_kaomoji_sql test_emoji_query test_kaomoji_query test_jianpin_query
        test_candidate_skin_catalog_bases test_candidate_skin_catalog_border_image_vertical
        test_candidate_skin_catalog_colors test_candidate_skin_catalog_images
        test_candidate_skin_catalog_non_ascii_path test_candidate_skin_catalog_page_arrows
        test_candidate_skin_catalog_supports test_candidate_skin_catalog_toolbar_image
        test_candidate_skin_catalog_decoration_layouts
        test_diagnostic_log_naming
        test_config_template_merge test_config_non_ascii_path test_system_font_family
        test_dictionary_validation test_foreign_dictionary test_collocation_model test_neural_model test_lattice_model test_model_directory_watch test_dictionary_packs
        test_update_channel test_user_data_backup test_settings_performance
        test_remote_store test_sync_merge test_sync_service
        test_stats_aggregate test_stats_frame_decode test_stats_overview test_stats_store
        test_english_dictionary test_english_candidate_text_policy test_english_spelling test_non_ascii_path_contract test_dictionary_replay_non_ascii_path)
    set(_msime_core_test_files ${MSIME_CORE_TESTS_DIR}/portable/main.cpp)
    foreach(_name IN LISTS MSIME_CORE_TEST_SOURCES)
        # macOS 上需要改写的用例放在 tests/mac/core 下同名文件里（改动处带 macOS 注释），其余原样用参考实现的。
        if(EXISTS ${MSIME_CORE_MAC_TESTS_DIR}/${_name}.cpp)
            list(APPEND _msime_core_test_files ${MSIME_CORE_MAC_TESTS_DIR}/${_name}.cpp)
        else()
            list(APPEND _msime_core_test_files ${MSIME_CORE_TESTS_DIR}/src/${_name}.cpp)
        endif()
    endforeach()
    set(_msime_custom_shuangpin_example "${MSIME_REPO_ROOT}/../Ref/msime-windows/docs/custom-shuangpin.example.toml")
    if(EXISTS ${_msime_custom_shuangpin_example})
        list(APPEND _msime_core_test_files ${MSIME_CORE_TESTS_DIR}/src/test_custom_shuangpin.cpp)
    endif()
    msime_core_test(msime_server_core_tests
        SOURCES
            ${_msime_core_test_files}
            # 用例依赖、但属于别的模块的翻译单元：只编进测试，不进 msime_server_core。
            ${MSIME_SERVER_DIR}/src/session/engine_input_session.cpp
            ${MSIME_SERVER_DIR}/src/session/input_cadence.cpp
            ${MSIME_SERVER_DIR}/src/session/model_path_cache.cpp
            # MSIME_AI_ASSISTANT_TEST 打开 ai_assistant.cpp 里的测试钩子：测试里再编一份带这个宏的，
            # 链接器用它而不再从静态库里取 ai_assistant.o（参考实现同样把它直接编进测试）。
            ${MSIME_SERVER_DIR}/src/ai/ai_assistant.cpp
        DEFS
            MSIME_AI_ASSISTANT_TEST
            "MSIME_DEFAULT_CONFIG_PATH=\"${MSIME_REPO_ROOT}/resources/default_config/config.default.toml\""
            "MSIME_CUSTOM_SHUANGPIN_EXAMPLE_PATH=\"${_msime_custom_shuangpin_example}\""
            "MSIME_DICTIONARY_REPLAY_EXE=\"$<TARGET_FILE:MetasequoiaImeDictionaryReplay>\"")
    add_dependencies(msime_server_core_tests MetasequoiaImeDictionaryReplay)
    msime_core_add_test(server_core_tests msime_server_core_tests)

    # 繁简转换走真实的 OpenCC 字典（构建期生成的 .ocd2，拷到可执行文件旁的 assets/opencc）。
    msime_core_test(test_chinese_converter
        SOURCES ${MSIME_CORE_TESTS_DIR}/portable/main.cpp ${MSIME_CORE_TESTS_DIR}/src/test_chinese_converter.cpp)
    msime_core_add_test(chinese_converter test_chinese_converter)
    msime_core_test(test_traditional_conversion
        SOURCES ${MSIME_CORE_TESTS_DIR}/portable/main.cpp ${MSIME_CORE_TESTS_DIR}/src/test_traditional_conversion.cpp)
    msime_core_add_test(traditional_conversion test_traditional_conversion)

    # 进程 / 线程优先级：macOS 版（nice + Darwin 后台状态、QoS）。
    msime_core_test(test_process_priority SOURCES ${MSIME_CORE_MAC_TESTS_DIR}/test_process_priority_mac.cpp)
    msime_core_add_test(process_priority test_process_priority)
    set_tests_properties(process_priority PROPERTIES SKIP_RETURN_CODE 77)
    msime_core_test(test_thread_priority SOURCES ${MSIME_CORE_MAC_TESTS_DIR}/test_thread_priority_mac.cpp)
    msime_core_add_test(thread_priority test_thread_priority)
    set_tests_properties(thread_priority PROPERTIES SKIP_RETURN_CODE 77)

    # 真实联网的云输入冒烟测试（默认跳过，MSIME_NETWORK_TESTS=1 才发请求）。
    msime_core_test(test_cloud_ime_network SOURCES ${MSIME_CORE_MAC_TESTS_DIR}/test_cloud_ime_network.cpp)
    msime_core_add_test(cloud_ime_network test_cloud_ime_network)
    set_tests_properties(cloud_ime_network PROPERTIES SKIP_RETURN_CODE 77 LABELS "server-core;network")

    # 新增的 macOS 平台层：Aux 通道（跨进程 CFMessagePort）、凭证加密（钥匙串）、具名锁、
    # 加密原语、系统代理解析、剪贴板历史存储。
    msime_core_test(test_server_core_platform
        SOURCES ${MSIME_CORE_TESTS_DIR}/portable/main.cpp ${MSIME_CORE_MAC_TESTS_DIR}/test_platform_mac.cpp)
    msime_core_add_test(server_core_platform test_server_core_platform)
endif()
# ===================================================================================================
# server-core 测试结束
# ===================================================================================================

# ===================================================================================================
# input-pipeline 测试（负责人：input-pipeline）。进程内传输 + IMK 前端的端到端用例：
# 假的 IMK 客户端驱动 TextService，经真实的 server 线程、worker 线程与引擎跑在克隆出来的词库上
# （与 server-core 同一个准备脚本，输出到单独的目录；只读用户的真实数据目录）。
# ===================================================================================================
if(BUILD_TESTING AND TARGET msime_server_ipc)
    set(MSIME_PIPELINE_TEST_DATA_DIR ${CMAKE_BINARY_DIR}/test-data/pipeline-data)
    set(MSIME_PIPELINE_TEST_CONFIG_DIR ${CMAKE_BINARY_DIR}/test-data/pipeline-config)
    add_test(NAME input_pipeline_test_data
        COMMAND sh -c "sh '${MSIME_SERVER_DIR}/tests/mac/core/prepare_test_data.sh' '${MSIME_PIPELINE_TEST_DATA_DIR}' '${MSIME_REPO_ROOT}' && rm -rf '${MSIME_PIPELINE_TEST_CONFIG_DIR}' && mkdir -p '${MSIME_PIPELINE_TEST_CONFIG_DIR}' && cp '${MSIME_REPO_ROOT}/resources/default_config/config.default.toml' '${MSIME_PIPELINE_TEST_CONFIG_DIR}/config.toml' && cp '${MSIME_REPO_ROOT}/resources/default_config/config.default.toml' '${MSIME_PIPELINE_TEST_CONFIG_DIR}/config.default.toml'")
    set_tests_properties(input_pipeline_test_data PROPERTIES FIXTURES_SETUP input_pipeline_data)

    add_executable(msime_input_pipeline_e2e ${MSIME_REPO_ROOT}/macos/tests/e2e_pipeline_test.cpp
        ${MSIME_REPO_ROOT}/macos/tests/pipeline_main.mm
        ${MSIME_REPO_ROOT}/macos/src/imk/key_translation.cpp)
    target_link_libraries(msime_input_pipeline_e2e PRIVATE msime_tip_core)
    target_compile_options(msime_input_pipeline_e2e PRIVATE -Wno-nonportable-include-path)
    set_target_properties(msime_input_pipeline_e2e PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${MSIME_SERVER_RUNTIME_DIR})
    add_test(NAME input_pipeline_e2e COMMAND msime_input_pipeline_e2e)
    # 按键到候选窗画完的延迟，手工运行，不进 ctest。
    add_executable(bench_input_latency ${MSIME_REPO_ROOT}/macos/tests/bench_input_latency.mm)
    target_link_libraries(bench_input_latency PRIVATE msime_tip_core)
    target_compile_options(bench_input_latency PRIVATE -Wno-nonportable-include-path -fobjc-arc)
    set_target_properties(bench_input_latency PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${MSIME_SERVER_RUNTIME_DIR})
    # 在真实应用里打字的驱动，由 scripts/test-apps.py 调用；ctest 只核对用例与文档一致。
    add_executable(app_test_driver ${MSIME_REPO_ROOT}/macos/tests/app/app_test_driver.mm)
    target_compile_options(app_test_driver PRIVATE -fobjc-arc)
    target_link_libraries(app_test_driver PRIVATE "-framework AppKit" "-framework Carbon")
    set_target_properties(app_test_driver PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${MSIME_SERVER_RUNTIME_DIR})
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME app_test_catalog
        COMMAND ${Python3_EXECUTABLE} ${MSIME_REPO_ROOT}/scripts/test-apps.py --self-check)
    foreach(policy_test character_width_follows_language japanese_pair_punctuation)
        add_executable(test_${policy_test} ${MSIME_REPO_ROOT}/macos/tests/${policy_test}_test.cpp)
        target_include_directories(test_${policy_test} PRIVATE ${MSIME_REPO_ROOT}/macos/src)
        add_test(NAME ${policy_test} COMMAND test_${policy_test})
    endforeach()
    set_tests_properties(input_pipeline_e2e PROPERTIES
        FIXTURES_REQUIRED input_pipeline_data TIMEOUT 120
        ENVIRONMENT "METASEQUOIA_IME_LOG_DIR=${CMAKE_BINARY_DIR}/test-data/logs;METASEQUOIA_IME_DATA_DIR=${MSIME_PIPELINE_TEST_DATA_DIR};METASEQUOIA_IME_CONFIG_DIR=${MSIME_PIPELINE_TEST_CONFIG_DIR};METASEQUOIA_IME_AUX_PORT_NAME=com.metasequoiaime.inputmethod.MetasequoiaIME.aux.pipeline-test")
endif()
# ===================================================================================================
# input-pipeline 测试结束
# ===================================================================================================
