# The editor proof of plan §4.2: a minimal window around SourceEditor for checking by hand what the
# tests cannot (input methods, screen readers, mixed DPI). Not shipped.
titania_add_app(editor_proof
    OUTPUT_NAME JupiterEditorProof
    DISPLAY_NAME "Jupiter editor proof"
    ICON "${CMAKE_CURRENT_SOURCE_DIR}/app.ico"
    SOURCES main.cpp
)
target_link_libraries(editor_proof PRIVATE jupiter::editor)
target_compile_definitions(editor_proof PRIVATE JUPITER_SHARED_VERSION="${PROJECT_VERSION}")
