# The Wii U and N64 libraries for Windows x64, built on Linux with llvm-mingw:
#   cmake ... -DCMAKE_TOOLCHAIN_FILE=CMake/toolchain-llvm-mingw.cmake -DBOTO_LLVM_MINGW=FOLDER
# FOLDER is an unpacked llvm-mingw release (ucrt, x86_64). It can come from the environment instead.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

if(NOT BOTO_LLVM_MINGW)
  set(BOTO_LLVM_MINGW "$ENV{BOTO_LLVM_MINGW}")
endif()
if(NOT EXISTS "${BOTO_LLVM_MINGW}/bin/x86_64-w64-mingw32-clang")
  message(FATAL_ERROR "BOTO_LLVM_MINGW is needed: the folder of llvm-mingw")
endif()
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES BOTO_LLVM_MINGW)

set(prefix "${BOTO_LLVM_MINGW}/bin/x86_64-w64-mingw32-")
set(CMAKE_C_COMPILER "${prefix}clang")
set(CMAKE_CXX_COMPILER "${prefix}clang++")
set(CMAKE_ASM_COMPILER "${prefix}clang")
set(CMAKE_RC_COMPILER "${prefix}windres")
set(CMAKE_AR "${prefix}ar" CACHE FILEPATH "")
set(CMAKE_RANLIB "${prefix}ranlib" CACHE FILEPATH "")

# CMake reads this file twice, and vcpkg adds its own folder in between.
list(APPEND CMAKE_FIND_ROOT_PATH "${BOTO_LLVM_MINGW}/x86_64-w64-mingw32")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
# Not ONLY: the static libraries and SDL2's stand-in are elsewhere.
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)

# vcpkg's own flags, when it builds with this file.
foreach(language C CXX)
  string(APPEND CMAKE_${language}_FLAGS_INIT " ${VCPKG_${language}_FLAGS}")
endforeach()
# The C++ runtime goes inside, so nothing has to be beside the library.
foreach(kind EXE SHARED MODULE)
  set(CMAKE_${kind}_LINKER_FLAGS_INIT "-static")
endforeach()
