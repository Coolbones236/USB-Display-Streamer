cmake_minimum_required(VERSION 3.24)
project(usb-display CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(FFMPEG REQUIRED)  # vcpkg: ffmpeg[nvcodec]

add_executable(usb-display
  src/main.cpp
  src/config.cpp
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
  d3d11 dxgi ws2_32 user32 gdi32)
target_compile_definitions(usb-display PRIVATE
  WIN32_LEAN_AND_MEAN NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
