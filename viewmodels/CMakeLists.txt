add_library(jupiter_viewmodels STATIC
    src/document_view_model.cpp
    src/recent_files.cpp
    src/workspace_view_model.cpp
    include/jupiter/document_view_model.hpp
    include/jupiter/recent_files.hpp
    include/jupiter/workspace_view_model.hpp
)
add_library(jupiter::viewmodels ALIAS jupiter_viewmodels)
target_include_directories(jupiter_viewmodels PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(jupiter_viewmodels PUBLIC jupiter::core Qt6::Core)
set_target_properties(jupiter_viewmodels PROPERTIES AUTOMOC ON)
titania_set_warnings(jupiter_viewmodels WARNINGS_AS_ERRORS)
