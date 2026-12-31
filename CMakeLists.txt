cmake_minimum_required(VERSION 3.24)
project(expat_cpp LANGUAGES C CXX)

include(FetchContent)
include(GNUInstallDirs)
# The static library only: no xmlwf, examples, tests or man page, and no install rules of its own.
set(EXPAT_SHARED_LIBS OFF)
set(EXPAT_BUILD_TOOLS OFF)
set(EXPAT_BUILD_EXAMPLES OFF)
set(EXPAT_BUILD_TESTS OFF)
set(EXPAT_BUILD_DOCS OFF)
set(EXPAT_BUILD_PKGCONFIG OFF)
set(EXPAT_ENABLE_INSTALL OFF)
set(EXPAT_CHAR_TYPE char) # UTF-8
FetchContent_Declare(expat
    GIT_REPOSITORY https://github.com/libexpat/libexpat.git
    GIT_TAG        R_2_11_0 # .github/upstream-check.sh reads and bumps this line
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  expat
)
FetchContent_MakeAvailable(expat)
# expat.h needs both from its users: XML_STATIC for a static library (else MSVC looks for a DLL),
# XML_GE=1 to declare the limits on entity expansion (expat itself is built with it by default).
target_compile_definitions(expat INTERFACE XML_STATIC XML_GE=1)

# C++17 stand-ins for std::expected and std::span (header-only; the header picks std:: when it can).
# SOURCE_SUBDIR points nowhere on purpose: we only need their headers, not their CMake projects.
FetchContent_Declare(tl_expected
    GIT_REPOSITORY https://github.com/TartanLlama/expected.git
    GIT_TAG        v1.3.1
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  none)
FetchContent_Declare(span_lite
    GIT_REPOSITORY https://github.com/martinmoene/span-lite.git
    GIT_TAG        v0.11.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  none)
FetchContent_MakeAvailable(tl_expected span_lite)

add_library(expat_cpp INTERFACE)
add_library(expat_cpp::expat_cpp ALIAS expat_cpp) # same name as after find_package
target_include_directories(expat_cpp INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${tl_expected_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${span_lite_SOURCE_DIR}/include>
    # expat_cpp/ first: our expat.h and stand-ins win over other copies in the same prefix
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/expat_cpp>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(expat_cpp INTERFACE expat)
target_compile_features(expat_cpp INTERFACE cxx_std_17)

# cmake --install, then find_package(expat_cpp CONFIG) + expat_cpp::expat_cpp.
install(FILES include/expat.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
# expat's headers, its library and the stand-ins in subdirectories, so they never overwrite another
# package's copy of the same files (a system expat installs expat.h and libexpat too).
install(FILES ${expat_SOURCE_DIR}/expat/lib/expat.h ${expat_SOURCE_DIR}/expat/lib/expat_external.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/expat_cpp)
install(FILES ${tl_expected_SOURCE_DIR}/include/tl/expected.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/expat_cpp/tl)
install(FILES ${span_lite_SOURCE_DIR}/include/nonstd/span.hpp DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/expat_cpp/nonstd)
install(TARGETS expat_cpp expat EXPORT expat_cpp-targets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}/expat_cpp)
install(EXPORT expat_cpp-targets NAMESPACE expat_cpp:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/expat_cpp)
install(FILES cmake/expat_cpp-config.cmake DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/expat_cpp)

enable_testing()
add_executable(expat_test test/expat_test.cpp)
target_link_libraries(expat_test PRIVATE expat_cpp)
add_test(NAME expat_test COMMAND expat_test)
