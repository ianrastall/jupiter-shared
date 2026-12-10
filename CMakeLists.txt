cmake_minimum_required(VERSION 3.28)
project(JupiterShared VERSION 0.2.0 LANGUAGES C CXX)

# Standalone, jupiter-shared fetches titania-ui for its build conventions, tests and the proof app.
# Inside an app (FetchContent), the app has already done this and only the libraries are added:
#   jupiter::core        the Rust document core through jupiter/core.h and core.hpp
#   jupiter::viewmodels  DocumentViewModel, WorkspaceViewModel, RecentFiles (Qt Core)
#   jupiter::editor      SourceEditor, FindBar, MessageStrip and DocumentTabs (Qt Widgets, titania::ui)
#   jupiter::scintilla, jupiter::lexilla
if(PROJECT_IS_TOP_LEVEL)
    include(FetchContent)
    set(TITANIA_UI_REPOSITORY "https://github.com/ianrastall/titania-ui.git" CACHE STRING "titania-ui Git repository")
    FetchContent_Declare(titania_ui
        GIT_REPOSITORY "${TITANIA_UI_REPOSITORY}"
        GIT_TAG v0.7.0
        SOURCE_SUBDIR cmake
    )
    FetchContent_MakeAvailable(titania_ui)
    include("${titania_ui_SOURCE_DIR}/cmake/TitaniaBuild.cmake")
    titania_configure_project()
    include(CTest)
endif()

include(cmake/Cargo.cmake)
add_subdirectory(core)

if(TITANIA_BUILD_GUI)
    if(PROJECT_IS_TOP_LEVEL)
        add_subdirectory("${titania_ui_SOURCE_DIR}" "${titania_ui_BINARY_DIR}")
    endif()
    include(cmake/Scintilla.cmake)
    add_subdirectory(viewmodels)
    add_subdirectory(editor)
    if(PROJECT_IS_TOP_LEVEL)
        add_subdirectory(proof)
    endif()
endif()

if(PROJECT_IS_TOP_LEVEL AND BUILD_TESTING)
    find_package(Catch2 3 CONFIG REQUIRED)
    add_subdirectory(tests)
endif()
