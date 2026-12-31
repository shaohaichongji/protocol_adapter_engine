set(pae_public_sources
    compiler.cpp
    protocol_description.cpp
    physical_description.cpp
    ascii_description.cpp
    codec.cpp
    host_endpoint.cpp
    stream_framer.cpp
)

if(NOT pae_legacy)
    list(APPEND pae_public_sources binding.cpp diagnostic.cpp)
endif()

# 正式库与故障注入测试编译相同的执行代码。测试钩子只编入专属静态目标，
# 开启测试也不会把它们带入应用实际链接的 DLL/静态库。
function(pae_configure_api target)
    target_include_directories(${target} PUBLIC "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>")
    target_link_libraries(${target} PRIVATE
        pae_config_compiler pae_protocol_core_slice pae_protocol_framing
        pae::protocol_plan pae::project_options)
    target_compile_features(${target} PUBLIC cxx_std_${CMAKE_CXX_STANDARD})
    # 正式和测试目标共用同一组 UTF-8 公开头。只传源码字符集，宿主可显式接管。
    target_compile_options(
        ${target} INTERFACE
            "$<$<AND:$<COMPILE_LANG_AND_ID:CXX,MSVC>,$<NOT:$<BOOL:$<TARGET_PROPERTY:PAE_MSVC_SOURCE_CHARSET_SUPPLIED>>>>:/source-charset:utf-8>"
    )
    set_target_properties(${target} PROPERTIES
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN YES)
    get_target_property(kind ${target} TYPE)
    if(kind STREQUAL "SHARED_LIBRARY")
        target_compile_definitions(${target} PRIVATE PAE_BUILDING_LIBRARY=1)
    else()
        target_compile_definitions(${target} PUBLIC PAE_STATIC_DEFINE=1)
    endif()
endfunction()

add_library(pae_public_api ${pae_public_sources})
add_library(PAE::pae ALIAS pae_public_api)
pae_configure_api(pae_public_api)
set_target_properties(pae_public_api PROPERTIES EXPORT_NAME pae OUTPUT_NAME pae)

if(PAE_BUILD_TESTING)
    add_library(pae_api_instrumented STATIC ${pae_public_sources})
    pae_configure_api(pae_api_instrumented)
    target_include_directories(pae_api_instrumented PRIVATE "${PROJECT_SOURCE_DIR}/tests/public_api")
    target_compile_definitions(pae_api_instrumented PRIVATE
        PAE_ENABLE_PUBLIC_CODEC_TEST_HOOKS=1
        PAE_ENABLE_PUBLIC_HOST_TEST_HOOKS=1)
endif()
