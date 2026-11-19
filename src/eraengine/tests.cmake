# ---------------------------------------------------------------------------
# 引擎侧测试注册表（唯一事实来源）
#
# 以前每个用例都要在 CMakeLists 里成对写 `eraengine_add_test(x)` + `add_test(...)`，
# 380 多行注册语句夹在库、QML 模块、安装规则之间，无法回答「一共有几组测试」。
# 现在只有两种声明：
#
#   eraengine_test_suite(<组> LABEL <中文标签>)   一组 = 一个可执行 + 一个 ctest 条目
#   eraengine_test_single(<名> LABEL <标签> ...) 需要独立进程语义的用例（CLI / QML）
#
# 组成员写在 test/suite_<组>.cpp 的文件头（谁在里面一目了然，改动也在同一处）。
# 新增脚本级断言不要再加 C++ 用例：能写成 ERB 的进 test/example（见 test/README.md）。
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

# 一个测试可执行文件的编译设置（用例、组、诊断工具共用）
function(eraengine_test_target target)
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

# 组：test/suite_<name>.cpp -> 可执行 suite_<name> -> ctest 条目 suite_<name>
function(eraengine_test_suite name label)
    set(target suite_${name})
    eraengine_test_target(${target})
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES LABELS "${label}")
    # 少数组需要夹具根目录 / 依赖的诊断二进制：集中在这里，不再散落到成员附近。
    if(name STREQUAL "loader")
        target_compile_definitions(${target} PRIVATE
            ERA_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test")
        add_dependencies(${target} dump_warnings)
        set_tests_properties(${target} PROPERTIES
            ENVIRONMENT "QT_FORCE_STDERR_LOGGING=1")
    elseif(name STREQUAL "parse")
        target_compile_definitions(${target} PRIVATE
            ERA_TEST_EXAMPLE_DIR="${CMAKE_SOURCE_DIR}/test/example")
    endif()
endfunction()

# 独立用例：必须在自己的进程里跑（argv、DBus、QML 引擎、Qt Quick Test、性能）。
function(eraengine_test_single name label)
    set(target ${name})
    if(NOT TARGET ${target})
        eraengine_test_target(${target})
    endif()
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES LABELS "${label}")
endfunction()

# --- 组：一个子系统一个可执行 ----------------------------------------------
eraengine_test_suite(storage   "存储")
eraengine_test_suite(scope     "作用域")
eraengine_test_suite(flow      "控制流")
eraengine_test_suite(language  "语言语义")
eraengine_test_suite(parse     "解析诊断")
eraengine_test_suite(loader    "装载")
eraengine_test_suite(encoding  "编码")
eraengine_test_suite(csv       "CSV")
eraengine_test_suite(console   "控制台视图")
eraengine_test_suite(system    "系统流程")
eraengine_test_suite(audio     "音频")
eraengine_test_suite(extension "扩展")

# --- 独立用例：进程语义不可合并 --------------------------------------------
# 应用入口 / 完整流程（DBus 外部输入通道：qdbus io.yigekuyou.emuera.testcli /testcli input 0）
eraengine_test_target(test_cli)
if(TARGET Qt6::DBus)
    target_link_libraries(test_cli PRIVATE Qt6::DBus)
    target_compile_definitions(test_cli PRIVATE EMUERA_HAS_DBUS)
endif()
# 不注册进 CTest：它要求一个游戏目录参数，由 test_example_* 用 $<TARGET_FILE:test_cli>
# 驱动（脚本级断言都在 ERB 场景里，CLI 只是被驱动的宿主）。

# QML 侧（Qt Quick Test）：Console/ConsoleLine 的接线与呈现
if(TARGET Qt6::QuickTest)
    add_executable(test_qml_console test/test_qml_console.cpp)
    emuera_add_effect_shaders(test_qml_console)
    if(TARGET Qt6::ShaderTools)
        target_compile_definitions(test_qml_console PRIVATE EMUERA_TEST_HAS_EFFECT_SHADERS)
    endif()
    # eraengine 是**动态** QML 模块：链接后端库即完成类型注册，模块资源
    # （qmldir/typeinfo 的 qrc）随库一起加载，于是「按路径加载的 QML」也能
    # `import io.yigekuoyou.eraengine`。静态构建那套 Q_IMPORT_QML_PLUGIN 在
    # 非静态 Qt 下不生效（Qt 文档《qt_import_qml_plugins》）。
    target_link_libraries(test_qml_console PRIVATE eraengine Qt6::QuickTest Qt6::Quick Qt6::Qml)
    target_include_directories(test_qml_console PRIVATE ${ERAENGINE_TEST_INCLUDE_DIRS})
    target_compile_definitions(test_qml_console PRIVATE
        QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test/qml"
        CONSOLE_QML_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../qml/Console.qml"
        EFFECT_QML_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../qml"
        EXAMPLE_RESOURCES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../test/example/resources")
    add_test(NAME test_qml_console
             COMMAND test_qml_console -input ${CMAKE_CURRENT_SOURCE_DIR}/test/qml)
    set_tests_properties(test_qml_console PROPERTIES
        LABELS "QML" ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# Qt Test 框架的两个用例（QTEST_MAIN 自带入口，不能并进组）
eraengine_test_target(test_ast_span)
target_link_libraries(test_ast_span PRIVATE Qt6::Test)
eraengine_test_single(test_ast_span "解析诊断")
eraengine_test_target(test_parse_diagnostic)
target_link_libraries(test_parse_diagnostic PRIVATE Qt6::Test)
eraengine_test_single(test_parse_diagnostic "解析诊断")

# 绘图：需要 QGuiApplication（组里的用例都是 QCoreApplication）
eraengine_test_target(test_g_drawing)
eraengine_test_single(test_g_drawing "绘图")
set_tests_properties(test_g_drawing PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

# 存档变量映射：单跑 70 s 量级，且要以第二个 hash 种子再跑一遍同一二进制
eraengine_test_target(test_save_variable_map)
target_compile_definitions(test_save_variable_map PRIVATE
    ERA_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test")
eraengine_test_single(test_save_variable_map "存储")
add_test(NAME test_save_variable_map_hashseed COMMAND test_save_variable_map)
set_tests_properties(test_save_variable_map_hashseed PROPERTIES
    LABELS "存储" ENVIRONMENT "QT_HASH_SEED=42")

# SORTCHARA 的角色排序已整体迁到 ERB（test/example/ERB/31_SORTCHARA.ERB）：
# 造角色 -> 设键 -> 排序 -> 读回位置，全程脚本可见，不需要 C++ 用例。
# 声明元数据（#DIM CHARADATA 的维度/元素数）由 suite_storage 的数组形状护栏守。

# --- 需要外部目录参数的诊断程序：编译校验，不进 CTest ----------------------
eraengine_test_target(test_erb_loader)
eraengine_test_target(test_expression_parsing)
eraengine_test_target(test_async_load)

# --- 诊断 / 基准工具（不是测试，不注册进 CTest）----------------------------
if(EMUERA_BUILD_BENCHMARKS)
    eraengine_test_target(bench_variable_storage)
    eraengine_test_target(bench_sort_chara)
endif()
# 导出全部装载告警（被 suite_loader 以 QProcess 调用，必须存在）
eraengine_test_target(dump_warnings)
# 把游戏目录的文本文件规范化为 UTF-8（dry-run 缺省）
eraengine_test_target(text_convert)
eraengine_test_target(expr_probe)
# qdbug 桩：字符串赋值右值求值诊断（eraTW「種族：[ARGS]」根因复现）
eraengine_test_target(qdbug_probe)
# qdbug 桩：拍平行表导出（确定性顺序，供离线核对拍平是否保序）
eraengine_test_target(dump_lines)
# ---------------------------------------------------------------------------
# ERB 场景（test/example）：脚本级断言的唯一主场
#
# 能写成 ERB 的契约不再写 C++ 用例——表达式、语句、控制流、内置函数、显示层
# 这些「脚本看得见」的行为，在 example 场景里断言更快、更好读，也顺带保住
# `python3 test/gen_coverage.py` 的命令覆盖率口径。场景清单的唯一事实来源是
# test/example_groups.tsv；这里的数量常量必须与它同步（check-groups 会把关）。
# ---------------------------------------------------------------------------
set(EMUERA_EXAMPLE_SCENES 32)

find_program(EMUERA_PYTHON3 NAMES python3)
find_program(EMUERA_BASH NAMES bash)
if(BUILD_TESTING AND EMUERA_PYTHON3 AND EMUERA_BASH AND NOT ANDROID)
    # 每个场景跑一次；手工的 0/--all 聚合不重复注册，ctest 不会跑整套两遍。
    foreach(example_scene RANGE 1 ${EMUERA_EXAMPLE_SCENES})
        add_test(NAME test_example_${example_scene}
            COMMAND ${CMAKE_COMMAND} -E env
                "ERA_TEST_CLI=$<TARGET_FILE:test_cli>" "QT_QPA_PLATFORM=offscreen"
                ${EMUERA_BASH} ${CMAKE_SOURCE_DIR}/test/run_example.sh ${example_scene}
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
        set_tests_properties(test_example_${example_scene} PROPERTIES
            LABELS "示例脚本" RESOURCE_LOCK example_fixture)
    endforeach()
    add_test(NAME test_example_runner
        COMMAND ${EMUERA_PYTHON3} ${CMAKE_SOURCE_DIR}/test/test_example_runner.py $<TARGET_FILE:test_cli>
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(test_example_runner PROPERTIES LABELS "示例脚本")

    # ERB 夹具角色闸门（test/check_erb_fixtures.py）：不写断言的库文件必须登记
    # 在 test/data/erb_fixture_roles.tsv 并被至少一个断言文件引用。
    add_test(NAME test_erb_fixture_roles
             COMMAND ${EMUERA_PYTHON3} ${CMAKE_SOURCE_DIR}/test/check_erb_fixtures.py
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(test_erb_fixture_roles PROPERTIES LABELS "示例脚本")
else()
    message(WARNING "未找到 python3/bash：跳过 ERB 场景与夹具角色闸门")
endif()
