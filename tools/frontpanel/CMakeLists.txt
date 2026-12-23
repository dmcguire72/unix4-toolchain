cmake_minimum_required(VERSION 3.24)
project(pdp11_panel CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
include(FetchContent)

if(WIN32)
  set(SDLTTF_VENDORED ON)
  set(CPR_USE_SYSTEM_CURL OFF CACHE BOOL "" FORCE)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
  set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
else()
  set(SDLTTF_VENDORED OFF)
  set(CPR_USE_SYSTEM_CURL ON CACHE BOOL "" FORCE)
endif()

set(SDLTTF_HARFBUZZ OFF)
set(SDLTTF_PLUTOSVG OFF)
set(CPR_ENABLE_SSL OFF CACHE BOOL "" FORCE)
set(CPR_CURL_USE_LIBPSL OFF CACHE BOOL "" FORCE)
set(CPR_BUILD_TESTS OFF CACHE BOOL "")
set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE OFF)
set(HTTPLIB_USE_ZLIB_IF_AVAILABLE OFF)
set(HTTPLIB_USE_BROTLI_IF_AVAILABLE OFF)

FetchContent_Declare(SDL3 GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
  GIT_TAG release-3.4.0 GIT_SHALLOW TRUE FIND_PACKAGE_ARGS 3.4 CONFIG)
FetchContent_Declare(SDL3_ttf GIT_REPOSITORY https://github.com/libsdl-org/SDL_ttf.git
  GIT_TAG release-3.2.2 GIT_SHALLOW TRUE FIND_PACKAGE_ARGS CONFIG)
FetchContent_Declare(cpr GIT_REPOSITORY https://github.com/libcpr/cpr.git
  GIT_TAG 1.11.2 GIT_SHALLOW TRUE FIND_PACKAGE_ARGS CONFIG)
FetchContent_Declare(httplib GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
  GIT_TAG v0.18.3 GIT_SHALLOW TRUE FIND_PACKAGE_ARGS CONFIG)
FetchContent_MakeAvailable(SDL3 SDL3_ttf cpr httplib)

add_library(panelcore STATIC src/panel.cpp src/process.cpp)

add_executable(pdp11-panel src/main.cpp src/canvas.cpp src/remote.cpp)
target_link_libraries(pdp11-panel PRIVATE panelcore SDL3::SDL3 SDL3_ttf::SDL3_ttf cpr::cpr)

add_executable(pdp11-paneld src/daemon.cpp)
target_link_libraries(pdp11-paneld PRIVATE panelcore httplib::httplib)

foreach(t panelcore pdp11-panel pdp11-paneld)
  if(MSVC)
    target_compile_options(${t} PRIVATE /utf-8)
  endif()
  if(WIN32)
    target_compile_definitions(${t} PRIVATE NOMINMAX= WIN32_LEAN_AND_MEAN)
  endif()
endforeach()

if(EXISTS "${CMAKE_SOURCE_DIR}/assets")
  add_custom_command(TARGET pdp11-panel POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      "${CMAKE_SOURCE_DIR}/assets"
      "$<TARGET_FILE_DIR:pdp11-panel>/assets"

    COMMAND ${CMAKE_COMMAND} -E remove_directory
      "$<TARGET_FILE_DIR:pdp11-panel>/assets/src"

    VERBATIM
  )
endif()
