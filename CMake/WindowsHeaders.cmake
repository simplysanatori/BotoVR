# For the Wii U and N64 libraries built on Linux: Windows' headers in the spelling Cemu and RT64 have,
# which only a disk that ignores case finds.
if(WIN32 AND NOT CMAKE_HOST_WIN32)
  foreach(name Dbghelp Psapi ShellScalingAPI Shlobj TlHelp32 Windows WinSock2 WS2tcpip)
    string(TOLOWER ${name} real)
    file(CONFIGURE OUTPUT headers/${name}.h CONTENT "#include <${real}.h>\n")
  endforeach()
  include_directories(SYSTEM ${CMAKE_BINARY_DIR}/headers)
endif()
