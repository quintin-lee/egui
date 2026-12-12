cmake_minimum_required(VERSION 3.16)
project(egui C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(EGUI_BUILD_TESTS "build the correctness suite" ON)
option(EGUI_BUILD_SIM "build the SDL2 simulator" ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(EGUI_WARN -Wall -Wextra -Wshadow -Wpointer-arith -Wcast-align -Wconversion
               -Wstrict-prototypes -Wmissing-prototypes -Werror)

# css2c.py is stdlib-only; font2c.py needs Pillow. Pick the first interpreter
# that satisfies both, else the font step falls back to the bundled bitmap
# font and the build never breaks.
set(EGUI_PY_CANDIDATES $ENV{PYTHON3} ${Python3_EXECUTABLE} python3 python)
foreach(cand IN LISTS EGUI_PY_CANDIDATES)
  if(cand AND NOT EGUI_PYTHON)
    execute_process(COMMAND ${cand} -c "import PIL"
                    RESULT_VARIABLE rc OUTPUT_QUIET ERROR_QUIET)
    if(rc EQUAL 0)
      set(EGUI_PYTHON ${cand})
    endif()
  endif()
endforeach()
if(NOT EGUI_PYTHON)
  set(EGUI_PYTHON ${Python3_EXECUTABLE})
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${GEN_DIR})

# ---- AOT assets -----------------------------------------------------------
set(UI_CSS ${CMAKE_CURRENT_SOURCE_DIR}/examples/ui.css)
set(STYLE_OUT ${GEN_DIR}/ui_style.h)
set(DARK_CSS ${CMAKE_CURRENT_SOURCE_DIR}/examples/ui_dark.css)
set(DARK_OUT ${GEN_DIR}/ui_style_dark.h)
set(FONT_TTF /usr/share/fonts/liberation/LiberationSans-Regular.ttf)
set(FONT_OUT ${GEN_DIR}/font_ui.h)

add_custom_command(
  OUTPUT ${STYLE_OUT}
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/css2c.py
          ${UI_CSS} --prefix g_ui > ${STYLE_OUT}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/css2c.py ${UI_CSS}
  COMMENT "css2c: compiling ${UI_CSS}"
  VERBATIM)

add_custom_command(
  OUTPUT ${DARK_OUT}
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/css2c.py
          ${DARK_CSS} --prefix g_dark > ${DARK_OUT}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/css2c.py ${DARK_CSS}
  COMMENT "css2c: compiling ${DARK_CSS} (dark theme)"
  VERBATIM)

if(EXISTS ${FONT_TTF})
  add_custom_command(
    OUTPUT ${FONT_OUT}
    COMMAND ${EGUI_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/tools/font2c.py
            --ttf ${FONT_TTF} --size 14 --name g_font_ui --out ${FONT_OUT}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/font2c.py
    COMMENT "font2c: baking LiberationSans 14px")
else()
  # No system font: ship a tiny built-in fallback so the build never breaks.
  add_custom_command(
    OUTPUT ${FONT_OUT}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/font2c.py
            --fallback-mono --name g_font_ui --out ${FONT_OUT}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/font2c.py
    COMMENT "font2c: using built-in fallback font")
endif()

add_custom_target(egui_gen ALL DEPENDS ${STYLE_OUT} ${DARK_OUT} ${FONT_OUT})

# ---- core library ---------------------------------------------------------
add_library(egui_core STATIC
  src/egui_core.c
  src/egui_style.c
  src/egui_layout.c
  src/egui_draw.c
  src/egui_font.c)
target_include_directories(egui_core PUBLIC include ${GEN_DIR})
target_compile_options(egui_core PRIVATE ${EGUI_WARN})
add_dependencies(egui_core egui_gen)

# ---- tests ----------------------------------------------------------------
if(EGUI_BUILD_TESTS)
  enable_testing()
  add_executable(egui_tests tests/test_egui.c)
  target_link_libraries(egui_tests PRIVATE egui_core)
  target_compile_options(egui_tests PRIVATE ${EGUI_WARN})
  add_test(NAME egui_tests COMMAND egui_tests)
endif()

# ---- SDL2 simulator -------------------------------------------------------
if(EGUI_BUILD_SIM)
  find_package(SDL2 REQUIRED CONFIG)
  add_executable(egui_sim port/port_sdl2.c examples/main.c)
  target_include_directories(egui_sim PRIVATE ${SDL2_INCLUDE_DIRS} ${GEN_DIR})
  target_link_libraries(egui_sim PRIVATE egui_core ${SDL2_LIBRARIES})
  target_compile_options(egui_sim PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()