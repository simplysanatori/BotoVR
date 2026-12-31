add_dolphin_test(MMIOTest MMIOTest.cpp)
add_dolphin_test(PageFaultTest PageFaultTest.cpp)
add_dolphin_test(CoreTimingTest CoreTimingTest.cpp)
add_dolphin_test(CPUManagerTest CPUManagerTest.cpp)
add_dolphin_test(NetPlayTest NetPlayTest.cpp)
add_dolphin_test(PatchAllowlistTest PatchAllowlistTest.cpp)
add_dolphin_test(GameModsTest GameModsTest.cpp)
add_dolphin_test(GameModsPacksTest GameModsPacksTest.cpp)
add_dolphin_test(GameCoversTest GameCoversTest.cpp)
add_dolphin_test(ModeSwitchTest ModeSwitchTest.cpp)
add_dolphin_test(WiiUSoundTest WiiUSoundTest.cpp)
add_dolphin_test(WiiUTouchpadTest WiiUTouchpadTest.cpp)
add_dolphin_test(ProblemReportTest ProblemReportTest.cpp)
# The environment a report names (UICommon): "production" in a release build. CI's versioned PC
# builds are release builds and run these tests too.
if(BOTOVR_RELEASE_BUILD)
  set(BOTOVR_TEST_REPORT_ENVIRONMENT production)
else()
  set(BOTOVR_TEST_REPORT_ENVIRONMENT development)
endif()
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/report_environment/report_environment.h"
     CONTENT "#define BOTOVR_TEST_REPORT_ENVIRONMENT \"@BOTOVR_TEST_REPORT_ENVIRONMENT@\"\n" @ONLY)
target_include_directories(ProblemReportTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/report_environment")
add_dolphin_test(SelfUpdateTest SelfUpdateTest.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_dolphin_test(CrashRecordTest CrashRecordTest.cpp)
endif()

if(ENABLE_VR)
  add_dolphin_test(WiimoteMotionTrackerTest HW/WiimoteMotionTrackerTest.cpp)
  add_dolphin_test(VRPatchTest VRPatch/VRPatchTest.cpp)
  add_dolphin_test(ArmCannonPatchTest VRPatch/ArmCannonPatchTest.cpp)
  add_dolphin_test(FirstPersonPatchTest VRPatch/FirstPersonPatchTest.cpp)
  add_dolphin_test(FrameRatePatchTest VRPatch/FrameRatePatchTest.cpp)
  add_dolphin_test(MetroidStatePatchTest VRPatch/MetroidStatePatchTest.cpp)
  add_dolphin_test(KartPatchTest VRPatch/KartPatchTest.cpp)
endif()

add_dolphin_test(DSPAcceleratorTest DSP/DSPAcceleratorTest.cpp)
add_dolphin_test(DSPAssemblyTest
  DSP/DSPAssemblyTest.cpp
  DSP/DSPTestBinary.cpp
  DSP/DSPTestText.cpp
  DSP/HermesBinary.cpp
  DSP/HermesText.cpp
)

add_dolphin_test(ESFormatsTest IOS/ES/FormatsTest.cpp)

add_dolphin_test(FileSystemTest IOS/FS/FileSystemTest.cpp)

add_dolphin_test(SkylandersTest IOS/USB/SkylandersTest.cpp)

if(_M_X86_64)
  add_dolphin_test(PowerPCTest
    PowerPC/DivUtilsTest.cpp
    PowerPC/PageTableHostMappingTest.cpp
    PowerPC/Jit64Common/ConvertDoubleToSingle.cpp
    PowerPC/Jit64Common/Fres.cpp
    PowerPC/Jit64Common/Frsqrte.cpp
  )
elseif(_M_ARM_64)
  add_dolphin_test(PowerPCTest
    PowerPC/DivUtilsTest.cpp
    PowerPC/PageTableHostMappingTest.cpp
    PowerPC/JitArm64/ConvertSingleDouble.cpp
    PowerPC/JitArm64/FPRF.cpp
    PowerPC/JitArm64/Fres.cpp
    PowerPC/JitArm64/Frsqrte.cpp
    PowerPC/JitArm64/MovI2R.cpp
  )
else()
  add_dolphin_test(PowerPCTest
    PowerPC/DivUtilsTest.cpp
    PowerPC/PageTableHostMappingTest.cpp
  )
endif()

target_sources(PowerPCTest PRIVATE
  PowerPC/TestValues.h
  StubJit.h
)

add_dolphin_test(N64Test N64/GameSharkTest.cpp N64/N64CodesTest.cpp N64/N64GameTest.cpp
                 N64/N64RomTest.cpp)
target_include_directories(N64Test PRIVATE ${PROJECT_SOURCE_DIR}/Externals/Vulkan-Headers/include)
# Libraries that stand in for libboto-n64, where only the tests find them. The second has another
# version of the interface.
foreach(fake IN ITEMS fake-n64 fake-n64-other)
  add_library(${fake} MODULE EXCLUDE_FROM_ALL N64/FakeBotoN64.cpp N64/FakeBotoN64.h)
  target_include_directories(${fake} PRIVATE
    ${PROJECT_SOURCE_DIR}/Externals/N64
    ${PROJECT_SOURCE_DIR}/Externals/Vulkan-Headers/include
  )
  set_target_properties(${fake} PROPERTIES
    OUTPUT_NAME boto-n64
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/${fake}"
  )
  if(WIN32)
    set_target_properties(${fake} PROPERTIES PREFIX "")
  elseif(APPLE)
    set_target_properties(${fake} PROPERTIES SUFFIX ".dylib")
  endif()
  add_dependencies(tests ${fake})
endforeach()
target_compile_definitions(fake-n64-other PRIVATE FAKE_N64_API=999)
