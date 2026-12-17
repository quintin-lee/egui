# CMake cross-compilation toolchain for ARM Cortex-M targets (arm-none-eabi-gcc).
#
# Usage:
#   cmake -S . -B build-arm -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/arm-none-eabi.cmake \
#         -DCMAKE_BUILD_TYPE=MinSizeRel -DEGUI_BUILD_TESTS=OFF -DEGUI_BUILD_SIM=OFF \
#         -DEGUI_BUILD_DESKTOP=OFF -DEGUI_BUILD_EXAMPLES=OFF

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

# Static libraries only: avoid linking a bare-metal ELF without a board linker script.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

if(NOT DEFINED EGUI_ARM_CPU)
  set(EGUI_ARM_CPU "cortex-m4" CACHE STRING "Target Cortex-M CPU")
endif()

set(CMAKE_C_COMPILER arm-none-eabi-gcc)
set(CMAKE_AR arm-none-eabi-ar)
set(CMAKE_RANLIB arm-none-eabi-ranlib)
set(CMAKE_SIZE arm-none-eabi-size)
set(CMAKE_OBJCOPY arm-none-eabi-objcopy)

set(EGUI_ARM_ARCH_FLAGS "-mcpu=${EGUI_ARM_CPU} -mthumb -ffunction-sections -fdata-sections")
set(CMAKE_C_FLAGS_INIT "${EGUI_ARM_ARCH_FLAGS}")
set(CMAKE_C_FLAGS_MINSIZEREL_INIT "-Os -DNDEBUG")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
