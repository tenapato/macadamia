# SPDX-License-Identifier: GPL-2.0-or-later
# Host tests for the parts of the app that do not need Android: the boot image reader (it maps
# the game's own data into the process) and the mode patch tables (addresses and byte patterns
# that no compiler checks). Any C++20 compiler works; .github/workflows/build.yml runs them.
cmake_minimum_required(VERSION 3.16)
project(sotc_tests CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

enable_testing()

add_executable(sotc_tests
    main.cpp
    test_boot_image.cpp
    test_sotc_modes.cpp
    test_import_tables.cpp
    test_touch_controls.cpp
    testing.h
    # The boot image reader is compiled here; the mode patches are included by the test itself,
    # because their tables live in an anonymous namespace.
    ${CMAKE_CURRENT_SOURCE_DIR}/../app/src/main/cpp/loader/boot_image.cpp
)
target_include_directories(sotc_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../app/src/main/cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../app/src/main/cpp/loader
)
target_compile_definitions(sotc_tests PRIVATE
    SOTC_REPO_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/.."
)
if(MSVC)
    target_compile_options(sotc_tests PRIVATE /W4)
else()
    target_compile_options(sotc_tests PRIVATE -Wall -Wextra)
endif()

add_test(NAME sotc_tests COMMAND sotc_tests)
