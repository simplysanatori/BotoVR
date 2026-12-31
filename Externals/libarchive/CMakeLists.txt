# libarchive's readers of 7z and rar, for Windows and Android (GameMods/Libarchive.cpp). Elsewhere
# bsdtar does it.
dolphin_fetchcontent_declare(
  libarchive
  GIT_REPOSITORY https://github.com/libarchive/libarchive.git
  # 3.8.12
  GIT_TAG 68acf70c1fb6e490e45bbd0c29590945c29a069d
  # Its own CMake looks for the system's libraries: not used.
  SOURCE_SUBDIR contrib/android
)
FetchContent_MakeAvailable(libarchive)

add_library(archive STATIC
  "${libarchive_SOURCE_DIR}/libarchive/archive_acl.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_blake2s_ref.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_blake2sp_ref.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_check_magic.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_crc32.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_entry.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_entry_sparse.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_entry_xattr.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_options.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_ppmd7.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_ppmd8.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_rb.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_read.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_read_add_passphrase.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_read_open_filename.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_read_set_options.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_read_support_filter_none.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_read_support_format_7zip.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_read_support_format_rar.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_read_support_format_rar5.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_string.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_string_sprintf.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_time.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_util.c"
  "${libarchive_SOURCE_DIR}/libarchive/archive_virtual.c"
)
target_include_directories(archive PUBLIC "${libarchive_SOURCE_DIR}/libarchive")
if(WIN32)
  target_sources(archive PRIVATE
    "${libarchive_SOURCE_DIR}/libarchive/archive_random.c"
    "${libarchive_SOURCE_DIR}/libarchive/archive_windows.c"
  )
  target_compile_definitions(archive PRIVATE
    PLATFORM_CONFIG_H="${CMAKE_CURRENT_SOURCE_DIR}/config_windows.h"
    _CRT_SECURE_NO_DEPRECATE
    _CRT_NONSTDC_NO_WARNINGS
  )
  target_link_libraries(archive PRIVATE bcrypt)
else()
  target_include_directories(archive PRIVATE "${libarchive_SOURCE_DIR}/contrib/android/include")
  # The configuration for Android it comes with.
  target_compile_definitions(archive PRIVATE
    PLATFORM_CONFIG_H="${libarchive_SOURCE_DIR}/contrib/android/config/android.h"
    _GNU_SOURCE
  )
endif()
target_compile_definitions(archive
  PRIVATE
    # What 7z files need besides.
    HAVE_LZMA_H=1
    HAVE_BZLIB_H=1
    HAVE_LIBBZ2=1
    HAVE_ZSTD_H=1
    HAVE_LIBZSTD=1
  PUBLIC LIBARCHIVE_STATIC
)
target_link_libraries(archive PRIVATE LibLZMA::LibLZMA BZip2::BZip2 zstd::zstd ZLIB::ZLIB)
