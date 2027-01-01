cmake_minimum_required(VERSION 3.20)
project(DeviceControl CXX RC)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Where the executables go. TEST_IDENTITY gives the app another identity, to try it next to the installed one.
set(OUT_DIR ${CMAKE_SOURCE_DIR}/dist CACHE PATH "")
option(TEST_IDENTITY "" OFF)
if(TEST_IDENTITY)
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-DTEST_COPY> "$<$<COMPILE_LANGUAGE:CXX>:-DAPP_ID=L\"DeviceControlTest\">" "$<$<COMPILE_LANGUAGE:CXX>:-DAPP_NAME=L\"Device Control Test\">" "$<$<COMPILE_LANGUAGE:CXX>:-DAPP_REPO=L\"prueba/prueba\">")
endif()

# Device reading, taken from BatteryHub (GPLv3). See README.md.
file(GLOB DEVICE_SOURCES CONFIGURE_DEPENDS src/devices/*.cpp src/devices/drivers/*.cpp)
add_library(devices STATIC ${DEVICE_SOURCES})
target_include_directories(devices PUBLIC src/devices)

file(GLOB APP_SOURCES CONFIGURE_DEPENDS src/*.cpp)
# windres does not report what a .rc includes: without this, a change there would not be compiled.
set_source_files_properties(res/app.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_SOURCE_DIR}/res/name.rc)
add_executable(DeviceControl WIN32 ${APP_SOURCES} res/app.rc)
set_source_files_properties(src/canvas.cpp src/glyphs.cpp src/acrylic.cpp src/flyout.cpp PROPERTIES COMPILE_OPTIONS "-O2;-ffast-math")

# MinGW links its own manifest besides ours: it is replaced with an empty object.
file(WRITE ${CMAKE_BINARY_DIR}/nomanifest/empty.cpp "")
execute_process(COMMAND ${CMAKE_CXX_COMPILER} -c empty.cpp -o default-manifest.o WORKING_DIRECTORY ${CMAKE_BINARY_DIR}/nomanifest)
target_link_options(DeviceControl PRIVATE -B${CMAKE_BINARY_DIR}/nomanifest)

foreach(target devices DeviceControl)
  target_compile_definitions(${target} PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Os -Wall -Wno-missing-field-initializers -ffunction-sections -fdata-sections>)
endforeach()
target_link_options(DeviceControl PRIVATE -municode -static -s -Wl,--gc-sections)
set_target_properties(DeviceControl PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${OUT_DIR})
target_link_libraries(DeviceControl PRIVATE devices hid setupapi cfgmgr32 ole32 oleaut32 gdi32 runtimeobject ws2_32 bluetoothapis dwmapi uxtheme winspool winhttp bcrypt uuid windowscodecs dwrite)

# Installer: an executable with the app inside.
add_executable(Setup WIN32 src/setup/setup.cpp src/install.cpp ${CMAKE_BINARY_DIR}/setup.rc)
set_target_properties(Setup PROPERTIES OUTPUT_NAME DeviceControl-Setup RUNTIME_OUTPUT_DIRECTORY ${OUT_DIR})
# Absolute path: with a bare name, windres would first pick any DeviceControl.exe in the build folder.
configure_file(src/setup/setup.rc.in ${CMAKE_BINARY_DIR}/setup.rc @ONLY)
set_source_files_properties(${CMAKE_BINARY_DIR}/setup.rc PROPERTIES OBJECT_DEPENDS "${OUT_DIR}/DeviceControl.exe;${CMAKE_SOURCE_DIR}/res/name.rc")
add_dependencies(Setup DeviceControl)
target_include_directories(Setup PRIVATE src src/devices .)
target_compile_definitions(Setup PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
target_compile_options(Setup PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Os -Wall>)
target_link_options(Setup PRIVATE -municode -static -s -B${CMAKE_BINARY_DIR}/nomanifest)
target_link_libraries(Setup PRIVATE ole32 uuid comctl32 runtimeobject)

# The logic that needs neither Windows nor a device: cmake -DBUILD_TESTS=ON, and then ctest.
option(BUILD_TESTS "" OFF)
if(BUILD_TESTS)
  enable_testing()
  add_executable(units tests/units.cpp)
  target_include_directories(units PRIVATE src)
  target_compile_definitions(units PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  target_compile_options(units PRIVATE -Wall -D_GLIBCXX_ASSERTIONS)
  target_link_options(units PRIVATE -static)
  target_link_libraries(units PRIVATE devices)
  add_test(NAME units COMMAND units)
endif()
