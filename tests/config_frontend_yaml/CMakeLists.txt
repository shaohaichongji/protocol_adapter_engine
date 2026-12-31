# 既可从仓库测试入口执行，也保留单独配置此目录的用法。
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.25)
    project(PaeYamlFrontendTests LANGUAGES CXX)
    if(NOT DEFINED PAE_SOURCE_DIR OR NOT IS_DIRECTORY "${PAE_SOURCE_DIR}")
        message(FATAL_ERROR "PAE_SOURCE_DIR must name the repository")
    endif()
    set(PAE_BUILD_TESTING OFF)
    set(PAE_ENABLE_YAML ON)
    set(BUILD_SHARED_LIBS OFF)
    add_subdirectory("${PAE_SOURCE_DIR}" pae-source)
    enable_testing()
else()
    set(PAE_SOURCE_DIR "${PROJECT_SOURCE_DIR}")
endif()

add_executable(pae_yaml_frontend_tests frontend_tests.cpp)
target_compile_features(pae_yaml_frontend_tests PRIVATE cxx_std_20)
target_include_directories(pae_yaml_frontend_tests PRIVATE "${PAE_SOURCE_DIR}/src/config_frontend_yaml")
file(TO_CMAKE_PATH "${PAE_SOURCE_DIR}" pae_yaml_test_source_root)
target_compile_definitions(pae_yaml_frontend_tests PRIVATE PAE_TEST_SOURCE="${pae_yaml_test_source_root}")
target_link_libraries(pae_yaml_frontend_tests PRIVATE pae_yaml_frontend PAE::pae)
add_test(NAME pae_yaml_frontend_tests COMMAND pae_yaml_frontend_tests)

add_executable(pae_yaml_frontend_public_tests public_facade_tests.cpp)
target_compile_features(pae_yaml_frontend_public_tests PRIVATE cxx_std_20)
target_link_libraries(pae_yaml_frontend_public_tests PRIVATE PAE::yaml_frontend)
add_test(NAME pae_yaml_frontend_public_tests COMMAND pae_yaml_frontend_public_tests)

add_executable(pae_protocol_loader_tests public_loader_tests.cpp)
target_link_libraries(pae_protocol_loader_tests PRIVATE PAE::yaml_frontend)
target_compile_definitions(pae_protocol_loader_tests PRIVATE PAE_TEST_SOURCE="${pae_yaml_test_source_root}")
# 三个测试都按 UTF-8 处理源代码与窄字符串，尤其是传给 u8path 的中文目录。
# 这是测试夹具的编译约定，不向链接 SDK 的宿主传播执行字符集。
if(MSVC)
    foreach(consumer IN ITEMS pae_yaml_frontend_tests pae_yaml_frontend_public_tests pae_protocol_loader_tests)
        target_compile_options(${consumer} PRIVATE /source-charset:utf-8 /execution-charset:utf-8)
    endforeach()
endif()

add_test(NAME pae.public_api.protocol_loader COMMAND pae_protocol_loader_tests)
set_tests_properties(pae.public_api.protocol_loader pae_yaml_frontend_tests pae_yaml_frontend_public_tests
    PROPERTIES LABELS "public_api;yaml" TIMEOUT 120)
