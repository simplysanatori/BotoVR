# RT64 and plume ask for SDL2: they get boto/stubs/SDL.h, and nothing to link.
if (NOT TARGET SDL2::SDL2)
  add_library(SDL2::SDL2 INTERFACE IMPORTED)
  target_include_directories(SDL2::SDL2 INTERFACE "${CMAKE_CURRENT_LIST_DIR}")
endif()
set(SDL2_INCLUDE_DIRS "${CMAKE_CURRENT_LIST_DIR}")
set(SDL2_LIBRARIES SDL2::SDL2)
set(SDL2_FOUND TRUE)
