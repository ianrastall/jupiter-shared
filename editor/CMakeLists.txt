add_library(jupiter_editor STATIC
    src/document_tabs.cpp
    src/find_bar.cpp
    src/message_strip.cpp
    src/source_editor.cpp
    include/jupiter/document_tabs.hpp
    include/jupiter/find_bar.hpp
    include/jupiter/message_strip.hpp
    include/jupiter/source_editor.hpp
)
add_library(jupiter::editor ALIAS jupiter_editor)
target_include_directories(jupiter_editor PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(jupiter_editor PUBLIC jupiter::viewmodels jupiter::scintilla Qt6::Widgets titania::ui)
set_target_properties(jupiter_editor PROPERTIES AUTOMOC ON)
titania_set_warnings(jupiter_editor WARNINGS_AS_ERRORS)
