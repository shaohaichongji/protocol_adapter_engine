add_executable(pae_host_endpoint_example main.cpp)
target_link_libraries(pae_host_endpoint_example PRIVATE PAE::pae)
target_compile_features(pae_host_endpoint_example PRIVATE cxx_std_${CMAKE_CXX_STANDARD})
# 旧 Lab 的 v142 构建树没有 SDK 的统一 UTF-8 选项；中文注释也要按源文件编码读取。
if(MSVC AND pae_legacy)
    target_compile_options(pae_host_endpoint_example PRIVATE /utf-8)
endif()

if(PAE_BUILD_TESTING)
    add_test(NAME pae.examples.host_endpoint COMMAND pae_host_endpoint_example
        ${PROJECT_SOURCE_DIR}/examples/config/synthetic_ascii_stream_slice.pae.json)
    set_tests_properties(pae.examples.host_endpoint PROPERTIES TIMEOUT 30 LABELS "host_endpoint;offline")
endif()
