add_library(uicommon
  AutoUpdate.cpp
  AutoUpdate.h
  CommandLineParse.cpp
  CommandLineParse.h
  DiscordPresence.cpp
  DiscordPresence.h
  GameCovers.cpp
  GameCovers.h
  OnlineHttp.cpp
  OnlineHttp.h
  GameFile.cpp
  GameFile.h
  GameFileCache.cpp
  GameFileCache.h
  NetPlayIndex.cpp
  NetPlayIndex.h
  ProblemReport.cpp
  ProblemReport.h
  ProblemReportSend.cpp
  ProblemReportSend.h
  ResourcePack/Manager.cpp
  ResourcePack/Manager.h
  ResourcePack/Manifest.cpp
  ResourcePack/Manifest.h
  ResourcePack/ResourcePack.cpp
  ResourcePack/ResourcePack.h
  UICommon.cpp
  UICommon.h
)

target_link_libraries(uicommon
PUBLIC
  common
  core
  cpp-optparse
  MINIZIP::minizip-ng
  pugixml

  OnlineLibrary

PRIVATE
  fmt::fmt
  $<$<BOOL:APPLE>:${IOK_LIBRARY}>
)

if ((DEFINED CMAKE_ANDROID_ARCH_ABI AND CMAKE_ANDROID_ARCH_ABI MATCHES "x86|x86_64") OR
    (NOT DEFINED CMAKE_ANDROID_ARCH_ABI AND _M_X86_64))
  target_link_libraries(uicommon PRIVATE bdisasm)
endif()

if(UNIX AND NOT APPLE AND NOT ANDROID AND ENABLE_QT)
  find_package(Qt6 REQUIRED COMPONENTS DBus)
  target_sources(uicommon PRIVATE DBusUtils.cpp)
  target_compile_definitions(uicommon PRIVATE -DHAVE_QTDBUS=1)
  target_link_libraries(uicommon PUBLIC Qt6::DBus)
endif()

# Report a Problem. The address reports are sent to is in the environment (BOTOVR_REPORT_DSN, or the
# file BOTOVR_REPORT_DSN_FILE), not in the cache, and is never printed. The header it goes into can be
# kept out of the build folder (BOTOVR_REPORT_CONFIG_DIR). See Tools/report-dsn.sh.
set(BOTOVR_REPORT_DSN_VALUE "$ENV{BOTOVR_REPORT_DSN}")
if(BOTOVR_REPORT_DSN_VALUE STREQUAL "" AND EXISTS "$ENV{BOTOVR_REPORT_DSN_FILE}")
  file(STRINGS "$ENV{BOTOVR_REPORT_DSN_FILE}" BOTOVR_REPORT_DSN_VALUE LIMIT_COUNT 1)
endif()
if(BOTOVR_REPORT_DSN_VALUE MATCHES "^https?://[A-Za-z0-9]+@[A-Za-z0-9.:-]+/([A-Za-z0-9._/-]*/)?[0-9]+$")
  message(STATUS "Report DSN: found")
else()
  if(NOT BOTOVR_REPORT_DSN_VALUE STREQUAL "")
    message(WARNING "The report DSN is not a Sentry DSN and is not used (its value is not printed)")
  endif()
  set(BOTOVR_REPORT_DSN_VALUE "")
  message(STATUS "Report DSN: not found")
endif()
if(BOTOVR_RELEASE_BUILD)
  set(BOTOVR_REPORT_ENVIRONMENT_VALUE "production")
else()
  set(BOTOVR_REPORT_ENVIRONMENT_VALUE "development")
endif()
set(BOTOVR_REPORT_CONFIG_DIR_VALUE "$ENV{BOTOVR_REPORT_CONFIG_DIR}")
if(BOTOVR_REPORT_CONFIG_DIR_VALUE STREQUAL "")
  set(BOTOVR_REPORT_CONFIG_DIR_VALUE "${CMAKE_CURRENT_BINARY_DIR}/report")
endif()
configure_file(botovr_report_config.h.in "${BOTOVR_REPORT_CONFIG_DIR_VALUE}/botovr_report_config.h" @ONLY
               FILE_PERMISSIONS OWNER_READ OWNER_WRITE)
set_source_files_properties(ProblemReportSend.cpp PROPERTIES
  INCLUDE_DIRECTORIES "${BOTOVR_REPORT_CONFIG_DIR_VALUE}")
target_compile_definitions(uicommon PRIVATE BOTOVR_VERSION="${BOTOVR_VERSION}")
if(ENABLE_TESTS AND NOT BOTOVR_RELEASE_BUILD)
  target_compile_definitions(uicommon PRIVATE BOTOVR_TEST_HOOKS)
endif()

if(ENABLE_VR)
  target_sources(uicommon PRIVATE RomMSession.cpp RomMSession.h VRGames.cpp VRGames.h)
endif()

if(X11_FOUND)
  target_sources(uicommon PRIVATE X11Utils.cpp)
  target_link_libraries(uicommon PUBLIC PkgConfig::XRANDR PkgConfig::X11)
endif()

if(TARGET LibUSB::LibUSB)
  target_link_libraries(uicommon PRIVATE LibUSB::LibUSB)
endif()

if(USE_DISCORD_PRESENCE)
  target_compile_definitions(uicommon PRIVATE -DUSE_DISCORD_PRESENCE)
  target_link_libraries(uicommon PRIVATE discord-rpc)
endif()

if(MSVC)
  # Add precompiled header
  target_link_libraries(uicommon PRIVATE use_pch)
endif()
