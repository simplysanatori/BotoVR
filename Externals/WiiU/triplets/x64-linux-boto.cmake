# The static libraries of vcpkg.json for the PC package on Linux: scripts/build-wiiu.sh.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME Linux)
set(VCPKG_BUILD_TYPE release)
# No paths of the computer that builds it in the libraries.
if(BUILDTREES_DIR)
  set(VCPKG_C_FLAGS "-ffile-prefix-map=${BUILDTREES_DIR}=libs")
  set(VCPKG_CXX_FLAGS "${VCPKG_C_FLAGS}")
endif()
