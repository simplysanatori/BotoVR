# libboto-n64: mupen64plus-core, rsp-hle and RT64 in one library with the interface of boto/boto_n64.h.
# A project of its own: Boto VR loads the library at run time and builds without it.
#
#   cmake -S Externals/N64 -B BUILD -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
#         -DCMAKE_BUILD_TYPE=Release -DBOTO_N64_DXC=FOLDER
#
# FOLDER is RT64's prebuilt shader compiler (src/contrib/dxc of its repository: bin/ and lib/). It runs
# on the machine that builds, also in a cross build (toolchain-aarch64.cmake).
cmake_minimum_required(VERSION 3.20)
project(boto-n64 LANGUAGES C CXX ASM)

set(BOTO_N64_DXC "" CACHE PATH "RT64's prebuilt shader compiler, the folder with bin/ and lib/")
option(BOTO_N64_RT64 "Build RT64 in: without it a game runs with no picture" ON)
option(BOTO_N64_TESTS "Build the test driver" ON)

# The Adreno driver of standalone headsets has subgroup operations in compute shaders only. Boto VR asks
# a GPU for what is built here: VulkanContext.cpp, use_n64.
set(WAVE_OPS ON)
if (ANDROID)
  set(WAVE_OPS OFF)
endif()
option(BOTO_N64_WAVE_OPS "Subgroup operations in RT64's pixel shaders" ${WAVE_OPS})

if (NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_VISIBILITY_PRESET hidden)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)
if (WIN32)
  # The C++ runtime goes inside, so nothing has to be beside the library.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
  add_compile_definitions(EXPORT=) # mupen64plus' own word for its interface: boto/exports.def instead
endif()
# In every configuration: the asserts of all three stop the whole program at things a game can do.
add_compile_definitions(NDEBUG)

find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)

set(VULKAN_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/rt64/src/contrib/plume/contrib/Vulkan-Headers/include)
set(STUBS ${CMAKE_CURRENT_SOURCE_DIR}/boto/stubs)

# mupen64plus-core

set(CORE ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-core)
set(CORE_SRC ${CORE}/src)
set(CORE_FILES ${CORE_SRC}/osal/files_unix.c)
if (WIN32)
  set(CORE_FILES ${CMAKE_CURRENT_SOURCE_DIR}/boto/files_win32.c)
endif()
add_library(n64-core STATIC
  ${CORE_SRC}/api/callbacks.c
  ${CORE_SRC}/api/common.c
  ${CORE_SRC}/api/config.c
  ${CORE_SRC}/api/debugger.c
  ${CORE_SRC}/api/frontend.c
  ${CORE_SRC}/backends/api/video_capture_backend.c
  ${CORE_SRC}/backends/plugins_compat/audio_plugin_compat.c
  ${CORE_SRC}/backends/plugins_compat/input_plugin_compat.c
  ${CORE_SRC}/backends/clock_ctime_plus_delta.c
  ${CORE_SRC}/backends/dummy_video_capture.c
  ${CORE_SRC}/backends/file_storage.c
  ${CORE_SRC}/device/cart/af_rtc.c
  ${CORE_SRC}/device/cart/cart.c
  ${CORE_SRC}/device/cart/cart_rom.c
  ${CORE_SRC}/device/cart/eeprom.c
  ${CORE_SRC}/device/cart/flashram.c
  ${CORE_SRC}/device/cart/is_viewer.c
  ${CORE_SRC}/device/cart/sram.c
  ${CORE_SRC}/device/controllers/game_controller.c
  ${CORE_SRC}/device/controllers/vru_controller.c
  ${CORE_SRC}/device/controllers/paks/biopak.c
  ${CORE_SRC}/device/controllers/paks/mempak.c
  ${CORE_SRC}/device/controllers/paks/rumblepak.c
  ${CORE_SRC}/device/controllers/paks/transferpak.c
  ${CORE_SRC}/device/dd/dd_controller.c
  ${CORE_SRC}/device/dd/disk.c
  ${CORE_SRC}/device/device.c
  ${CORE_SRC}/device/gb/gb_cart.c
  ${CORE_SRC}/device/gb/m64282fp.c
  ${CORE_SRC}/device/gb/mbc3_rtc.c
  ${CORE_SRC}/device/memory/memory.c
  ${CORE_SRC}/device/pif/bootrom_hle.c
  ${CORE_SRC}/device/pif/cic.c
  ${CORE_SRC}/device/pif/n64_cic_nus_6105.c
  ${CORE_SRC}/device/pif/pif.c
  ${CORE_SRC}/device/r4300/cached_interp.c
  ${CORE_SRC}/device/r4300/cp0.c
  ${CORE_SRC}/device/r4300/cp1.c
  ${CORE_SRC}/device/r4300/cp2.c
  ${CORE_SRC}/device/r4300/idec.c
  ${CORE_SRC}/device/r4300/interrupt.c
  ${CORE_SRC}/device/r4300/pure_interp.c
  ${CORE_SRC}/device/r4300/r4300_core.c
  ${CORE_SRC}/device/r4300/tlb.c
  ${CORE_SRC}/device/rcp/ai/ai_controller.c
  ${CORE_SRC}/device/rcp/mi/mi_controller.c
  ${CORE_SRC}/device/rcp/pi/pi_controller.c
  ${CORE_SRC}/device/rcp/rdp/fb.c
  ${CORE_SRC}/device/rcp/rdp/rdp_core.c
  ${CORE_SRC}/device/rcp/ri/ri_controller.c
  ${CORE_SRC}/device/rcp/rsp/rsp_core.c
  ${CORE_SRC}/device/rcp/si/si_controller.c
  ${CORE_SRC}/device/rcp/vi/vi_controller.c
  ${CORE_SRC}/device/rdram/rdram.c
  ${CORE_SRC}/main/cheat.c
  ${CORE_SRC}/main/main.c
  ${CORE_SRC}/main/rom.c
  ${CORE_SRC}/main/savestates.c
  ${CORE_SRC}/main/util.c
  ${CORE_SRC}/main/workqueue.c
  ${CORE_FILES}
  ${CORE_SRC}/plugin/dummy_audio.c
  ${CORE_SRC}/plugin/dummy_input.c
  ${CORE_SRC}/plugin/dummy_rsp.c
  ${CORE_SRC}/plugin/dummy_video.c
  ${CORE_SRC}/plugin/plugin.c
  ${CORE}/subprojects/md5/md5.c
  ${CORE}/subprojects/minizip/ioapi.c
  ${CORE}/subprojects/minizip/unzip.c
  ${CORE}/subprojects/minizip/zip.c)
target_include_directories(n64-core PUBLIC ${CORE_SRC} ${CORE_SRC}/api boto ${STUBS}
  ${CORE}/subprojects ${CORE}/subprojects/md5 ${CORE}/subprojects/xxhash)
target_compile_definitions(n64-core PUBLIC M64P_PARALLEL ACCURATE_FPU_BEHAVIOR NO_KEYBINDINGS NOCRYPT
  NOUNCRYPT _GNU_SOURCE)
target_link_libraries(n64-core PUBLIC Threads::Threads ZLIB::ZLIB $<$<NOT:$<PLATFORM_ID:Windows>>:m>)

if (CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
  # The recompiler (new_dynarec). Its assembly needs the offsets of the core's structures, which are
  # read out of an object file made with the same options.
  target_compile_definitions(n64-core PUBLIC DYNAREC NEW_DYNAREC=4)
  add_library(n64-core-offsets OBJECT ${CORE_SRC}/asm_defines/asm_defines.c)
  target_include_directories(n64-core-offsets PRIVATE $<TARGET_PROPERTY:n64-core,INCLUDE_DIRECTORIES>)
  target_compile_definitions(n64-core-offsets PRIVATE $<TARGET_PROPERTY:n64-core,COMPILE_DEFINITIONS>)
  set(OFFSETS ${CMAKE_CURRENT_BINARY_DIR}/asm_defines)
  file(MAKE_DIRECTORY ${OFFSETS})
  add_custom_command(OUTPUT ${OFFSETS}/asm_defines_gas.h
    COMMAND ${CMAKE_COMMAND} -E rm -f ${OFFSETS}/asm_defines_gas.h ${OFFSETS}/asm_defines_nasm.h
    COMMAND bash ${CORE}/tools/gen_asm_script.sh ${OFFSETS} $<TARGET_OBJECTS:n64-core-offsets>
    DEPENDS n64-core-offsets $<TARGET_OBJECTS:n64-core-offsets> ${CORE}/tools/gen_asm_script.sh
    VERBATIM)
  target_sources(n64-core PRIVATE ${CORE_SRC}/device/r4300/new_dynarec/new_dynarec.c
    ${CORE_SRC}/device/r4300/new_dynarec/arm64/linkage_arm64.S ${OFFSETS}/asm_defines_gas.h)
  target_include_directories(n64-core PRIVATE ${OFFSETS})
  set_source_files_properties(${CORE_SRC}/device/r4300/new_dynarec/arm64/linkage_arm64.S
    PROPERTIES OBJECT_DEPENDS ${OFFSETS}/asm_defines_gas.h)
else()
  # The recompiler for x86-64 needs nasm: the cached interpreter instead.
  target_compile_definitions(n64-core PUBLIC NO_ASM)
endif()

# rsp-hle

set(RSP ${CMAKE_CURRENT_SOURCE_DIR}/mupen64plus-rsp-hle/src)
add_library(n64-rsp STATIC ${RSP}/alist.c ${RSP}/alist_audio.c ${RSP}/alist_naudio.c
  ${RSP}/alist_nead.c ${RSP}/audio.c ${RSP}/cicx105.c ${RSP}/hle.c ${RSP}/hvqm.c ${RSP}/jpeg.c
  ${RSP}/memory.c ${RSP}/mp3.c ${RSP}/musyx.c ${RSP}/plugin.c ${RSP}/re2.c)
target_include_directories(n64-rsp PRIVATE ${RSP} ${CORE_SRC}/api)
target_compile_options(n64-rsp PRIVATE $<IF:$<BOOL:${MSVC}>,/fp:fast,-ffast-math>)
foreach (name PluginStartup PluginShutdown PluginGetVersion DoRspCycles InitiateRSP RomClosed)
  target_compile_definitions(n64-rsp PRIVATE ${name}=hle_${name})
endforeach()

# The library

add_library(boto-n64 SHARED boto/boto_core.c boto/boto_n64.cpp boto/games.S)
set_source_files_properties(boto/games.S PROPERTIES
  COMPILE_OPTIONS "-I${CORE}/data" OBJECT_DEPENDS ${CORE}/data/mupen64plus.ini)
target_include_directories(boto-n64 PRIVATE boto ${VULKAN_HEADERS})
target_link_libraries(boto-n64 PRIVATE n64-core n64-rsp)
if (WIN32)
  target_sources(boto-n64 PRIVATE boto/exports.def)
  target_link_options(boto-n64 PRIVATE /OPT:REF /OPT:ICF /INCREMENTAL:NO)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
else()
  # No missing names: one of SDL's would bind to Boto VR's own SDL when the library is loaded.
  target_link_options(boto-n64 PRIVATE
    -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/boto/exports.map
    -Wl,--no-undefined -Wl,-Bsymbolic -Wl,--gc-sections)
endif()
set_target_properties(boto-n64 PROPERTIES LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/boto/exports.map)

# RT64

if (BOTO_N64_RT64)
  if (NOT EXISTS "${BOTO_N64_DXC}/bin")
    message(FATAL_ERROR "BOTO_N64_DXC: the folder of RT64's shader compiler, with bin/ and lib/")
  endif()
  set(RT64_DXC_DIR "${BOTO_N64_DXC}")
  if (CMAKE_CROSSCOMPILING)
    # RT64 turns shaders into C files with this, on the machine that builds.
    find_program(BOTO_N64_HOST_CXX NAMES clang++ g++ c++ NO_CMAKE_PATH
      NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    set(FILE_TO_C ${CMAKE_BINARY_DIR}/host/file_to_c)
    file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/host)
    execute_process(COMMAND ${BOTO_N64_HOST_CXX} -std=c++17 -O2 -o ${FILE_TO_C}
      ${CMAKE_CURRENT_SOURCE_DIR}/rt64/src/tools/file_to_c/file_to_c.cpp COMMAND_ERROR_IS_FATAL ANY)
    add_executable(file_to_c IMPORTED GLOBAL)
    set_target_properties(file_to_c PROPERTIES IMPORTED_LOCATION ${FILE_TO_C})
  endif()

  # Its settings. No SDL, no X11 and no file dialogs: boto/stubs.
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  set(RT64_STATIC ON)
  set(RT64_BUILD_PLUGIN OFF)
  set(RT64_VULKAN_ONLY ON) # Boto VR's device
  set(RT64_SDL_WINDOW_VULKAN ON)
  set(RT64_VR ON)
  set(RT64_WAVE_OPS ${BOTO_N64_WAVE_OPS})
  set(ZSTD_BUILD_PROGRAMS OFF)
  set(ZSTD_BUILD_SHARED OFF)
  if (ANDROID)
    set(ZSTD_BUILD_DICTBUILDER OFF) # its qsort_r came with Android 16, and nothing here uses it
  endif()
  set(SDL2_DIR ${STUBS})
  set(NFD ${CMAKE_CURRENT_SOURCE_DIR}/rt64/src/contrib/nativefiledialog-extended/src/include)
  add_library(nfd INTERFACE)
  target_include_directories(nfd INTERFACE ${NFD})
  add_compile_definitions(RT64_VR=1 PLUME_VULKAN_CREATE_HOOKS=1)
  add_subdirectory(rt64 EXCLUDE_FROM_ALL)

  # Not in here: ImGui on SDL, and the test headset's old host.
  get_target_property(sources rt64 SOURCES)
  list(FILTER sources EXCLUDE REGEX "imgui_impl_sdl2_custom\\.cpp$|n64vr_test_host\\.cpp$")
  set_property(TARGET rt64 PROPERTY SOURCES ${sources})

  target_sources(boto-n64 PRIVATE boto/stubs/rt64_none.cpp)
  if (EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/boto/video.cpp)
    target_sources(boto-n64 PRIVATE boto/video.cpp)
    target_compile_definitions(boto-n64 PRIVATE BOTO_N64_HAS_VIDEO)
    if (BOTO_N64_WAVE_OPS)
      target_compile_definitions(boto-n64 PRIVATE BOTO_N64_WAVE_OPS)
    endif()
  endif()
  target_include_directories(boto-n64 PRIVATE rt64/src rt64/src/contrib rt64/src/contrib/plume
    rt64/src/contrib/imgui
    rt64/src/contrib/hlslpp/include ${NFD} ${CMAKE_BINARY_DIR}/src)
  target_compile_definitions(boto-n64 PRIVATE HLSL_CPU FFX_GCC)
  if (WIN32)
    target_compile_definitions(boto-n64 PRIVATE RT64_BUILD_PLUGIN __PRFCHWINTRIN_H) # as rt64 has them
  else()
    target_compile_definitions(boto-n64 PRIVATE RT64_SDL_WINDOW_VULKAN)
  endif()
  target_link_libraries(boto-n64 PRIVATE rt64 ${CMAKE_DL_LIBS})
endif()

if (BOTO_N64_TESTS)
  add_executable(boto-n64-test boto/test_driver.cpp boto/test_vulkan.cpp)
  target_include_directories(boto-n64-test PRIVATE ${VULKAN_HEADERS} rt64/src/contrib/stb)
  target_link_libraries(boto-n64-test PRIVATE boto-n64 Threads::Threads ${CMAKE_DL_LIBS})
endif()
