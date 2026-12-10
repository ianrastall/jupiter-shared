# Builds the Cargo workspace as part of the CMake build (stack standard §1.1).
#
# Cargo runs on every build (it is incremental), with the pinned MSVC linker, into
# <build>/jupiter-cargo, so an app that has its own Cargo workspace keeps a separate target folder.
# It produces jupiter_bridge.lib, imported here as `jupiter_bridge`.

find_program(CARGO_EXECUTABLE cargo REQUIRED HINTS "$ENV{CARGO_HOME}/bin" "$ENV{USERPROFILE}/.cargo/bin")

file(READ "${PROJECT_SOURCE_DIR}/Cargo.toml" _jupiter_cargo_manifest)
string(REGEX MATCH "\\[workspace\\.package\\][^[]*\nversion = \"([^\"]+)\"" _ "${_jupiter_cargo_manifest}")
if(NOT CMAKE_MATCH_1 STREQUAL PROJECT_VERSION)
    message(FATAL_ERROR "jupiter-shared: Cargo.toml's workspace version (${CMAKE_MATCH_1}) must equal the project version (${PROJECT_VERSION}).")
endif()

set(JUPITER_CARGO_TARGET_DIR "${CMAKE_BINARY_DIR}/jupiter-cargo")
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(JUPITER_CARGO_PROFILE_FLAG "")
    set(_jupiter_cargo_profile_dir debug)
else()
    set(JUPITER_CARGO_PROFILE_FLAG "--release")
    set(_jupiter_cargo_profile_dir release)
endif()

# The variables override any machine-wide CARGO_TARGET_DIR.
set(JUPITER_CARGO ${CMAKE_COMMAND} -E env
    "CARGO_TARGET_DIR=${JUPITER_CARGO_TARGET_DIR}"
    "CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER=${CMAKE_LINKER}"
    ${CARGO_EXECUTABLE})

set(JUPITER_BRIDGE_LIB "${JUPITER_CARGO_TARGET_DIR}/${_jupiter_cargo_profile_dir}/jupiter_bridge.lib")

add_custom_target(jupiter_cargo_build ALL
    COMMAND ${JUPITER_CARGO} build --locked ${JUPITER_CARGO_PROFILE_FLAG} -p jupiter_bridge
    BYPRODUCTS "${JUPITER_BRIDGE_LIB}"
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    COMMENT "Building the Jupiter document core with Cargo"
    USES_TERMINAL
    VERBATIM
)

add_library(jupiter_bridge STATIC IMPORTED GLOBAL)
set_target_properties(jupiter_bridge PROPERTIES IMPORTED_LOCATION "${JUPITER_BRIDGE_LIB}")
add_dependencies(jupiter_bridge jupiter_cargo_build)
# From `cargo rustc -p jupiter_bridge --crate-type staticlib -- --print native-static-libs`.
target_link_libraries(jupiter_bridge INTERFACE kernel32 ntdll userenv ws2_32 dbghelp)
# Rust links the release C runtime; Debug C++ targets use the debug one in its place.
target_link_options(jupiter_bridge INTERFACE "$<$<CONFIG:Debug>:/NODEFAULTLIB:msvcrt.lib>")
