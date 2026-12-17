# CMake toolchain helpers for Emscripten / WebAssembly builds.
#
# Recommended usage (via emcmake):
#   emcmake cmake -S . -B build-wasm -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/emscripten.cmake
#   cmake --build build-wasm -j

set(CMAKE_SYSTEM_NAME Emscripten)

if(DEFINED ENV{EMSDK} AND EXISTS "$ENV{EMSDK}/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake")
  include("$ENV{EMSDK}/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake")
endif()

set(EGUI_BUILD_SIM OFF CACHE BOOL "" FORCE)
set(EGUI_USE_FREETYPE OFF CACHE BOOL "" FORCE)
set(EGUI_CHECK_MCU_PORTS OFF CACHE BOOL "" FORCE)
set(EGUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(EGUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(EGUI_BUILD_WIDGET_DEMOS OFF CACHE BOOL "" FORCE)
