# Copyright 2026 Boto VR
# SPDX-License-Identifier: GPL-2.0-or-later
#
# libboto-wiiu: Cemu (cemu/, from WatermelonU) as a library for Boto VR (boto/). A project of its own, in
# place of cemu/CMakeLists.txt and cemu/src/CMakeLists.txt, which make a program with windows.
#
#   cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DBOTO_WIIU_LIBS=DIR
#
# DIR has the static libraries of vcpkg.json, one triplet of vcpkg's: .../vcpkg_installed/x64-linux.
# For Windows, as Cemu's own: Visual Studio, and vcpkg's toolchain file (scripts/build-wiiu.sh).

cmake_minimum_required(VERSION 3.25)
project(boto-wiiu C CXX)
if(NOT MSVC)
  enable_language(ASM)
endif()

set(BOTO_WIIU_LIBS "" CACHE PATH "The static libraries of vcpkg.json")
if(NOT EXISTS "${BOTO_WIIU_LIBS}/include/fmt/base.h")
  message(FATAL_ERROR "BOTO_WIIU_LIBS is needed: the static libraries of vcpkg.json")
endif()
list(PREPEND CMAKE_PREFIX_PATH "${BOTO_WIIU_LIBS}")
list(PREPEND CMAKE_FIND_ROOT_PATH "${BOTO_WIIU_LIBS}")
list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cemu/cmake")
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG TRUE)
if(NOT VCPKG_TOOLCHAIN) # which finds them without, and nothing with it
  set(OPENSSL_USE_STATIC_LIBS TRUE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
set(BUILD_SHARED_LIBS OFF)
if(MSVC)
  # Cemu's, and /bigobj for a build without BOTO_WIIU_LTO. /GT: its fibers go on in another thread.
  add_compile_options(/EHsc /fp:precise /bigobj "$<$<CONFIG:Release,RelWithDebInfo>:/Oi;/Ot>"
                      "$<$<CXX_COMPILER_ID:MSVC>:/GT>")
  # The C++ runtime goes inside, so nothing has to be beside the library.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
  add_compile_options(-ffunction-sections -fdata-sections "-ffile-prefix-map=${PROJECT_SOURCE_DIR}=WiiU"
                      "-ffile-prefix-map=${BOTO_WIIU_LIBS}=libs")
endif()
option(BOTO_WIIU_LTO "Link time optimization, as Cemu's own releases have it" OFF)
if(BOTO_WIIU_LTO)
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
endif()

find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto SSL)
find_package(CURL REQUIRED)
find_package(pugixml REQUIRED)
find_package(RapidJSON REQUIRED)
find_package(Boost REQUIRED COMPONENTS program_options filesystem nowide)
if(ANDROID)
  find_package(Boost REQUIRED COMPONENTS context)
endif()
find_package(libzip REQUIRED)
find_package(glslang REQUIRED)
find_package(zstd MODULE REQUIRED) # so that zstd::zstd is there
find_package(glm REQUIRED)
find_package(fmt 12.1 REQUIRED)
find_package(PNG REQUIRED)

# What cemu/CMakeLists.txt would set.
set(ENABLE_VULKAN ON)
set(BOTO_HOST ON)
set(CEMU_ARCHITECTURE ${CMAKE_SYSTEM_PROCESSOR})
set(VULKAN_HEADERS ${PROJECT_SOURCE_DIR}/../N64/rt64/src/contrib/plume/contrib/Vulkan-Headers/include)
include_directories(SYSTEM ${VULKAN_HEADERS})
include_directories(boto)
add_compile_definitions(
  BOTO_HOST ENABLE_VULKAN VK_NO_PROTOTYPES EMULATOR_HASH=443dc69 EMULATOR_VERSION_MAJOR=0
  EMULATOR_VERSION_MINOR=0 EMULATOR_VERSION_PATCH=0 "$<$<CONFIG:Debug>:CEMU_DEBUG_ASSERT>")
if(WIN32)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN CURL_STATICLIB BOOST_ALL_NO_LIB)
endif()

add_subdirectory(cemu/dependencies/ih264d EXCLUDE_FROM_ALL)
if(CEMU_ARCHITECTURE MATCHES "(aarch64)|(AARCH64)|(arm64)|(ARM64)")
  add_subdirectory(cemu/dependencies/xbyak_aarch64 EXCLUDE_FROM_ALL)
endif()
add_subdirectory(cemu/dependencies/ZArchive EXCLUDE_FROM_ALL)

if(NOT MSVC)
  add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-Wno-multichar>
    $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-switch> $<$<COMPILE_LANGUAGE:CXX>:-Wno-invalid-offsetof>
    $<$<COMPILE_LANGUAGE:C,CXX>:-Wno-ignored-attributes>
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-deprecated-enum-enum-conversion>)
endif()
if(NOT MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-Wno-ambiguous-reversed-operator>)
endif()

function(cemu_use_precompiled_header target_name)
  target_precompile_headers(${target_name} PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:${PROJECT_SOURCE_DIR}/cemu/src/Common/precompiled.h>")
endfunction()

set(CMAKE_INCLUDE_CURRENT_DIR ON)
foreach(part Common gui Cafe Cemu config input audio util imgui resource)
  add_subdirectory(cemu/src/${part} EXCLUDE_FROM_ALL)
endforeach()
set(CMAKE_INCLUDE_CURRENT_DIR OFF)

add_library(boto-wiiu SHARED boto/at_exit.cpp boto/boto_wiiu.cpp boto/game_info.cpp boto/vulkan_host.cpp)
target_include_directories(boto-wiiu PUBLIC boto ${VULKAN_HEADERS})
cemu_use_precompiled_header(boto-wiiu)
set(parts CemuAudio CemuCafe CemuCommon CemuComponents CemuConfig CemuInput CemuUtil CemuResource imguiImpl)
if(NOT MSVC) # its linker needs no order
  list(JOIN parts , parts)
  set(parts "$<LINK_GROUP:RESCAN,${parts}>")
endif()
target_link_libraries(boto-wiiu PRIVATE
  ${parts} CemuGui ZArchive::zarchive glm::glm pugixml::pugixml ${CMAKE_DL_LIBS})
if(WIN32)
  # The names of exports.map, in Windows' form.
  file(STRINGS boto/exports.map names REGEX boto_wiiu_)
  string(REGEX MATCHALL "boto_wiiu_[a-z0-9_]+" names "${names}")
  list(JOIN names "\n  " names)
  file(CONFIGURE OUTPUT exports.def CONTENT "EXPORTS\n  ${names}\n")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS boto/exports.map)
  target_sources(boto-wiiu PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/exports.def)
  target_link_options(boto-wiiu PRIVATE /ENTRY:BotoWiiUEntry /OPT:REF /OPT:ICF /INCREMENTAL:NO)
  set_target_properties(boto-wiiu PROPERTIES PREFIX "")
else()
  target_link_options(boto-wiiu PRIVATE
    "-Wl,--version-script=${PROJECT_SOURCE_DIR}/boto/exports.map" -Wl,--no-undefined -Wl,-Bsymbolic
    -Wl,--gc-sections -Wl,-z,noexecstack)
  set_target_properties(boto-wiiu PROPERTIES LINK_DEPENDS ${PROJECT_SOURCE_DIR}/boto/exports.map)
endif()

# The driver: games without Boto VR. Not installed.
option(BOTO_WIIU_TEST "Build boto-wiiu-test" ON)
if(BOTO_WIIU_TEST)
  add_executable(boto-wiiu-test boto/test_driver.cpp boto/test_vulkan.cpp)
  target_include_directories(boto-wiiu-test PRIVATE
    ${PROJECT_SOURCE_DIR}/../N64/rt64/src/contrib/stb)
  target_link_libraries(boto-wiiu-test PRIVATE boto-wiiu Threads::Threads ${CMAKE_DL_LIBS})
endif()
