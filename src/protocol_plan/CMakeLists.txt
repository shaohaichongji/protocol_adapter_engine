add_library(
    pae_protocol_plan
    STATIC
        plan_bundle.cpp
        plan_bundle.h
        plan_builder.cpp
        plan_preparation_internal.h
        plan_validation.cpp
        plan_layout.cpp
        plan_builder.h
        decimal_conversion_internal.cpp
        decimal_conversion_internal.h
        plan_draft_internal.h
        plan_memory.cpp
        plan_memory.h
        frozen_storage.h
        plan_types.h
)
add_library(pae::protocol_plan ALIAS pae_protocol_plan)

target_include_directories(
    pae_protocol_plan
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(
    pae_protocol_plan
    PRIVATE
        pae::project_options
)

target_compile_features(pae_protocol_plan PUBLIC cxx_std_${CMAKE_CXX_STANDARD})

# 正式编译器总是完整支持 0.1～0.11。只有旧工具与原契约测试仍按宏选择用例。
if(PAE_BUILD_TESTING OR pae_legacy OR PAE_BUILD_TOOLS)
    foreach(feature IN ITEMS V05_COMPILER V06_CRC_COMPILER V07_LENGTH_COMPILER
            V08_VARIABLE_COMPILER V09_STREAM_FRAMING V10_ASCII_TEXT_CODEC
            V11_ASCII_STREAM_FRAMING)
        if(PAE_ENABLE_SCHEMA_${feature})
            target_compile_definitions(pae_protocol_plan INTERFACE "PAE_ENABLE_SCHEMA_${feature}=1")
        endif()
    endforeach()
endif()

set_target_properties(
    pae_protocol_plan
    PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN YES
)
