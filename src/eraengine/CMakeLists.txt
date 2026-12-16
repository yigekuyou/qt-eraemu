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
qt_add_library(eracoreqt SHARED)
set_target_properties(eracoreqt PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
target_link_libraries(eraengine PUBLIC eracoreqt)
target_compile_definitions(eracoreqt PUBLIC EMUERA_INSTRUCTION_TOKEN_BITS=${EMUERA_INSTRUCTION_TOKEN_BITS})
# appemuera uses a few C++ helper types directly on Windows. Export all public
# symbols from the DLL so MSVC can resolve GuiManager's meta-object and the
# ResourceImageProvider constructor when linking the executable.
set_target_properties(eraengine PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON)
qt_add_qml_module(eraengine
    URI io.yigekuoyou.eraengine
    VERSION 1.0
    SOURCES
    core_qml_types.h
    GameView/resource_image_provider.cpp
    GameView/resource_image_provider.h
    # 引擎根：应用门面 + 线程包装
    eraengine.cpp
    eraengine.h
    threaded_eraengine.cpp
    threaded_eraengine.h
    GameProc/system_status_manager.cpp
    GameProc/system_status_manager.h
    # 视图：控制台 / 调试 D-Bus
    GameView/button_string_creator.cpp
    GameView/button_string_creator.h
    GameView/console_backend.cpp
    GameView/console_backend.h
    GameView/console_buffer.h
    GameView/console_command.h
    GameView/console_layout.cpp
    GameView/console_layout.h
    GameView/console_plane.cpp
    GameView/console_plane.h
    GameView/console_types.h
    GameView/dbus_debug.cpp
    GameView/dbus_debug.h
    GameView/dbus_debug_csv.cpp
    GameView/dbus_debug_semantics.cpp
    GameView/effect_controller.cpp
    GameView/effect_controller.h
    GameView/gui_manager.cpp
    GameView/gui_manager.h
    GameView/key_map.h
    GameView/publication_mailbox.h
)

target_sources(eracoreqt PRIVATE
    eraengine_log.cpp
    eraengine_log.h

    # 配置与本地化
    Config/config_loader.cpp
    Config/config_loader.h
    Config/config_spec.cpp
    Config/config_spec.h
    Config/i18n.cpp
    Config/i18n.h

    # 内容装载：ERB/CSV/名字表/编码
    Content/constant_table.cpp
    Content/constant_table.h
    Content/csv_loader.cpp
    Content/csv_loader.h
    Content/csv_loader_chara.cpp
    Content/csv_text_table.cpp
    Content/csv_text_table.h
    Content/erb_loader.cpp
    Content/erb_loader.h
    Content/erb_loader_async.cpp
    Content/erb_preprocessor.cpp
    Content/erb_preprocessor.h

    # 编码探测与转换
    Content/encoding/encoding_probe.cpp
    Content/encoding/encoding_probe.h
    Content/encoding/text_encoding.cpp
    Content/encoding/text_encoding.h

    # 游戏数据：路径/文件/存档二进制/随机数/资源包
    GameData/era_binary_data.cpp
    GameData/era_binary_data.h
    GameData/era_save_1808.cpp
    GameData/era_save_1808.h
    GameData/file_system_io.cpp
    GameData/file_system_io.h
    GameData/game_base_data.cpp
    GameData/game_base_data.h
    GameData/game_paths.cpp
    GameData/game_paths.h
    GameData/mt19937.cpp
    GameData/mt19937.h
    GameData/resource_pack.cpp

    # AST · 数据模型（表达式树 / 逻辑行 / 词 / 名字表 / 打印模板）
    GameData/ast/model/expression_ast.cpp
    GameData/ast/model/expression_ast.h
    GameData/ast/model/logical_line.h
    GameData/ast/model/name_interner.cpp
    GameData/ast/model/name_interner.h
    GameData/ast/model/name_pool.h
    GameData/ast/model/operand_type.h
    GameData/ast/model/print_lines.h
    GameData/ast/model/print_template.cpp
    GameData/ast/model/print_template.h
    GameData/ast/model/string_compare.h
    GameData/ast/model/text_path.h
    GameData/ast/model/user_function.cpp
    GameData/ast/model/user_function.h
    GameData/ast/model/variable_access.h
    GameData/ast/model/word.h

    # AST · 词法与语法（lexer / parser / strform / 实参解析）
    GameData/ast/syntax/argument_parser.cpp
    GameData/ast/syntax/argument_parser.h
    GameData/ast/syntax/expression_lexer.cpp
    GameData/ast/syntax/expression_lexer.h
    GameData/ast/syntax/expression_parser.cpp
    GameData/ast/syntax/expression_parser.h
    GameData/ast/syntax/operator_table.h
    GameData/ast/syntax/strform_parser.cpp
    GameData/ast/syntax/strform_parser.h

    # AST · 由逻辑行构建 AST
    GameData/ast/build/ast_builder.cpp
    GameData/ast/build/ast_builder.h

    # AST · 表达式求值与下标检查
    GameData/ast/eval/expression_evaluator.cpp
    GameData/ast/eval/expression_evaluator.h
    GameData/ast/eval/index_bounds.cpp
    GameData/ast/eval/index_bounds.h

    # AST · 内建名表（函数签名 / 系统变量 / 符号常量 / 声明表）
    GameData/ast/tables/csharp_identifier_names.h
    GameData/ast/tables/function_types.h
    GameData/ast/tables/variable_table.cpp
    GameData/ast/tables/variable_table.h

    # AST · 诊断
    GameData/ast/diag/parse_diagnostic.cpp
    GameData/ast/diag/parse_diagnostic.h

    # 变量：类型/配置/存储/存档映射
    GameData/Variable/save_variable_map.cpp
    GameData/Variable/save_variable_map.h
    GameData/Variable/variable_config.cpp
    GameData/Variable/variable_config.h
    GameData/Variable/variable_storage.cpp
    GameData/Variable/variable_storage.h
    GameData/Variable/variable_storage_array.cpp
    GameData/Variable/variable_storage_chara.cpp
    GameData/Variable/variable_storage_detail.h
    GameData/Variable/variable_storage_locus.cpp
    GameData/Variable/variable_storage_reset.cpp
    GameData/Variable/variable_storage_scope.cpp
    GameData/Variable/variable_types.cpp
    GameData/Variable/variable_types.h

    # 过程：装载流水线 / IR / 执行 / 运行期状态
    GameProc/ast_analysis.cpp
    GameProc/ast_analysis.h
    GameProc/ast_optimizer.cpp
    GameProc/declaration_scan.cpp
    GameProc/declaration_scan.h
    GameProc/era_parse_table.cpp
    GameProc/era_parse_table.h
    GameProc/execution_engine.cpp
    GameProc/execution_engine.h
    GameProc/expression_ir.cpp
    GameProc/expression_ir.h
    GameProc/global_localization.cpp
    GameProc/instruction_ir.cpp
    GameProc/instruction_ir.h
    GameProc/ir_optimizer.cpp
    GameProc/ir_optimizer.h
    GameProc/jump_markings.cpp
    GameProc/node_id.h
    GameProc/primitive_op.h
    GameProc/source_table.h
    GameProc/jump_markings.h
    GameProc/load_passes.cpp
    GameProc/load_passes.h
    GameProc/parse_checks.cpp
    GameProc/parse_checks.h
    GameProc/position_state.cpp
    GameProc/position_state.h
    GameProc/print_execution.cpp
    GameProc/process_state.cpp
    GameProc/process_state.h
    GameProc/program_analysis.cpp
    GameProc/program_analysis.h
    GameProc/program_strings.cpp
    GameProc/program_values.cpp
    GameProc/runtime_domain.h
    GameProc/script_data.h
    GameProc/script_processor.cpp
    GameProc/script_processor.h
    GameProc/script_runner.cpp
    GameProc/script_runner.h
    GameProc/sql_provider.cpp
    GameProc/sql_provider.h
    GameProc/ssa_executor.cpp
    GameProc/ssa_executor.h
    GameProc/ssa_ir.cpp
    GameProc/ssa_ir.h
    GameProc/ssa_values.cpp
    GameProc/system_state_machine.cpp
    GameProc/system_state_machine.h
    GameProc/timing_samples.h
    GameProc/user_defined_variable_data.cpp
    GameProc/user_defined_variable_data.h

    GameView/audio_pipeline_pool.cpp
    GameView/audio_pipeline_pool.h
    GameView/graphics_store.cpp
    GameView/graphics_store.h
    GameView/image_operation_queue.cpp
    GameView/resource_image_store.cpp
    GameView/resource_image_store.h

    # 扩展：对外 API、装配骨架、EE/EM/SK/Qt/SQL 族指令实现
    Extension/ast_token.h
    Extension/ee_extension.cpp
    Extension/ee_extension.h
    Extension/extension_api.h
    Extension/extension_api_adapter.cpp
    Extension/extension_api_adapter.h
    Extension/extension_ast_adapter.cpp
    Extension/extension_ast_adapter.h
    Extension/extension_catalog.cpp
    Extension/extension_catalog.h
    Extension/extension_context.h
    Extension/extension_dispatcher.cpp
    Extension/extension_dispatcher.h
    Extension/extension_registry.h
    Extension/extension_save_adapter.cpp
    Extension/extension_save_adapter.h
    Extension/fork_datatable.cpp
    Extension/fork_em.cpp
    Extension/fork_extension.cpp
    Extension/fork_extension.h
    Extension/fork_qt.cpp
    Extension/fork_qt.h
    Extension/fork_sk.cpp
    Extension/fork_sk.h
    Extension/fork_sk_graphics.h
    Extension/fork_sk_method.h
    Extension/fork_sql.cpp
    Extension/fork_sql.h
    Extension/fork_support.h
    Extension/fork_xml.cpp
)

# Add QtConcurrent and OpenMP after the library is defined
find_package(ZLIB REQUIRED)
target_link_libraries(eraengine PRIVATE Qt6::Quick Qt6::Widgets Qt6::Concurrent Qt6::Sql)
target_link_libraries(eracoreqt PRIVATE ZLIB::ZLIB)
if(ANDROID)
    target_sources(eracoreqt PRIVATE
        ${CMAKE_SOURCE_DIR}/src/platform/android_saf_paths.cpp
        ${CMAKE_SOURCE_DIR}/src/platform/android_saf_paths.h)
    target_include_directories(eracoreqt PRIVATE ${CMAKE_SOURCE_DIR}/src/platform)
endif()
target_link_libraries(eracoreqt
    PRIVATE Qt6::Gui Qt6::Core Qt6::Concurrent Qt6::Sql)
# fork_qt 的性能探针用 GetProcessMemoryInfo 读工作集与峰值工作集。
if(WIN32)
    target_link_libraries(eracoreqt PRIVATE psapi)
endif()
# 可选依赖（见顶层 CMakeLists.txt 的说明）：有则用，没有就静默降级。
if(TARGET Qt6::DBus)
    target_link_libraries(eraengine PUBLIC Qt6::DBus)
    target_compile_definitions(eraengine PUBLIC EMUERA_HAS_DBUS)
endif()
# Android's NDK OpenMP target links libomp.so, but androiddeployqt does not
# package that host runtime automatically. The engine has no OpenMP pragmas;
# keep it optional and disable it on Android to make the shared library load.
if(TARGET OpenMP::OpenMP_CXX AND NOT ANDROID)
    target_link_libraries(eracoreqt PRIVATE OpenMP::OpenMP_CXX)
endif()
include(GNUInstallDirs)

set(engine_include_dirs
    ${CMAKE_CURRENT_SOURCE_DIR}/Config
    ${CMAKE_CURRENT_SOURCE_DIR}/Content
    ${CMAKE_CURRENT_SOURCE_DIR}/Content/encoding
    ${CMAKE_CURRENT_SOURCE_DIR}/Extension
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/ast/model
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/ast/syntax
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/ast/build
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/ast/eval
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/ast/tables
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/ast/diag
    ${CMAKE_CURRENT_SOURCE_DIR}/GameData/Variable
    ${CMAKE_CURRENT_SOURCE_DIR}/GameProc
    ${CMAKE_CURRENT_SOURCE_DIR}/GameView
)
target_include_directories(eraengine PRIVATE ${engine_include_dirs})
target_include_directories(eracoreqt PRIVATE ${engine_include_dirs})
target_include_directories(eracoreqt PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/eraengine>
)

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
set_target_properties(eraengine eracoreqt PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR})
if(UNIX AND NOT APPLE)
    set_target_properties(eraengine PROPERTIES INSTALL_RPATH "$ORIGIN")
endif()
install(TARGETS eraengine eracoreqt
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

# Public extension ABI. Internal GameProc headers stay private to the engine.
install(FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/Extension/extension_api.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Extension/ast_token.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/eraengine/Extension")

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
foreach(engine_target IN ITEMS eraengine eracoreqt)
    # 告警始终打开；「告警即错误」由 EMUERA_WARNINGS_AS_ERRORS（父作用域 option）决定
    if(MSVC)
        target_compile_options(${engine_target} PRIVATE /W4)
        if(EMUERA_WARNINGS_AS_ERRORS)
            target_compile_options(${engine_target} PRIVATE /WX)
        endif()
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(${engine_target} PRIVATE -Wall -Wextra -Wpedantic)
        if(EMUERA_WARNINGS_AS_ERRORS)
            target_compile_options(${engine_target} PRIVATE -Werror)
        endif()
    endif()
endforeach()

# ---------------------------------------------------------------------------
# 测试：分组与注册表见 tests.cmake（单一事实来源）
# ---------------------------------------------------------------------------
include(${CMAKE_CURRENT_SOURCE_DIR}/tests.cmake)

target_compile_definitions(eracoreqt PRIVATE $<$<NOT:$<CONFIG:Debug>>:QT_NO_DEBUG_OUTPUT>)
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
option(EMUERA_BUILD_TRANSLATIONS "生成 i18n 翻译（需要 Qt Linguist 的 lupdate/lrelease）" ON)
if(EMUERA_BUILD_TRANSLATIONS)
    find_package(Qt6 REQUIRED COMPONENTS LinguistTools)
    set(EMUERA_TS_FILES
        "${CMAKE_SOURCE_DIR}/i18n/emuera_en.ts"
        "${CMAKE_SOURCE_DIR}/i18n/emuera_ja.ts")
    # 源文本是简体中文（不是 Qt 默认的 en），显式声明以便 lupdate/lrelease 与
    # Qt Linguist 正确标注 <TS sourcelanguage>。
    set(EMUERA_LUPDATE_OPTIONS -source-language zh_CN)
    qt_add_lupdate(LUPDATE_TARGET eraengine_lupdate SOURCE_TARGETS eraengine eracoreqt appemuera TS_FILES ${EMUERA_TS_FILES} OPTIONS ${EMUERA_LUPDATE_OPTIONS})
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

