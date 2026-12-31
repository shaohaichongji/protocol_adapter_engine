include("${PROJECT_SOURCE_DIR}/cmake/PaeYyjson.cmake")

pae_add_yyjson()

add_library(
    pae_config_compiler
    STATIC
        config_compiler.cpp
        config_compiler.h
        ascii_message.cpp
        binary_fields.cpp
        budget_internal.h
        compiler_diagnostic.cpp
        compiler_diagnostic_internal.h
        domain_validation.cpp
        message_parser_internal.h
        plan_assembly.cpp
        resource_budget.cpp
        schema_parser.cpp
        schema_parser_internal.h
        schema_reader.cpp
        schema_reader_internal.h
        plan_snapshot.cpp
        schema_ir.h
        protocol_metadata.cpp
        protocol_metadata.h
        protocol_metadata_internal.h
        validation_pipeline_internal.h
)

target_include_directories(
    pae_config_compiler
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(
    pae_config_compiler
    PRIVATE
        pae::project_options
        pae::protocol_plan
        pae::yyjson
)

set_target_properties(
    pae_config_compiler
    PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN YES
)
