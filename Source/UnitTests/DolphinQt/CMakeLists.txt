# The VR home panel's Qt side (DolphinQt/VRMirror, DolphinQt/VROffscreen), built into the tests
# binary from DolphinQt's own files and run on Qt's offscreen platform. No Q_OBJECT in them: no moc.
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
if (Qt6_VERSION VERSION_GREATER_EQUAL 6.10.0)
  find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)
endif()

add_dolphin_test(VRMirrorTest
  VRMirrorTest.cpp
  VROffscreenTest.cpp
  ${CMAKE_SOURCE_DIR}/Source/Core/DolphinQt/VRMirror.cpp
  ${CMAKE_SOURCE_DIR}/Source/Core/DolphinQt/VROffscreen.cpp
)
target_link_libraries(VRMirrorTest PUBLIC Qt6::Widgets)
if (TARGET Qt6::GuiPrivate)
  target_link_libraries(VRMirrorTest PUBLIC Qt6::GuiPrivate)
endif()
target_include_directories(VRMirrorTest PRIVATE ${Qt6Gui_PRIVATE_INCLUDE_DIRS})
target_compile_definitions(VRMirrorTest PRIVATE
  -DQT_USE_QSTRINGBUILDER
  -DQT_NO_CAST_FROM_ASCII
  -DQT_NO_CAST_TO_ASCII
)
