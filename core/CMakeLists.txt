# The Rust core, built by Cargo (cmake/Cargo.cmake), seen from C++ through include/jupiter/core.h
# and the header-only wrapper include/jupiter/core.hpp.
add_library(jupiter_core INTERFACE include/jupiter/core.h include/jupiter/core.hpp)
add_library(jupiter::core ALIAS jupiter_core)
target_include_directories(jupiter_core INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(jupiter_core INTERFACE cxx_std_23)
target_link_libraries(jupiter_core INTERFACE jupiter_bridge)
