# libboto-wiiu for the Steam Frame, built on another machine with clang and lld:
#   cmake ... -DCMAKE_TOOLCHAIN_FILE=Externals/WiiU/toolchain-aarch64.cmake -DBOTO_WIIU_SYSROOT=FOLDER
# FOLDER holds an arm64 Linux' usr/include and usr/lib.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES BOTO_WIIU_SYSROOT)
set(CMAKE_SYSROOT ${BOTO_WIIU_SYSROOT})
set(CMAKE_FIND_ROOT_PATH ${BOTO_WIIU_SYSROOT})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
# Not ONLY: the static libraries (BOTO_WIIU_LIBS) are elsewhere.
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)

set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_ASM_COMPILER clang)
foreach (language C CXX ASM)
  set(CMAKE_${language}_COMPILER_TARGET aarch64-linux-gnu)
endforeach()
file(GLOB gcc ${BOTO_WIIU_SYSROOT}/usr/lib/gcc/*/*)
if (gcc)
  # Only the sysroot's own, not the building machine's cross gcc.
  foreach (language C CXX)
    set(CMAKE_${language}_FLAGS_INIT "--gcc-install-dir=${gcc}")
  endforeach()
endif()
foreach (kind EXE SHARED MODULE)
  set(CMAKE_${kind}_LINKER_FLAGS_INIT "-fuse-ld=lld")
endforeach()
