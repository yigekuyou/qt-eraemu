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
#
# LSP/MCP share one protocol library and the same eraengine frontend.
set(CMAKE_AUTOMOC ON)

add_library(eproto SHARED
    eproto/eproto_export.h
    eproto/json_rpc.cpp eproto/json_rpc.h
    eproto/erb_analyzer.cpp eproto/erb_analyzer.h
    eproto/lsp_server.cpp eproto/lsp_server.h
    eproto/mcp_server.cpp eproto/mcp_server.h
)
target_compile_definitions(eproto PRIVATE EPROTO_LIBRARY)
target_include_directories(eproto PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/eproto)
# Internal engine headers currently use short includes across these directories.
target_include_directories(eproto PRIVATE
    ${CMAKE_SOURCE_DIR}/src/eraengine/Content
    ${CMAKE_SOURCE_DIR}/src/eraengine/Content/encoding
    ${CMAKE_SOURCE_DIR}/src/eraengine/Extension
    ${CMAKE_SOURCE_DIR}/src/eraengine/GameData
    ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/ast/model
    ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/ast/syntax
    ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/ast/build
    ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/ast/eval
    ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/ast/tables
    ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/ast/diag
    ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/Variable
    ${CMAKE_SOURCE_DIR}/src/eraengine/GameProc
)
target_link_libraries(eproto PUBLIC Qt6::Core PRIVATE eraengine Qt6::Gui)
set_target_properties(eproto PROPERTIES
    VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR})

add_library(erbblocks_project STATIC
    erbblocks/project.cpp erbblocks/project.h)
target_link_libraries(erbblocks_project PUBLIC eproto Qt6::Core)
target_include_directories(erbblocks_project PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/erbblocks)

add_executable(erbblocks
    erbblocks/main.cpp erbblocks/editor_window.cpp erbblocks/editor_window.h)
target_link_libraries(erbblocks PRIVATE erbblocks_project Qt6::Widgets)

set(era_tool_targets eproto erbblocks_project erbblocks)
foreach(tool IN ITEMS eralsp eramcp)
    add_executable(${tool} ${tool}/main.cpp)
    target_link_libraries(${tool} PRIVATE eproto)
    list(APPEND era_tool_targets ${tool})
endforeach()

if(BUILD_TESTING)
    # 测试注册表（唯一事实来源）：名字 -> 标签。
    # 全部用 Qt Test 框架（QTEST_MAIN 自带入口），因此保持一文件一可执行；
    # 分组信息只在这里写一次，新增用例加一行即可。
    set(ERA_TOOL_TESTS
        test_erbblocks       "ERB 编辑器"
        test_eproto          "协议"
        test_erb_workspace   "工作区"
        test_lsp             "LSP"
        test_mcp             "MCP"
        test_transport       "传输")
    list(LENGTH ERA_TOOL_TESTS _tool_tests_len)
    math(EXPR _tool_tests_last "${_tool_tests_len} - 1")
    foreach(i RANGE 0 ${_tool_tests_last} 2)
        math(EXPR j "${i} + 1")
        list(GET ERA_TOOL_TESTS ${i} test)
        list(GET ERA_TOOL_TESTS ${j} label)
        add_executable(${test} test/${test}.cpp)
        target_link_libraries(${test} PRIVATE eproto Qt6::Test)
        add_test(NAME ${test} COMMAND ${test})
        set_tests_properties(${test} PROPERTIES LABELS "${label}")
        if(test STREQUAL "test_erbblocks")
            target_link_libraries(${test} PRIVATE erbblocks_project)
        elseif(test STREQUAL "test_transport")
            # 端到端：两个真实服务进程之间的传输
            add_dependencies(${test} eralsp eramcp)
        elseif(test STREQUAL "test_eproto")
            # 直接对照引擎侧（EraParseTable / VariableTable）：同一份夹具
            # 既要走分析器，也要走引擎装载，两侧结论必须一致。
            target_include_directories(${test} PRIVATE
                ${CMAKE_SOURCE_DIR}/src/eraengine/Content
                ${CMAKE_SOURCE_DIR}/src/eraengine/Content/encoding
                ${CMAKE_SOURCE_DIR}/src/eraengine/Extension
                ${CMAKE_SOURCE_DIR}/src/eraengine/GameData
                ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/ast/model
                ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/ast/syntax
                ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/ast/build
                ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/ast/eval
                ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/ast/tables
                ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/ast/diag
                ${CMAKE_SOURCE_DIR}/src/eraengine/GameData/Variable
                ${CMAKE_SOURCE_DIR}/src/eraengine/GameProc
            )
            target_link_libraries(${test} PRIVATE eraengine Qt6::Gui)
        endif()
        list(APPEND era_tool_targets ${test})
    endforeach()
endif()

foreach(t IN LISTS era_tool_targets)
    if(MSVC)
        target_compile_options(${t} PRIVATE /W4)
        if(EMUERA_WARNINGS_AS_ERRORS)
            target_compile_options(${t} PRIVATE /WX)
        endif()
    elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        target_compile_options(${t} PRIVATE -Wall -Wextra -Wpedantic)
        if(EMUERA_WARNINGS_AS_ERRORS)
            target_compile_options(${t} PRIVATE -Werror)
        endif()
    endif()
endforeach()

include(GNUInstallDirs)
if(UNIX)
    if(APPLE)
        set(era_origin "@loader_path")
    else()
        set(era_origin "$ORIGIN")
    endif()
    file(RELATIVE_PATH era_lib_relative
        "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}"
        "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}")
    set_target_properties(eralsp eramcp erbblocks PROPERTIES
        INSTALL_RPATH "${era_origin}/${era_lib_relative}")
    set_target_properties(eproto PROPERTIES INSTALL_RPATH "${era_origin}")
endif()
install(TARGETS eralsp eramcp erbblocks RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS eproto
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
