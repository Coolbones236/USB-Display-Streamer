cmake_minimum_required(VERSION 3.24)
project(usb-display VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(FFMPEG REQUIRED)  # vcpkg: ffmpeg[nvcodec]

add_executable(usb-display
  src/main.cpp
  src/audio.cpp
  src/auth.cpp
  src/config.cpp
  src/stream_control.cpp
  src/gui_win32.cpp
  src/adb.cpp
  src/display_manager.cpp
  src/capture.cpp
  src/encoder.cpp
  src/server.cpp
  src/input.cpp)

target_include_directories(usb-display PRIVATE src ${FFMPEG_INCLUDE_DIRS})
target_link_directories(usb-display PRIVATE ${FFMPEG_LIBRARY_DIRS})
target_link_libraries(usb-display PRIVATE
  ${FFMPEG_LIBRARIES}
  d3d11 dxgi ws2_32 user32 gdi32 shell32 ole32 advapi32 bcrypt)
target_compile_definitions(usb-display PRIVATE
  WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00
  USB_DISPLAY_VERSION="${PROJECT_VERSION}")

include(CTest)
if(BUILD_TESTING)
  add_executable(config-validation-test tests/config_validation.cpp src/config.cpp src/stream_control.cpp)
  target_include_directories(config-validation-test PRIVATE src)
  set_target_properties(config-validation-test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
  add_test(NAME config-validation COMMAND config-validation-test)

  if(WIN32)
    add_executable(server-lifecycle-test tests/server_lifecycle.cpp src/server.cpp src/auth.cpp)
    target_include_directories(server-lifecycle-test PRIVATE src)
    set_target_properties(server-lifecycle-test PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
    target_link_libraries(server-lifecycle-test PRIVATE ws2_32 user32 gdi32 bcrypt)
    target_compile_definitions(server-lifecycle-test PRIVATE
      WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    add_test(NAME server-shutdown-connected-client COMMAND server-lifecycle-test)
  endif()
endif()
