# 仅保留已选用的 yyjson 和离线语料检查，不获取其他库。
include(cmake/GenerateCorpus.cmake)
set(_pae_json_spike_generated_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
pae_generate_json_spike_corpora("${_pae_json_spike_generated_dir}")

function(pae_add_json_corpus_rejection_test mutation expected_diagnostic)
    add_test(
        NAME pae_json_corpus_reject_${mutation}
        COMMAND
            "${CMAKE_COMMAND}"
            "-DPAE_JSON_SPIKE_SOURCE_FIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
            "-DPAE_JSON_SPIKE_WORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/negative_corpus/${mutation}"
            "-DPAE_JSON_SPIKE_MUTATION=${mutation}"
            "-DPAE_JSON_SPIKE_EXPECTED_DIAGNOSTIC=${expected_diagnostic}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/VerifyCorpusRejection.cmake"
    )
    set_tests_properties(pae_json_corpus_reject_${mutation} PROPERTIES TIMEOUT 10)
endfunction()

pae_add_json_corpus_rejection_test(exact_parser_reported "Invalid exact offset")
pae_add_json_corpus_rejection_test(exact_outside_input "Exact offset is outside the input")
pae_add_json_corpus_rejection_test(kind_only_none "Invalid kind-only offset")
pae_add_json_corpus_rejection_test(
    non_characterization_target
    "Only characterization cases may define target_code or target lock"
)
pae_add_json_corpus_rejection_test(
    missing_inventory
    "'negative_missing_inventory' is missing"
)

function(pae_add_json_spike_executable target source)
    add_executable(
        ${target}
        ${source}
        src/spike_common.cpp
        src/number_token.cpp
    )
    target_include_directories(${target} PRIVATE include "${_pae_json_spike_generated_dir}")
    target_link_libraries(${target} PRIVATE pae::project_options)

    add_test(NAME ${target} COMMAND ${target} --benchmark-iterations 1000)
    set_tests_properties(${target} PROPERTIES TIMEOUT 60)
    add_test(NAME ${target}_reject_negative_iterations COMMAND ${target} --benchmark-iterations -1)
    set_tests_properties(
        ${target}_reject_negative_iterations
        PROPERTIES
            TIMEOUT 5
            WILL_FAIL TRUE
    )
    add_test(NAME ${target}_reject_excessive_iterations COMMAND ${target} --benchmark-iterations 10000001)
    set_tests_properties(
        ${target}_reject_excessive_iterations
        PROPERTIES
            TIMEOUT 5
            WILL_FAIL TRUE
    )
endfunction()

add_executable(
    pae_json_number_token_corpus
    src/number_token.cpp
    src/number_token_corpus.cpp
)
target_include_directories(
    pae_json_number_token_corpus
    PRIVATE
        include
        "${_pae_json_spike_generated_dir}"
)
target_link_libraries(pae_json_number_token_corpus PRIVATE pae::project_options)
add_test(NAME pae_json_number_token_corpus COMMAND pae_json_number_token_corpus)
set_tests_properties(pae_json_number_token_corpus PROPERTIES TIMEOUT 5)

pae_add_json_spike_executable(pae_json_spike_yyjson src/yyjson_adapter.cpp)
target_link_libraries(pae_json_spike_yyjson PRIVATE pae::yyjson)
add_test(
    NAME pae_json_spike_yyjson_allocator_limits
    COMMAND pae_json_spike_yyjson --allocator-self-test
)
set_tests_properties(pae_json_spike_yyjson_allocator_limits PROPERTIES TIMEOUT 5)
add_test(
    NAME pae_json_spike_yyjson_number_contract
    COMMAND pae_json_spike_yyjson --number-contract-self-test
)
set_tests_properties(pae_json_spike_yyjson_number_contract PROPERTIES TIMEOUT 10)
foreach(_pae_resource_profile constrained desktop hard)
    add_test(
        NAME pae_json_spike_yyjson_resource_${_pae_resource_profile}
        COMMAND
            pae_json_spike_yyjson
            --resource-profile-gate
            ${_pae_resource_profile}
    )
    set_tests_properties(
        pae_json_spike_yyjson_resource_${_pae_resource_profile}
        PROPERTIES
            LABELS "windows_parser_stage_resource_profile"
            RUN_SERIAL TRUE
            TIMEOUT 180
    )
endforeach()
