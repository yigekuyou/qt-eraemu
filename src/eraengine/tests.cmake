# 引擎兼容性测试、Qt Quick Test 与独立诊断工具。

set(ERAENGINE_TEST_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}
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

# 一个测试可执行文件的编译设置（用例、组、诊断工具共用）
function(eraengine_test_target target)
    if(ARGC EQUAL 2)
        add_executable(${target} "${ARGV1}")
    else()
        add_executable(${target} test/${target}.cpp)
    endif()
    target_link_libraries(${target} PRIVATE eraengine Qt6::Core Qt6::Qml Qt6::Quick Qt6::Widgets Qt6::Sql)
    target_include_directories(${target} PRIVATE ${ERAENGINE_TEST_INCLUDE_DIRS})
    if(EMUERA_WARNINGS_AS_ERRORS)
        if(MSVC)
            target_compile_options(${target} PRIVATE /W4 /WX)
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
            target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror)
        endif()
    endif()
endfunction()

# 应用入口 / 完整流程（DBus 外部输入通道：qdbus io.yigekuyou.emuera.testcli /testcli input 0）
eraengine_test_target(test_cli)
# 会话类声明在 test/test_cli.h（Q_OBJECT），test_unified 也直接编入同一份源码。
target_sources(test_cli PRIVATE test/test_cli.h)
if(TARGET Qt6::DBus)
    target_link_libraries(test_cli PRIVATE Qt6::DBus)
    target_compile_definitions(test_cli PRIVATE EMUERA_HAS_DBUS)
endif()
# test_unified 和它启动的 Python 契约使用此宿主。

# QML 侧（Qt Quick Test）：Console/ConsoleLine 的接线与呈现
if(BUILD_TESTING AND NOT ANDROID AND TARGET Qt6::QuickTest)
    add_executable(test_qml_console test/test_qml_console.cpp)
    emuera_add_effect_shaders(test_qml_console)
    if(TARGET Qt6::ShaderTools)
        target_compile_definitions(test_qml_console PRIVATE EMUERA_TEST_HAS_EFFECT_SHADERS)
    endif()
    # eraengine 是**动态** QML 模块：链接后端库即完成类型注册，模块资源
    # （qmldir/typeinfo 的 qrc）随库一起加载，于是「按路径加载的 QML」也能
    # `import io.yigekuoyou.eraengine`。静态构建那套 Q_IMPORT_QML_PLUGIN 在
    # 非静态 Qt 下不生效（Qt 文档《qt_import_qml_plugins》）。
    # eraengine 把 Qt6::Sql 链成 PRIVATE，而 test_qml_console 经 eraengine.h →
    # execution_engine.h → sql_provider.h 间接含 <QSqlDatabase>，必须显式补上
    # （eraengine_test_target() 里所有测试目标本来就都显式链了 Qt6::Sql）。
    target_link_libraries(test_qml_console PRIVATE eraengine Qt6::QuickTest Qt6::Quick Qt6::Qml Qt6::Sql)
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

# 图片 provider 的独立性能工具，可用 --check 执行小规模校验。
add_executable(bench_generated_images ${CMAKE_SOURCE_DIR}/test/example/generated_images/bench.cpp)
target_include_directories(bench_generated_images PRIVATE ${ERAENGINE_TEST_INCLUDE_DIRS})
target_link_libraries(bench_generated_images PRIVATE eraengine Qt6::Quick)

# --- 诊断 / 基准工具（不是测试，不注册进 CTest）----------------------------
if(EMUERA_BUILD_BENCHMARKS)
    eraengine_test_target(bench_variable_storage)
    eraengine_test_target(bench_sort_chara)
    eraengine_test_target(bench_script_flow)
    eraengine_test_target(bench_print)
    eraengine_test_target(test_publication_thread)
    if(BUILD_TESTING AND NOT ANDROID)
        add_test(NAME test_publication_thread COMMAND test_publication_thread)
        set_tests_properties(test_publication_thread PROPERTIES
            LABELS "QML" ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 45)
    endif()
    # SSA 多线程执行器：线性化程序的整型语义 + 提交/复核协议（TSan 友好）。
    eraengine_test_target(test_ssa_executor)
    add_test(NAME test_ssa_executor COMMAND test_ssa_executor)
    set_tests_properties(test_ssa_executor PROPERTIES LABELS "SSA")
    # 复合 token 的降级契约：展开成有序原语序列 + 折叠回运行期结构。
    eraengine_test_target(test_instruction_primitives)
    add_test(NAME test_instruction_primitives COMMAND test_instruction_primitives)
    set_tests_properties(test_instruction_primitives PROPERTIES LABELS "IR")
    eraengine_test_target(bench_gui_thread)
    target_compile_definitions(bench_gui_thread PRIVATE
        CONSOLE_QML_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../qml/Console.qml")
endif()
# 导出全部装载告警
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
# test/example_groups.tsv。
# ---------------------------------------------------------------------------
if(BUILD_TESTING AND NOT ANDROID)
    find_program(EMUERA_PYTHON3 NAMES python3)
    if(NOT EMUERA_PYTHON3)
        message(WARNING "未找到 python3：跳过 ERB 场景与夹具角色闸门")
    endif()
endif()
if(BUILD_TESTING AND NOT ANDROID AND EMUERA_PYTHON3)
    # 脚本级检查的**唯一** ctest 条目：文档闸门（doc_smoke / 章节 / 覆盖率 /
    # 示例注解 / 夹具角色 / 已知缺陷）+ 场景 1..N + 输入通道，一次跑完。
    # 细分见 test_unified --list；只跑一部分用 --only <名字片段>。
    eraengine_test_target(test_unified)
    add_dependencies(test_unified test_cli)
    # 统一入口直接持有 local::test_cli：同一进程里跑场景，不起子进程、不走 D-Bus。
    # 因此把 test_cli.cpp 编进本目标（用 EMUERA_TEST_CLI_NO_MAIN 去掉它的 main）。
    target_sources(test_unified PRIVATE test/test_cli.cpp test/test_cli.h)
    target_compile_definitions(test_unified PRIVATE EMUERA_TEST_CLI_NO_MAIN)
    if(TARGET Qt6::DBus)
        target_link_libraries(test_unified PRIVATE Qt6::DBus)
        target_compile_definitions(test_unified PRIVATE EMUERA_HAS_DBUS)
    endif()
    target_compile_definitions(test_unified PRIVATE
        EMUERA_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    # Python 场景契约从子进程输出中匹配 Qt 的 [era.error] 诊断。
    add_test(NAME test_unified
        COMMAND ${CMAKE_COMMAND} -E env
            "ERA_TEST_CLI=$<TARGET_FILE:test_cli>"
            "QT_QPA_PLATFORM=offscreen"
            "QT_FORCE_STDERR_LOGGING=1"
            $<TARGET_FILE:test_unified>)
    set_tests_properties(test_unified PROPERTIES
        LABELS "示例脚本" TIMEOUT 3600)
endif()
