# emuera —— Emuera（ERB 脚本引擎）的 Qt6 + QML/C++ 移植
# Copyright (C) 2026  yigekuyou
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
cmake_minimum_required(VERSION 3.24)

project(eraengine VERSION 0.1 LANGUAGES CXX)

set(CMAKE_AUTOMOC ON)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(QT_QML_OUTPUT_DIRECTORY  ${CMAKE_BINARY_DIR})



# 动态（SHARED）QML 模块 —— 而不是静态库。
# 理由（Qt 文档《qt_add_qml_module》Target Structure / 《qt_add_library》）：
#   * 静态 QML 模块没有可部署的实体：类型注册代码会被链进宿主可执行文件，
#     别人 install 之后既没有 qmldir/插件可加载，也没法 import；
#   * SHARED 时 Qt 会生成「后端库 + 独立插件库 + qmldir/typeinfo」，install 到
#     QML 导入路径后，任何 QML 应用（不链接本工程）都能 import io.yigekuoyou.eraengine。
# 显式写 SHARED（不用关键字时「Qt 是共享库就建共享库」，但显式更明确）。
qt_add_library(eraengine SHARED)
# appemuera uses a few C++ helper types directly on Windows. Export all public
# symbols from the DLL so MSVC can resolve GuiManager's meta-object and the
# ResourceImageProvider constructor when linking the executable.
set_target_properties(eraengine PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
qt_add_qml_module(eraengine
    URI io.yigekuoyou.eraengine
    VERSION 1.0
    SOURCES eraengine.cpp eraengine.h eraengine_log.cpp eraengine_log.h
Config/config_loader.cpp
Config/config_loader.h
Config/i18n.cpp
Config/i18n.h
Content/csv_loader.cpp
Content/csv_loader_chara.cpp
Content/csv_loader.h
Content/erb_loader.cpp
Content/erb_loader.h
Content/encoding/text_encoding.cpp
Content/encoding/encoding_probe.cpp
Content/encoding/encoding_probe.h
Content/encoding/text_encoding.h
Content/constant_table.cpp
Content/constant_table.h
Content/csv_text_table.cpp
Content/csv_text_table.h
Content/erb_preprocessor.cpp
Content/erb_preprocessor.h

GameData/era_binary_data.cpp
GameData/era_binary_data.h
GameData/era_save_1808.cpp
GameData/era_save_1808.h
GameData/game_paths.cpp
GameData/game_paths.h
GameData/file_system_io.cpp
GameData/file_system_io.h
GameData/game_base_data.cpp
GameData/game_base_data.h
GameData/mt19937.cpp
GameData/mt19937.h

GameData/identifier_dictionary.cpp
GameData/identifier_dictionary.h

GameData/ast/expression_ast.cpp
GameData/ast/expression_ast.h
GameData/ast/csharp_identifier_names.h
GameData/ast/index_bounds.cpp
GameData/ast/index_bounds.h
GameData/ast/expression_evaluator.cpp
GameData/ast/expression_evaluator.h
GameData/ast/expression_lexer.cpp
GameData/ast/expression_lexer.h
GameData/ast/name_interner.cpp
GameData/ast/name_interner.h
GameData/ast/expression_parser.cpp
GameData/ast/expression_parser.h
GameData/ast/operand_type.h
GameData/ast/operator_table.h
GameData/ast/function_types.h
GameData/ast/parse_diagnostic.cpp
GameData/ast/parse_diagnostic.h
GameData/ast/strform_parser.cpp
GameData/ast/strform_parser.h
GameData/ast/argument_parser.cpp
GameData/ast/argument_parser.h
GameData/ast/variable_table.cpp
GameData/ast/variable_table.h
GameData/ast/user_function.cpp
GameData/ast/user_function.h
GameData/ast/word.h
GameData/ast/logical_line.h
GameData/ast/print_template.cpp
GameData/ast/print_template.h
GameData/ast/ast_builder.cpp
GameData/ast/ast_builder.h
GameData/ast/text_path.h


GameData/Variable/save_variable_map.cpp
GameData/Variable/save_variable_map.h
    GameData/Variable/variable_config.cpp
GameData/Variable/variable_config.h
GameData/Variable/variable_storage.cpp
GameData/Variable/variable_storage.h
GameData/Variable/variable_types.cpp
GameData/Variable/variable_types.h

GameProc/era_parse_table.cpp
GameProc/era_parse_table.h
GameProc/declaration_scan.cpp
GameProc/declaration_scan.h
GameProc/parse_checks.cpp
GameProc/parse_checks.h
GameProc/load_passes.cpp
GameProc/load_passes.h
GameProc/jump_markings.cpp
GameProc/jump_markings.h
GameProc/position_state.cpp
GameProc/position_state.h
GameProc/execution_engine.cpp
GameProc/execution_engine.h
# 扩展体系：五个单一职责组件 + 目录装配点
GameProc/extension_context.h
GameProc/extension_registry.h
GameProc/extension_ast_adapter.h
GameProc/extension_ast_adapter.cpp
GameProc/extension_dispatcher.h
GameProc/extension_dispatcher.cpp
GameProc/extension_save_adapter.h
GameProc/extension_save_adapter.cpp
GameProc/extension_catalog.h
GameProc/extension_catalog.cpp
GameProc/ee_extension.h
GameProc/ee_extension.cpp
GameProc/fork_extension.h
GameProc/fork_support.h
GameProc/fork_extension.cpp
GameProc/fork_em.cpp
GameProc/fork_xml.cpp
GameProc/fork_datatable.cpp
GameProc/script_runner.cpp
GameProc/script_runner.h
GameProc/process_state.cpp
GameProc/process_state.h
GameProc/script_processor.cpp
GameProc/script_processor.h
GameProc/system_state_machine.cpp
GameProc/system_state_machine.h
GameProc/system_status_manager.cpp
GameProc/system_status_manager.h
GameProc/user_defined_variable_data.cpp
GameProc/user_defined_variable_data.h

GameView/input_handler.cpp
GameView/input_handler.h
GameView/key_map.h
GameView/console_types.h
GameView/console_buffer.h
GameView/console_layout.cpp
GameView/console_layout.h
GameView/button_string_creator.cpp
GameView/button_string_creator.h
GameView/console_plane.cpp
GameView/console_plane.h
GameView/console_backend.cpp
GameView/console_backend.h
GameView/dbus_debug.cpp
GameView/dbus_debug.h
GameView/gui_manager.cpp
GameView/gui_manager.h
GameView/resource_image_provider.cpp
GameView/resource_image_provider.h
GameView/graphics_store.cpp
GameView/graphics_store.h
GameView/audio_pipeline_pool.cpp
GameView/audio_pipeline_pool.h
)

# Add QtConcurrent and OpenMP after the library is defined
find_package(ZLIB REQUIRED)
target_link_libraries(eraengine PRIVATE ZLIB::ZLIB)
if(ANDROID)
    target_sources(eraengine PRIVATE
        ${CMAKE_SOURCE_DIR}/src/platform/android_saf_paths.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/android_saf_paths.h)
    target_include_directories(eraengine PRIVATE ${CMAKE_SOURCE_DIR}/src/platform)
endif()
target_link_libraries(eraengine
    PRIVATE Qt6::Quick Qt6::Core Qt6::Quick Qt6::Widgets Qt6::Concurrent)
# 可选依赖（见顶层 CMakeLists.txt 的说明）：有则用，没有就静默降级。
if(TARGET Qt6::DBus)
    target_link_libraries(eraengine PRIVATE Qt6::DBus)
    target_compile_definitions(eraengine PRIVATE EMUERA_HAS_DBUS)
endif()
# Android's NDK OpenMP target links libomp.so, but androiddeployqt does not
# package that host runtime automatically. The engine has no OpenMP pragmas;
# keep it optional and disable it on Android to make the shared library load.
if(TARGET OpenMP::OpenMP_CXX AND NOT ANDROID)
    target_link_libraries(eraengine PRIVATE OpenMP::OpenMP_CXX)
endif()
target_include_directories(eraengine PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Config
    ${CMAKE_CURRENT_SOURCE_DIR}/Content
    ${CMAKE_CURRENT_SOURCE_DIR}/Content/encoding
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/ast
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/Function
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/Variable
    ${CMAKE_CURRENT_SOURCE_DIR}/GameProc
    ${CMAKE_CURRENT_SOURCE_DIR}/GameView
)
target_include_directories(eraengine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

# ---- 安装：把 io.yigekuoyou.eraengine 装成「可被其它 QML 应用 import」的模块 ----
# 依据 Qt 文档《qt_query_qml_module》（Example 一节）：一个 QML 模块的可部署部件是
#   ① 后端库  ② 插件库  ③ qmldir  ④ typeinfo  ⑤ QML_FILES / RESOURCES（本模块无）
# 目录约定（qml/<URI 路径> 就是使用方的 QML 导入路径）：
#   <prefix>/<libdir>/qml/io/yigekuoyou/eraengine/   ← qmldir / typeinfo / 插件
#   <prefix>/<libdir>/                               ← 后端库
# 使用方：
#   * 环境变量：QML_IMPORT_PATH=<prefix>/<libdir>/qml
#   * 或 CMake：qt_generate_deploy_qml_app_script() 默认就取 qml/ 这一层
#     （见 QT_DEPLOY_QML_DIR / QT_DEPLOY_PREFIX）。
include(GNUInstallDirs)
set(EMUERA_QML_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/qml"
    CACHE STRING "QML 模块安装目录（相对安装前缀；即使用方的 QML 导入路径根）")

qt_query_qml_module(eraengine
    URI module_uri
    TARGET_PATH module_target_path
    PLUGIN_TARGET module_plugin_target
    QMLDIR module_qmldir
    TYPEINFO module_typeinfo
    QML_FILES module_qml_files
    QML_FILES_DEPLOY_PATHS module_qml_deploy_paths
    RESOURCES module_resources
    RESOURCES_DEPLOY_PATHS module_resources_deploy_paths
)
set(em_eraengine_module_dir "${EMUERA_QML_INSTALL_DIR}/${module_target_path}")

# ① 后端库：别人链接它（C++ 侧）或由插件在运行期依赖它
set_target_properties(eraengine PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR})
install(TARGETS eraengine
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

# ② 插件库：与 qmldir 同目录（QML 引擎在这一层找 plugin）
if(module_plugin_target AND NOT module_plugin_target STREQUAL eraengine)
    install(TARGETS ${module_plugin_target}
        LIBRARY DESTINATION "${em_eraengine_module_dir}"
        RUNTIME DESTINATION "${em_eraengine_module_dir}")
    # 插件在 <libdir>/qml/<URI…>/ 下，后端库在 <libdir>：用 $ORIGIN 相对定位。
    # 不用绝对路径——绝对 RPATH 只在「配置时的 CMAKE_INSTALL_PREFIX」下正确，
    # 而 `cmake --install --prefix <别的目录>` 不会重写 RPATH。
    # （Windows 没有 RPATH，需把后端 DLL 放在 exe 旁或用 windeployqt，另行处理。）
    if(UNIX)
        file(RELATIVE_PATH em_plugin_rel
             "${CMAKE_INSTALL_PREFIX}/${em_eraengine_module_dir}"
             "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}")
        set_target_properties(${module_plugin_target} PROPERTIES
            INSTALL_RPATH "$ORIGIN/${em_plugin_rel}")
    endif()
endif()

# ③④ 模块元信息
install(FILES "${module_qmldir}" DESTINATION "${em_eraengine_module_dir}")
if(module_typeinfo)
    install(FILES "${module_typeinfo}" DESTINATION "${em_eraengine_module_dir}")
endif()

# ⑤ QML 文件与资源（本模块目前是纯 C++ 类型，两个列表为空；保留以备用）
list(LENGTH module_qml_files em_qml_count)
if(em_qml_count GREATER 0)
    math(EXPR em_qml_last "${em_qml_count} - 1")
    foreach(i RANGE 0 ${em_qml_last})
        list(GET module_qml_files ${i} em_qml_src)
        list(GET module_qml_deploy_paths ${i} em_qml_dst)
        get_filename_component(em_qml_name "${em_qml_dst}" NAME)
        get_filename_component(em_qml_subdir "${em_qml_dst}" DIRECTORY)
        install(FILES "${em_qml_src}"
            DESTINATION "${em_eraengine_module_dir}/${em_qml_subdir}"
            RENAME "${em_qml_name}")
    endforeach()
endif()
list(LENGTH module_resources em_res_count)
if(em_res_count GREATER 0)
    math(EXPR em_res_last "${em_res_count} - 1")
    foreach(i RANGE 0 ${em_res_last})
        list(GET module_resources ${i} em_res_src)
        list(GET module_resources_deploy_paths ${i} em_res_dst)
        get_filename_component(em_res_name "${em_res_dst}" NAME)
        get_filename_component(em_res_subdir "${em_res_dst}" DIRECTORY)
        install(FILES "${em_res_src}"
            DESTINATION "${em_eraengine_module_dir}/${em_res_subdir}"
            RENAME "${em_res_name}")
    endforeach()
endif()

# Keep warning policy explicit and compiler-specific.  Qt headers are included
# under the same policy as project code so new compatibility issues are visible.
    # 告警始终打开；「告警即错误」由 EMUERA_WARNINGS_AS_ERRORS（父作用域 option）决定
    if(MSVC)
        target_compile_options(eraengine PRIVATE /W4)
        if(EMUERA_WARNINGS_AS_ERRORS)
            target_compile_options(eraengine PRIVATE /WX)
        endif()
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(eraengine PRIVATE -Wall -Wextra -Wpedantic)
        if(EMUERA_WARNINGS_AS_ERRORS)
            target_compile_options(eraengine PRIVATE -Werror)
        endif()
    endif()

# ---------------------------------------------------------------------------
# Test executables
# ---------------------------------------------------------------------------

# 所有测试共享的 include 目录
set(ERAENGINE_TEST_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/Config
    ${CMAKE_CURRENT_SOURCE_DIR}/Content
    ${CMAKE_CURRENT_SOURCE_DIR}/Content/encoding
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/ast
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/Function
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/Variable
    ${CMAKE_CURRENT_SOURCE_DIR}/GameProc
    ${CMAKE_CURRENT_SOURCE_DIR}/GameView
)

# 声明一个测试可执行文件（默认不注册进 CTest）
function(eraengine_add_test target)
    add_executable(${target} test/${target}.cpp)
    target_link_libraries(${target} PRIVATE eraengine Qt6::Core Qt6::Qml Qt6::Quick Qt6::Widgets)
    target_include_directories(${target} PRIVATE ${ERAENGINE_TEST_INCLUDE_DIRS})
    if(EMUERA_WARNINGS_AS_ERRORS)
        if(MSVC)
            target_compile_options(${target} PRIVATE /W4 /WX)
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
            target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()
    endif()
endfunction()

if(EMUERA_BUILD_BENCHMARKS)
    eraengine_add_test(bench_variable_storage)
    eraengine_add_test(bench_sort_chara)
endif()

eraengine_add_test(test_sort_chara)
add_test(NAME test_sort_chara COMMAND test_sort_chara)

# 应用入口 / 完整流程测试
# test_cli 额外需要 DBus（外部输入通道：qdbus io.yigekuyou.emuera.testcli /testcli input 0）
eraengine_add_test(test_cli)
if(TARGET Qt6::DBus)
    target_link_libraries(test_cli PRIVATE Qt6::DBus)
    target_compile_definitions(test_cli PRIVATE EMUERA_HAS_DBUS)
endif()

# 纯单元测试（自包含、无需外部目录）
eraengine_add_test(test_era_parse_table)
eraengine_add_test(test_parse_table_ast)
eraengine_add_test(test_parse_checks)
eraengine_add_test(test_index_bounds)
add_test(NAME test_index_bounds COMMAND test_index_bounds)
eraengine_add_test(test_jump_markings)
add_test(NAME test_jump_markings COMMAND test_jump_markings)
eraengine_add_test(test_structure_pairing)
add_test(NAME test_structure_pairing COMMAND test_structure_pairing)
eraengine_add_test(test_position_state)
add_test(NAME test_position_state COMMAND test_position_state)
eraengine_add_test(test_goto_label_lookup)
add_test(NAME test_goto_label_lookup COMMAND test_goto_label_lookup)
eraengine_add_test(test_execution_chain)
eraengine_add_test(test_control_flow)
add_test(NAME test_control_flow COMMAND test_control_flow)
eraengine_add_test(test_portrait_flow)
add_test(NAME test_portrait_flow COMMAND test_portrait_flow)
eraengine_add_test(test_static_targets)
add_test(NAME test_static_targets COMMAND test_static_targets)
eraengine_add_test(test_console_backend)
eraengine_add_test(test_console_buttons)
eraengine_add_test(test_console_plane)
eraengine_add_test(test_gui_manager)
eraengine_add_test(test_resource_image)
eraengine_add_test(test_g_drawing)
add_test(NAME test_g_drawing COMMAND test_g_drawing)
eraengine_add_test(test_headless_text_measure)
add_test(NAME test_headless_text_measure COMMAND test_headless_text_measure)
eraengine_add_test(test_system_flow)
eraengine_add_test(test_input)
eraengine_add_test(test_key_map)
add_test(NAME test_key_map COMMAND test_key_map)
eraengine_add_test(test_statements)
eraengine_add_test(test_runtime_ref_cache)
add_test(NAME test_runtime_ref_cache COMMAND test_runtime_ref_cache)
eraengine_add_test(test_expression_system)
eraengine_add_test(test_expression_types)
# 刀 B1 护栏：条件的「是否需要执行位置」装载期定完（LogicalLine::conditionNeedsScope）
eraengine_add_test(test_condition_scope)
add_test(NAME test_condition_scope COMMAND test_condition_scope)
eraengine_add_test(test_builtin_functions)
eraengine_add_test(test_user_functions)
eraengine_add_test(test_tag_print_chain)
add_test(NAME test_tag_print_chain COMMAND $<TARGET_FILE:test_tag_print_chain>)
eraengine_add_test(test_argument_types)
eraengine_add_test(test_variable_table)
eraengine_add_test(test_variable_storage_matrix)
add_test(NAME test_variable_storage_matrix COMMAND $<TARGET_FILE:test_variable_storage_matrix>)
eraengine_add_test(test_private_scope_table)
add_test(NAME test_private_scope_table COMMAND test_private_scope_table)
eraengine_add_test(test_segment_scope)
add_test(NAME test_segment_scope COMMAND test_segment_scope)
# 数组形状的唯一事实（声明 -> VariableConfig）+ 各读者一致性（探针分歧表）
eraengine_add_test(test_array_shape)
add_test(NAME test_array_shape COMMAND test_array_shape)
# 数组指令的系统数组分派已迁到 test/example 组 41（ERB）：
#   $ test_cli test/example --script 41
# 容器的单一形态：每个存储键一条扁平槽位序列 + 唯一取址公式 + 角色 stride
eraengine_add_test(test_storage_form)
add_test(NAME test_storage_form COMMAND test_storage_form)
eraengine_add_test(test_chara_arena)
add_test(NAME test_chara_arena COMMAND test_chara_arena)
# 名字+下标 -> 整数存储的解析顺序（唯一解析点的护栏）
eraengine_add_test(test_name_locus)
add_test(NAME test_name_locus COMMAND test_name_locus)
# 名字 -> 字符串存储的解析顺序（与 IntLocus 同形的唯一解析点护栏）
eraengine_add_test(test_string_locus)
add_test(NAME test_string_locus COMMAND test_string_locus)
# 「谁的作用域」运行期护栏：形参绑定 / 默认值 / REF 别名不得用隐式当前帧解析
eraengine_add_test(test_scope_plumbing)
add_test(NAME test_scope_plumbing COMMAND test_scope_plumbing)
# 元素形参（`@F(A:0 = …)`）的**默认值**：语句 CALL 与式中调用两条绑定路径
# 必须给出同一结果（同一份声明两处实现，缺一半就会只在一条路上丢值）
eraengine_add_test(test_bind_defaults)
add_test(NAME test_bind_defaults COMMAND test_bind_defaults)
eraengine_add_test(test_erb_preprocessor)
eraengine_add_test(test_async_load)
eraengine_add_test(test_async_lifecycle)
add_test(NAME test_async_lifecycle COMMAND test_async_lifecycle)
eraengine_add_test(test_text_encoding)
eraengine_add_test(test_sjis_game)
eraengine_add_test(test_new_game)
eraengine_add_test(test_encoding_probe)
eraengine_add_test(test_file_case)
eraengine_add_test(test_game_base_data)
eraengine_add_test(test_variable_storage)
eraengine_add_test(test_load_snapshots)
add_test(NAME test_load_snapshots COMMAND test_load_snapshots)
eraengine_add_test(test_save_variable_map)
target_compile_definitions(test_save_variable_map PRIVATE ERA_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test")
add_test(NAME test_save_variable_map COMMAND test_save_variable_map)
# 种子无关性的直接证据：同一个测试在固定的非默认 QHash 种子下再跑一遍
#（默认条目 = 每进程随机种子；另有手工 QT_HASH_SEED=1/42 双跑，见任务报告）。
add_test(NAME test_save_variable_map_hashseed COMMAND test_save_variable_map)
set_tests_properties(test_save_variable_map_hashseed PROPERTIES ENVIRONMENT "QT_HASH_SEED=42")
eraengine_add_test(test_load_contracts)
add_test(NAME test_load_contracts COMMAND test_load_contracts)
# 诊断的产量与出口：test/example 自己必须装载干净（非法 ERB 会让断言悄悄不跑）、
# 加载期失效的行在运行期不许冒成看不懂的报错、TRYC 缺目标的告警必须限流。
eraengine_add_test(test_diagnostic_limits)
target_compile_definitions(test_diagnostic_limits PRIVATE
    ERA_TEST_EXAMPLE_DIR="${CMAKE_SOURCE_DIR}/test/example")
add_test(NAME test_diagnostic_limits COMMAND test_diagnostic_limits)
eraengine_add_test(test_era_binary_data)
target_compile_definitions(test_era_binary_data PRIVATE ERA_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test")
add_test(NAME test_era_binary_data COMMAND test_era_binary_data)
eraengine_add_test(test_variable_mutability)
eraengine_add_test(test_csv_name_tables)
eraengine_add_test(test_dir_tree)
eraengine_add_test(test_train_reset)
eraengine_add_test(test_ecd_command_coverage)
eraengine_add_test(test_print_template)
eraengine_add_test(test_extension_registry)
add_test(NAME test_extension_registry COMMAND test_extension_registry)
eraengine_add_test(test_audio_pipeline)
add_test(NAME test_audio_pipeline COMMAND test_audio_pipeline)
# 播放契约（不含声卡）：重复 PLAYBGM 必须重发 channelPlay、容量收缩只停被裁管线、
# reportFinished 的 0 号/越界边界、0 条 SE 管线时 PLAYSOUND 不假装在播。
eraengine_add_test(test_audio_pipeline_contracts)
add_test(NAME test_audio_pipeline_contracts COMMAND test_audio_pipeline_contracts)
eraengine_add_test(test_getconfig)
add_test(NAME test_getconfig COMMAND test_getconfig)
add_test(NAME test_print_template COMMAND test_print_template)
eraengine_add_test(test_ast_span)
target_link_libraries(test_ast_span PRIVATE Qt6::Test)
add_test(NAME test_ast_span COMMAND test_ast_span)
eraengine_add_test(test_parse_diagnostic)
target_link_libraries(test_parse_diagnostic PRIVATE Qt6::Test)
add_test(NAME test_parse_diagnostic COMMAND test_parse_diagnostic)
eraengine_add_test(test_print_whitespace)
target_link_libraries(test_print_whitespace PRIVATE Qt6::Test)
eraengine_add_test(test_image_layout)
add_test(NAME test_image_layout COMMAND test_image_layout)

# 需要外部目录参数的诊断/回归工具（编译校验，不进 CTest）
eraengine_add_test(test_erb_loader)
eraengine_add_test(test_expression_parsing)
eraengine_add_test(test_execution_engine)

# QML 侧测试（Qt Quick Test）：测 Console/ConsoleLine 的接线与呈现
if(TARGET Qt6::QuickTest)
    add_executable(test_qml_console test/test_qml_console.cpp)
    # eraengine 现在是**动态** QML 模块：链接后端库即完成类型注册，模块资源
    #（qmldir/typeinfo 的 qrc）随库一起加载，于是「按路径加载的 QML」也能
    # `import io.yigekuoyou.eraengine`。不再需要静态构建那套
    #「链接 eraengineplugin + Q_IMPORT_QML_PLUGIN」——Qt 文档《qt_import_qml_plugins》：
    # 该机制「只在 Qt 以静态方式构建时有效，非静态 Qt 下直接返回」。
    target_link_libraries(test_qml_console PRIVATE eraengine Qt6::QuickTest Qt6::Quick Qt6::Qml)
    target_include_directories(test_qml_console PRIVATE ${ERAENGINE_TEST_INCLUDE_DIRS})
    target_compile_definitions(test_qml_console PRIVATE
        QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test/qml"
        CONSOLE_QML_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../qml/Console.qml"
        EXAMPLE_RESOURCES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../test/example/resources")
    add_test(NAME test_qml_console
             COMMAND test_qml_console -input ${CMAKE_CURRENT_SOURCE_DIR}/test/qml)
    set_tests_properties(test_qml_console PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# Register all tests with CTest
add_test(NAME test_era_parse_table COMMAND test_era_parse_table)
add_test(NAME test_parse_table_ast COMMAND test_parse_table_ast)
add_test(NAME test_parse_checks COMMAND test_parse_checks)
add_test(NAME test_execution_chain COMMAND test_execution_chain)
add_test(NAME test_console_backend COMMAND test_console_backend)
add_test(NAME test_console_buttons COMMAND test_console_buttons)
add_test(NAME test_console_plane COMMAND test_console_plane)
add_test(NAME test_gui_manager COMMAND test_gui_manager)
add_test(NAME test_resource_image COMMAND test_resource_image)
add_test(NAME test_system_flow COMMAND test_system_flow)
add_test(NAME test_input COMMAND test_input)
add_test(NAME test_statements COMMAND test_statements)
add_test(NAME test_expression_system COMMAND test_expression_system)
add_test(NAME test_expression_types COMMAND test_expression_types)
add_test(NAME test_builtin_functions COMMAND test_builtin_functions)
add_test(NAME test_user_functions COMMAND test_user_functions)
add_test(NAME test_argument_types COMMAND test_argument_types)
add_test(NAME test_variable_table COMMAND test_variable_table)
add_test(NAME test_erb_preprocessor COMMAND test_erb_preprocessor)
add_test(NAME test_text_encoding COMMAND test_text_encoding)
add_test(NAME test_sjis_game COMMAND test_sjis_game)
add_test(NAME test_new_game COMMAND test_new_game)
add_test(NAME test_encoding_probe COMMAND test_encoding_probe)
add_test(NAME test_file_case COMMAND test_file_case)
add_test(NAME test_print_whitespace COMMAND test_print_whitespace)
add_test(NAME test_variable_mutability COMMAND test_variable_mutability)
add_test(NAME test_csv_name_tables COMMAND test_csv_name_tables)
add_test(NAME test_dir_tree COMMAND test_dir_tree)
add_test(NAME test_train_reset COMMAND test_train_reset)
add_test(NAME test_ecd_command_coverage COMMAND test_ecd_command_coverage)

# 诊断工具：导出全部装载告警
eraengine_add_test(dump_warnings)
# 护栏：dump_warnings 的参数形状（outFile 位置写开关 -> 报错而不是造垃圾文件）。
# 用 QProcess 跑真二进制：参数解析在 main 里，只有端到端才测得到「cwd 里没有新文件」。
eraengine_add_test(test_dump_warnings_args)
add_dependencies(test_dump_warnings_args dump_warnings)
add_test(NAME test_dump_warnings_args COMMAND test_dump_warnings_args)
set_tests_properties(test_dump_warnings_args PROPERTIES ENVIRONMENT "QT_FORCE_STDERR_LOGGING=1")
# 刀 56：异步装载的「零工作量」边界（只有 CSV / 空目录 / 空 ERB / 只有 .ERH /
# 1 个 ERB / 文件全被跳过）×（同步 / 异步）—— 完成信号恰好一次且不在 loadAsync
# 内同步发出，两条路径的输出与退出码逐字节一致。跑真二进制证明「返回了」。
eraengine_add_test(test_async_empty_dir)
add_dependencies(test_async_empty_dir dump_warnings)
add_test(NAME test_async_empty_dir COMMAND test_async_empty_dir)
# 工具：把游戏目录的文本文件规范化为 UTF-8（dry-run 缺省）
eraengine_add_test(text_convert)
eraengine_add_test(expr_probe)
# qdbug 桩：字符串赋值右值求值诊断（eraTW「種族：[ARGS]」根因复现）
eraengine_add_test(qdbug_probe)
# qdbug 桩：拍平行表导出（确定性顺序，供离线核对拍平是否保序）
eraengine_add_test(dump_lines)
target_compile_definitions(eraengine
    PRIVATE
$<$<NOT:$<CONFIG:Debug>>:QT_NO_DEBUG_OUTPUT>)

# ---------------------------------------------------------------------------
# 翻译（i18n）：用户可见文本的 .ts / .qm（含装载期告警，见 Config/i18n.h）。
#
# 源文本直接写在代码里（简体中文），运行期由 QTranslator 提供译文；
# 未提供 .qm 时 translate() 原样返回源文本，所以「未翻译」即「默认语言」。
#
#   默认关闭：不依赖 Qt Linguist 工具，未安装 lupdate/lrelease 也能构建。
#   开启：
#       cmake -DEMUERA_BUILD_TRANSLATIONS=ON …
#       ninja eraengine_lupdate     # 提取源文本到 i18n/*.ts
#       ninja eraengine_lrelease    # 编译 i18n/*.qm
#   生成的 .qm 打进 :/i18n/ 资源，installTranslators() 会自动加载。
# ---------------------------------------------------------------------------
option(EMUERA_BUILD_TRANSLATIONS "生成 i18n 翻译（需要 Qt Linguist 的 lupdate/lrelease）" OFF)
if(EMUERA_BUILD_TRANSLATIONS)
    find_package(Qt6 REQUIRED COMPONENTS LinguistTools)
    set(EMUERA_TS_FILES
        "${CMAKE_SOURCE_DIR}/i18n/emuera_en.ts"
        "${CMAKE_SOURCE_DIR}/i18n/emuera_ja.ts")
    # 源文本是简体中文（不是 Qt 默认的 en），显式声明以便 lupdate/lrelease 与
    # Qt Linguist 正确标注 <TS sourcelanguage>。
    set(EMUERA_LUPDATE_OPTIONS -source-language zh_CN)
    qt_add_lupdate(eraengine TS_FILES ${EMUERA_TS_FILES} OPTIONS ${EMUERA_LUPDATE_OPTIONS})
    qt_add_lrelease(eraengine TS_FILES ${EMUERA_TS_FILES}
        QM_FILES_OUTPUT_VARIABLE emuera_qm_files)
    # lrelease 把 .qm 写在构建目录（与 .ts 同级的相对输出落在 build/ 下）；
    # BASE 取构建目录，资源路径才是 :/i18n/emuera_<lang>.qm —— 与
    # installTranslators() 的查找位置一致。
    qt_add_resources(eraengine "emuera_translations"
        PREFIX "/i18n"
        BASE "${CMAKE_CURRENT_BINARY_DIR}"
        FILES ${emuera_qm_files})
endif()

eraengine_add_test(test_extension_roundtrip)
add_test(NAME test_extension_roundtrip COMMAND test_extension_roundtrip)
eraengine_add_test(test_loader_config_order)
add_test(NAME test_loader_config_order COMMAND test_loader_config_order)

# ---------------------------------------------------------------------------
# ERB 夹具角色闸门（test/check_erb_fixtures.py）
#
# test/example/ERB 下有一批「不写断言」的库文件（LIST/DIC 容器、分派器、探针、
# 装载层）。它们若只是存在、又没有任何带断言的文件引用，就等于空跑，却会被
# 覆盖率报告算成「已有用例执行」。此闸门要求这类文件显式登记在
# test/data/erb_fixture_roles.tsv 并被至少一个断言文件引用。
# ---------------------------------------------------------------------------
find_program(EMUERA_PYTHON3 NAMES python3)
if(EMUERA_PYTHON3)
    add_test(NAME test_erb_fixture_roles
             COMMAND ${EMUERA_PYTHON3} ${CMAKE_SOURCE_DIR}/test/check_erb_fixtures.py
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
else()
    message(WARNING "未找到 python3：跳过 ERB 夹具角色闸门（test_erb_fixture_roles）")
endif()

# 游戏用法边界统一由组67执行，复用现有runner。
find_program(EMUERA_BASH NAMES bash)
if(EMUERA_BASH)
    # ERB-observable contracts migrated from C++; internal assertions stay there.
    # Group 0 also exercises these in sequence to catch shared-state pollution.
    foreach(group IN ITEMS 0 5 7 40 41 42 43 44 45 47 48 55)
        add_test(NAME test_example_${group}
                 COMMAND ${CMAKE_COMMAND} -E env
                         "ERA_TEST_CLI=$<TARGET_FILE:test_cli>" "QT_QPA_PLATFORM=offscreen"
                         ${EMUERA_BASH} ${CMAKE_SOURCE_DIR}/test/run_example.sh ${group})
        set_tests_properties(test_example_${group} PROPERTIES TIMEOUT 120)
    endforeach()
    add_test(NAME test_image_flow
             COMMAND ${CMAKE_COMMAND} -E env
                     "ERA_TEST_CLI=$<TARGET_FILE:test_cli>" "QT_QPA_PLATFORM=offscreen"
                     ${EMUERA_BASH} ${CMAKE_SOURCE_DIR}/test/run_example.sh 32)
    set_tests_properties(test_image_flow PROPERTIES TIMEOUT 60)
    add_test(NAME test_clothes_preview
             COMMAND ${CMAKE_COMMAND} -E env
                     "ERA_TEST_CLI=$<TARGET_FILE:test_cli>" "QT_QPA_PLATFORM=offscreen"
                     ${EMUERA_BASH} ${CMAKE_SOURCE_DIR}/test/run_example.sh 71)
    set_tests_properties(test_clothes_preview PROPERTIES TIMEOUT 60)
    add_test(NAME test_train_buttons
             COMMAND ${CMAKE_COMMAND} -E env
                     "ERA_TEST_CLI=$<TARGET_FILE:test_cli>" "QT_QPA_PLATFORM=offscreen"
                     ${EMUERA_BASH} ${CMAKE_SOURCE_DIR}/test/run_example.sh 70)
    set_tests_properties(test_train_buttons PROPERTIES TIMEOUT 60)
    add_test(NAME test_usercom_variables
             COMMAND ${CMAKE_COMMAND} -E env
                     "ERA_TEST_CLI=$<TARGET_FILE:test_cli>" "QT_QPA_PLATFORM=offscreen"
                     ${EMUERA_BASH} ${CMAKE_SOURCE_DIR}/test/run_example.sh 69)
    set_tests_properties(test_usercom_variables PROPERTIES TIMEOUT 60)
    add_test(NAME test_train_save_flow
             COMMAND ${CMAKE_COMMAND} -E env
                     "ERA_TEST_CLI=$<TARGET_FILE:test_cli>" "QT_QPA_PLATFORM=offscreen"
                     ${EMUERA_BASH} ${CMAKE_SOURCE_DIR}/test/run_example.sh 68)
    set_tests_properties(test_train_save_flow PROPERTIES TIMEOUT 60)
    add_test(NAME test_game_semantics
             COMMAND ${CMAKE_COMMAND} -E env
                     "ERA_TEST_CLI=$<TARGET_FILE:test_cli>" "QT_QPA_PLATFORM=offscreen"
                     ${EMUERA_BASH} ${CMAKE_SOURCE_DIR}/test/run_example.sh 67)
    set_tests_properties(test_game_semantics PROPERTIES TIMEOUT 60)
    # 组39同时验证 XML/DT 的变量左值、数组输入输出与 RESULT(S) 赋值顺序。
    add_test(NAME test_xml_dt_variables
             COMMAND ${CMAKE_COMMAND} -E env
                     "ERA_TEST_CLI=$<TARGET_FILE:test_cli>" "QT_QPA_PLATFORM=offscreen"
                     ${EMUERA_BASH} ${CMAKE_SOURCE_DIR}/test/run_example.sh 39)
    set_tests_properties(test_xml_dt_variables PROPERTIES TIMEOUT 60)
endif()
