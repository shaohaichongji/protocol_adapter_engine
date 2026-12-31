cmake_minimum_required(VERSION 3.25...4.4)

project(
    ProtocolAdapterEngine
    VERSION 0.2.0
    DESCRIPTION "Configuration-driven industrial binary and ASCII protocol adapter engine"
    LANGUAGES C CXX
)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(PAE_BUILD_LAB "Build the isolated v142 / Qt 5.13 Lab instead of the SDK" OFF)
option(PAE_BUILD_TESTING "Build offline contract tests and isolated test instrumentation" OFF)
option(PAE_BUILD_TOOLS "Build the offline protocol conformance tool" OFF)
option(PAE_BUILD_EXAMPLES "Build public API examples" OFF)
option(PAE_ENABLE_YAML "Enable the YAML authoring frontend" ON)

# 旧 Lab 和独立的历史验证目标使用隔离构建树；不改变正式 SDK 的配置。
set(pae_legacy OFF)
if(PAE_BUILD_LAB OR PAE_BUILD_PROTOCOL_LAB_UI OR PAE_BUILD_PROTOCOL_LAB OR
   PAE_LEGACY_EXPERIMENT)
    set(pae_legacy ON)
    set(CMAKE_CXX_STANDARD 17)
else()
    set(CMAKE_CXX_STANDARD 20)
    option(BUILD_SHARED_LIBS "Build the public PAE SDK as a dynamic library" ON)
    # 构建树内的演示程序和测试使用同目录 DLL；不修改本机 PATH。
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(
    PAE_MSVC_RUNTIME_LIBRARY
    "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL"
    CACHE STRING
    "MSVC runtime used by PAE targets; Windows SDK packages use /MDd for Debug and /MD for Release"
)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "${PAE_MSVC_RUNTIME_LIBRARY}")
endif()

if(PAE_BUILD_TESTING)
    enable_testing()
endif()

add_library(pae_project_options INTERFACE)
add_library(pae::project_options ALIAS pae_project_options)
target_compile_features(pae_project_options INTERFACE cxx_std_${CMAKE_CXX_STANDARD})

if(MSVC)
    target_compile_options(
        pae_project_options
        INTERFACE
            /W4
            /permissive-
            /source-charset:utf-8
            /execution-charset:utf-8
            /Zc:__cplusplus
    )
else()
    target_compile_options(
        pae_project_options
        INTERFACE
            -Wall
            -Wextra
            -Wpedantic
            -Wconversion
            -Wsign-conversion
    )
endif()

if(pae_legacy)
    include(cmake/PaeLegacyBuild.cmake)
else()
    # 一次构建包含全部受支持的 Schema；配置是否可用由它声明的版本决定。
    # 以下变量仅供现有测试选择相应契约，不向 SDK 消费者传播。
    set(PAE_ENABLE_SCHEMA_V05_COMPILER ON)
    set(PAE_ENABLE_SCHEMA_V06_CRC_COMPILER ON)
    set(PAE_ENABLE_SCHEMA_V07_LENGTH_COMPILER ON)
    set(PAE_ENABLE_SCHEMA_V08_VARIABLE_COMPILER ON)
    set(PAE_ENABLE_SCHEMA_V09_STREAM_FRAMING ON)
    set(PAE_ENABLE_SCHEMA_V10_ASCII_TEXT_CODEC ON)
    set(PAE_ENABLE_SCHEMA_V11_ASCII_STREAM_FRAMING ON)
    set(PAE_BUILD_YAML_FRONTEND "${PAE_ENABLE_YAML}")

    add_subdirectory(src/protocol_plan)
    add_subdirectory(src/config_compiler)
    add_subdirectory(src/protocol_framing)
    add_subdirectory(src/protocol_core)
    add_subdirectory(src/public_api)
    if(PAE_ENABLE_YAML)
        add_subdirectory(src/config_frontend_yaml)
    endif()

    if(PAE_BUILD_EXAMPLES)
        add_subdirectory(examples/public_api_codec)
        add_subdirectory(examples/public_api_framer)
        add_subdirectory(examples/public_api_host)
        add_subdirectory(examples/host_endpoint)
        if(PAE_ENABLE_YAML)
            add_subdirectory(examples/learning_workbench)
        endif()
    endif()

    if(PAE_BUILD_TESTING)
        add_subdirectory(tests/config_compiler)
        add_subdirectory(tests/protocol_core)
        add_subdirectory(tests/protocol_framing)
        add_subdirectory(tests/public_api)
        option(PAE_TEST_JSON_CORPUS "Include additional offline yyjson corpus checks" OFF)
        if(PAE_TEST_JSON_CORPUS)
            add_subdirectory(spikes/json_parser)
        endif()
        if(PAE_ENABLE_YAML)
            add_subdirectory(tests/config_frontend_yaml)
        endif()
    endif()
    if(PAE_BUILD_TOOLS OR PAE_BUILD_TESTING)
        add_subdirectory(tools/protocol_conformance_runner)
    endif()
    include(cmake/PaeSdkInstall.cmake)
endif()

if(PAE_BUILD_TESTING AND TARGET pae_yyjson_vendor)
    add_test(
        NAME pae.dependency.yyjson.vendor_contract
        COMMAND
            "${CMAKE_COMMAND}"
            "-DPAE_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
            "-DPAE_BINARY_DIR=${PROJECT_BINARY_DIR}/tests/dependency_contract"
            -P "${PROJECT_SOURCE_DIR}/cmake/VerifyYyjsonVendorContract.cmake"
    )
    set_tests_properties(
        pae.dependency.yyjson.vendor_contract
        PROPERTIES
            LABELS "dependency;offline;yyjson"
            TIMEOUT 30
    )
endif()
