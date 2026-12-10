# Scintilla with its own Qt platform layer (ScintillaEditBase) and Lexilla, built from the pinned
# release archives (plan §4.2). The hashes are the ones vcpkg's ports pin for the same releases.
#
#   jupiter::scintilla   Scintilla's core and the ScintillaEditBase widget, Qt Widgets
#   jupiter::lexilla     every Lexilla lexer, created by name with CreateLexer
#
# Qt 6 moved QTextCodec to Core5Compat, which the toolchain does not carry. Scintilla uses it only
# for documents that are not UTF-8; third_party/scintilla-qt supplies a small QTextCodec over Qt 6's
# string converters instead. The Jupiter editors always set UTF-8.

include(FetchContent)

set(JUPITER_SCINTILLA_VERSION 5.6.7)
set(JUPITER_LEXILLA_VERSION 5.4.6)

FetchContent_Declare(jupiter_scintilla
    URL "https://www.scintilla.org/scintilla567.zip"
        "https://sourceforge.net/projects/scintilla/files/scintilla/5.6.7/scintilla567.zip/download"
    URL_HASH SHA512=ad25da6b8781fbb55a2e2904f6331c02817765f8abffdbbfe619890761e609f8490ebbc1261a03d6520846f9496cb65e7fbebbde09c46775959b38a7a02adfaf
    DOWNLOAD_NAME scintilla567.zip
    DOWNLOAD_EXTRACT_TIMESTAMP ON
)
FetchContent_Declare(jupiter_lexilla
    URL "https://www.scintilla.org/lexilla546.zip"
        "https://sourceforge.net/projects/scintilla/files/lexilla/5.4.6/lexilla546.zip/download"
    URL_HASH SHA512=7290de2acbe9e52cac31aa3bf89dae66faa2040b45e715a2e18d2dd5804b2486dac8ae1cec68d8dc9215fc953628d492dbf57e61751011d17c3d70899a47dec0
    DOWNLOAD_NAME lexilla546.zip
    DOWNLOAD_EXTRACT_TIMESTAMP ON
)
FetchContent_MakeAvailable(jupiter_scintilla jupiter_lexilla)

set(_sci "${jupiter_scintilla_SOURCE_DIR}")
set(_lex "${jupiter_lexilla_SOURCE_DIR}")

set(_sci_core
    AutoComplete CallTip CaseConvert CaseFolder CellBuffer ChangeHistory CharacterCategoryMap
    CharacterType CharClassify ContractionState DBCS Decoration Document EditModel Editor EditView
    Geometry Indicator KeyMap LineMarker MarginView PerLine PositionCache RESearch RunStyles
    ScintillaBase Selection Style UndoHistory UniConversion UniqueString ViewStyle XPM)
list(TRANSFORM _sci_core PREPEND "${_sci}/src/")
list(TRANSFORM _sci_core APPEND ".cxx")

add_library(jupiter_scintilla STATIC
    ${_sci_core}
    "${_sci}/qt/ScintillaEditBase/PlatQt.cpp"
    "${_sci}/qt/ScintillaEditBase/ScintillaQt.cpp"
    "${_sci}/qt/ScintillaEditBase/ScintillaEditBase.cpp"
    "${_sci}/qt/ScintillaEditBase/ScintillaQt.h"
    "${_sci}/qt/ScintillaEditBase/ScintillaEditBase.h"
)
add_library(jupiter::scintilla ALIAS jupiter_scintilla)
set_target_properties(jupiter_scintilla PROPERTIES AUTOMOC ON)
# SYSTEM: their warnings stay out of the /W4 targets that include them.
target_include_directories(jupiter_scintilla SYSTEM BEFORE PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}/../third_party/scintilla-qt"
    "${_sci}/include"
    "${_sci}/src"
    "${_sci}/qt/ScintillaEditBase")
# Static: no dllimport or dllexport on ScintillaEditBase.
target_compile_definitions(jupiter_scintilla PUBLIC SCINTILLA_QT=1 EXPORT_IMPORT_API=)
target_compile_features(jupiter_scintilla PUBLIC cxx_std_23)
target_link_libraries(jupiter_scintilla PUBLIC Qt6::Widgets PRIVATE imm32)
if(MSVC)
    target_compile_options(jupiter_scintilla PRIVATE /W1 /utf-8)
endif()

file(GLOB _lex_lexers CONFIGURE_DEPENDS "${_lex}/lexers/*.cxx")
file(GLOB _lex_lib CONFIGURE_DEPENDS "${_lex}/lexlib/*.cxx")
add_library(jupiter_lexilla STATIC "${_lex}/src/Lexilla.cxx" ${_lex_lib} ${_lex_lexers})
add_library(jupiter::lexilla ALIAS jupiter_lexilla)
target_include_directories(jupiter_lexilla SYSTEM PUBLIC "${_lex}/include" "${_sci}/include")
target_include_directories(jupiter_lexilla PRIVATE "${_lex}/lexlib")
target_compile_definitions(jupiter_lexilla PRIVATE _CRT_SECURE_NO_DEPRECATE=1)
target_compile_features(jupiter_lexilla PUBLIC cxx_std_23)
if(MSVC)
    target_compile_options(jupiter_lexilla PRIVATE /W1 /utf-8)
endif()
