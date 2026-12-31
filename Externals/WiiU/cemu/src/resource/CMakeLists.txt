add_library(CemuResource)

set_property(TARGET CemuResource PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

cemu_use_precompiled_header(CemuResource)

# .S files are used for resource embedding on Linux+macOS currently, we can drop this once C/C++ #embed is generally available
if(NOT MSVC)
    enable_language(ASM)
endif()

# icon resources
target_sources(CemuResource PRIVATE
embedded/resources.cpp
embedded/resources.h
)

if(UNIX)
    if(NOT APPLE)
        target_sources(CemuResource PRIVATE embedded/fontawesome.S)
    else()
        target_sources(CemuResource PRIVATE embedded/fontawesome_macos.S)
    endif()
elseif(BOTO_HOST) # no cemu.rc: the same two names from a C++ file
    file(READ fontawesome-webfont.ttf font HEX)
    string(REGEX REPLACE "(................................)" "\\1\n" font "${font}")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "'\\\\x\\1'," font "${font}")
    file(CONFIGURE OUTPUT fontawesome.cpp CONTENT "extern char const g_fontawesome_data[] = {
${font}
};
extern int const g_fontawesome_size = sizeof(g_fontawesome_data);
")
    target_sources(CemuResource PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/fontawesome.cpp)
endif()

target_sources(CemuResource PRIVATE CafeDefaultFont.cpp)

target_include_directories(CemuResource PUBLIC "../")

target_link_libraries(CemuResource PRIVATE CemuCommon)
