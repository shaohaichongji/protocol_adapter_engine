cmake_minimum_required(VERSION 3.25)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    project(PaeLearningWorkbench LANGUAGES CXX)
    find_package(PAE 0.2 CONFIG REQUIRED COMPONENTS yaml_frontend)
endif()

add_executable(pae_learning_workbench main.cpp)
target_compile_features(pae_learning_workbench PRIVATE cxx_std_20)
target_link_libraries(pae_learning_workbench PRIVATE PAE::pae PAE::yaml_frontend)
if(MSVC)
    target_compile_options(pae_learning_workbench PRIVATE /source-charset:utf-8 /execution-charset:utf-8)
endif()

# 使用实际输出目录，兼容宿主指定的 bin 和多配置生成器。
set(workbench_dir "$<TARGET_FILE_DIR:pae_learning_workbench>")
add_custom_target(pae_learning_assets
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/assets" "${workbench_dir}/assets"
    VERBATIM)
add_dependencies(pae_learning_workbench pae_learning_assets)

get_target_property(pae_type PAE::pae TYPE)
if(WIN32 AND pae_type STREQUAL "SHARED_LIBRARY" AND CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    add_custom_command(TARGET pae_learning_workbench POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:PAE::pae>" "${workbench_dir}"
        VERBATIM)
endif()
