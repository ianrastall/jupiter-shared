# The Rust crates, their lints, and the core through core.h and core.hpp.
add_test(NAME core.rust
    COMMAND ${JUPITER_CARGO} test --locked ${JUPITER_CARGO_PROFILE_FLAG} --workspace
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
add_test(NAME core.lint.clippy
    COMMAND ${JUPITER_CARGO} clippy --locked ${JUPITER_CARGO_PROFILE_FLAG} --workspace --all-targets -- -D warnings
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
add_test(NAME core.lint.format
    COMMAND ${JUPITER_CARGO} fmt --all --check
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
# Cargo locks its target folder, so these run one at a time.
set_tests_properties(core.rust core.lint.clippy core.lint.format PROPERTIES RESOURCE_LOCK cargo)

# core_header.c includes core.h in a C translation unit, so the header stays valid C.
add_executable(core_tests core/core_test.cpp core/core_header.c)
target_link_libraries(core_tests PRIVATE jupiter::core Catch2::Catch2WithMain)
target_compile_definitions(core_tests PRIVATE JUPITER_PROJECT_VERSION="${PROJECT_VERSION}")
titania_set_warnings(core_tests)
add_test(NAME core.cpp COMMAND core_tests)

if(TITANIA_BUILD_GUI)
    find_package(Qt6 REQUIRED COMPONENTS Test)

    add_executable(viewmodel_tests viewmodels/document_view_model_test.cpp viewmodels/workspace_view_model_test.cpp)
    target_link_libraries(viewmodel_tests PRIVATE jupiter::viewmodels Qt6::Test Catch2::Catch2)
    titania_set_warnings(viewmodel_tests)
    add_test(NAME viewmodels.document COMMAND viewmodel_tests)
    titania_qt_test_environment(viewmodels.document)

    # Measurements are tagged [.measure] and run by hand in Release (HANDOFF.md).
    add_executable(editor_tests editor/source_editor_test.cpp)
    target_link_libraries(editor_tests PRIVATE jupiter::editor jupiter::lexilla Qt6::Test Catch2::Catch2)
    titania_set_warnings(editor_tests)
    add_test(NAME editor.source_editor COMMAND editor_tests)
    titania_qt_test_environment(editor.source_editor)

    titania_add_smoke_test(editor_proof)
    titania_add_style_check("${PROJECT_SOURCE_DIR}/viewmodels" "${PROJECT_SOURCE_DIR}/editor" "${PROJECT_SOURCE_DIR}/proof")
endif()
