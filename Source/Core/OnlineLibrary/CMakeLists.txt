# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 Boto VR contributors

cmake_minimum_required(VERSION 3.16)

project(OnlineLibrary LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The library itself: standard library plus the vendored picojson header, nothing else.
add_library(OnlineLibrary STATIC
  Common.cpp
  Hash.cpp
  Json.cpp
  RomM.cpp
  SteamGridDB.cpp
)
# The headers are included as "OnlineLibrary/RomM.h": their names alone ("Common.h", "Hash.h") could
# hide a host's.
target_include_directories(OnlineLibrary
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  # It catches its own exceptions; a host may have them off (Dolphin).
  target_compile_options(OnlineLibrary PRIVATE -Wall -Wextra -fexceptions)
endif()

# Standalone tests. Point ONLINELIBRARY_GTEST_DIR at a GoogleTest source tree (the folder
# that holds CMakeLists.txt, googletest/ and googlemock/).
option(ONLINELIBRARY_BUILD_TESTS "Build the OnlineLibrary tests" OFF)
if(ONLINELIBRARY_BUILD_TESTS)
  set(ONLINELIBRARY_GTEST_DIR "" CACHE PATH "GoogleTest source directory")
  if(NOT ONLINELIBRARY_GTEST_DIR)
    message(FATAL_ERROR "Set ONLINELIBRARY_GTEST_DIR to a GoogleTest source tree")
  endif()
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  add_subdirectory(${ONLINELIBRARY_GTEST_DIR} ${CMAKE_BINARY_DIR}/gtest EXCLUDE_FROM_ALL)

  add_executable(OnlineLibraryTests
    tests/test_common.cpp
    tests/test_hash.cpp
    tests/test_romm.cpp
    tests/test_steamgriddb.cpp
    tests/test_live.cpp
    tests/curl_host.cpp
  )
  target_include_directories(OnlineLibraryTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(OnlineLibraryTests PRIVATE OnlineLibrary gtest gtest_main)
  target_compile_options(OnlineLibraryTests PRIVATE -Wall -Wextra)
  target_compile_definitions(OnlineLibraryTests PRIVATE
    ONLINELIBRARY_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME OnlineLibraryTests COMMAND OnlineLibraryTests)
endif()
