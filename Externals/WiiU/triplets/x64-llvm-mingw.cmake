# The static libraries for boto-wiiu.dll. BOTO_LLVM_MINGW in the environment names llvm-mingw's folder.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME MinGW)
set(VCPKG_BUILD_TYPE release)
set(VCPKG_ENV_PASSTHROUGH BOTO_LLVM_MINGW)
set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE "${CMAKE_CURRENT_LIST_DIR}/../../../CMake/toolchain-llvm-mingw.cmake")
# No paths of the computer that builds them.
set(VCPKG_C_FLAGS "-ffile-prefix-map=${CURRENT_BUILDTREES_DIR}=libs")
set(VCPKG_CXX_FLAGS "${VCPKG_C_FLAGS}")
