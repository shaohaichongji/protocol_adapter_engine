cmake_minimum_required(VERSION 3.25)

project(PaePublicFramerExternalConsumer LANGUAGES C CXX)

if(NOT DEFINED PAE_SOURCE_DIR)
    message(FATAL_ERROR "Set PAE_SOURCE_DIR to the ProtocolAdapterEngine source directory.")
endif()

# 独立源码示例静态链接，运行时不依赖另一目录中的 DLL；不强制改写宿主缓存。
set(PAE_BUILD_TESTING OFF)
set(PAE_BUILD_EXAMPLES OFF)
set(BUILD_SHARED_LIBS OFF)
add_subdirectory("${PAE_SOURCE_DIR}" pae-source)

add_executable(pae_public_framer_external_consumer ../main.cpp)
target_link_libraries(pae_public_framer_external_consumer PRIVATE PAE::pae)
target_compile_features(pae_public_framer_external_consumer PRIVATE cxx_std_20)
