# The static libraries of vcpkg.json for Android: scripts/build-wiiu-android.sh.
# Android 10 (29) is the oldest a headset has, and the first with thread_local of its own.
set(VCPKG_TARGET_ARCHITECTURE arm64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME Android)
set(VCPKG_CMAKE_SYSTEM_VERSION 29)
set(VCPKG_MAKE_BUILD_TRIPLET "--host=aarch64-linux-android")
set(VCPKG_CMAKE_CONFIGURE_OPTIONS -DANDROID_ABI=arm64-v8a -DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON)
set(VCPKG_BUILD_TYPE release)
# No paths of the computer that builds it in the libraries.
if(BUILDTREES_DIR)
  set(VCPKG_C_FLAGS "-ffile-prefix-map=${BUILDTREES_DIR}=libs")
  set(VCPKG_CXX_FLAGS "${VCPKG_C_FLAGS}")
endif()
