cmake_minimum_required(VERSION 3.16)
project(egui C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(EGUI_BUILD_TESTS "build the correctness suite" ON)
option(EGUI_BUILD_SIM "build the SDL2 simulator" ON)
option(EGUI_BUILD_DESKTOP "build PC desktop library, demo and tests" ON)
option(EGUI_USE_FREETYPE "use FreeType2 + Fontconfig for PC UTF-8 fonts" ON)
option(EGUI_ENABLE_SANITIZERS "enable ASan and UBSan" OFF)
option(EGUI_CHECK_MCU_PORTS "compile STM32/ESP32 port stubs" ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(EGUI_WARN -Wall -Wextra -Wshadow -Wpointer-arith -Wcast-align -Wconversion
               -Wstrict-prototypes -Wmissing-prototypes -Werror)

set(EGUI_SAN_FLAGS "")
if(EGUI_ENABLE_SANITIZERS AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  set(EGUI_SAN_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer)
endif()

# css2c.py is stdlib-only; font2c.py needs Pillow for TTF baking, falling back
# to a pure-stdlib 5x7 bitmap font when Pillow is absent.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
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
          ${DARK_CSS} --classes-from ${UI_CSS} --no-class-macros --prefix g_dark > ${DARK_OUT}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/css2c.py ${DARK_CSS} ${UI_CSS}
  COMMENT "css2c: compiling ${DARK_CSS} (dark theme)"
  VERBATIM)

if(EXISTS ${FONT_TTF})
  add_custom_command(
    OUTPUT ${FONT_OUT}
    COMMAND ${EGUI_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/tools/font2c.py
            --ttf ${FONT_TTF} --size 14 --name g_font_ui --out ${FONT_OUT}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/font2c.py ${FONT_TTF}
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
  src/egui_font.c
  src/egui_splitter.c
  src/egui_accordion.c
  src/egui_tree.c
  src/egui_textarea.c
  src/egui_keyboard.c
  src/egui_roller.c
  src/egui_pageview.c
  src/egui_arc_led.c
  src/egui_chart.c
  src/egui_gauge.c
  src/egui_combobox.c
  src/egui_pickers.c
  src/egui_overlays.c
  src/egui_nav_widgets.c
  src/egui_gridview.c
  src/egui_richtext.c
  src/egui_docview.c
  src/egui_palette.c
  src/egui_async.c)
target_include_directories(egui_core PUBLIC include ${GEN_DIR})
target_compile_options(egui_core PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
target_link_options(egui_core PUBLIC ${EGUI_SAN_FLAGS})
add_dependencies(egui_core egui_gen)

if(EGUI_BUILD_DESKTOP)
  set(EGUI_DESKTOP_SRCS
    src/egui_core.c
    src/egui_style.c
    src/egui_layout.c
    src/egui_draw.c
    src/egui_font.c
    src/egui_splitter.c
    src/egui_accordion.c
    src/egui_tree.c
    src/egui_textarea.c
    src/egui_keyboard.c
    src/egui_roller.c
    src/egui_pageview.c
    src/egui_arc_led.c
    src/egui_chart.c
    src/egui_gauge.c
    src/egui_combobox.c
    src/egui_pickers.c
    src/egui_overlays.c
    src/egui_nav_widgets.c
    src/egui_gridview.c
    src/egui_richtext.c
    src/egui_docview.c
    src/egui_palette.c
    src/egui_async.c)
  set(EGUI_DESKTOP_LIBS "")
  set(EGUI_DESKTOP_INCS include)
  set(EGUI_DESKTOP_DEFS EGUI_DESKTOP=1)

  if(EGUI_USE_FREETYPE)
    find_package(Freetype QUIET)
    if(NOT (Freetype_FOUND OR FREETYPE_FOUND))
      find_package(PkgConfig QUIET)
      if(PkgConfig_FOUND)
        pkg_check_modules(PC_FREETYPE QUIET freetype2)
        if(PC_FREETYPE_FOUND)
          set(Freetype_FOUND TRUE)
          set(FREETYPE_INCLUDE_DIRS ${PC_FREETYPE_INCLUDE_DIRS})
          set(FREETYPE_LIBRARIES ${PC_FREETYPE_LIBRARIES})
          list(APPEND EGUI_DESKTOP_LIBS ${PC_FREETYPE_LINK_LIBRARIES})
        endif()
      endif()
    endif()
    if(Freetype_FOUND OR FREETYPE_FOUND)
      list(APPEND EGUI_DESKTOP_SRCS src/egui_font_ft.c)
      list(APPEND EGUI_DESKTOP_DEFS EGUI_USE_FREETYPE=1)
      if(TARGET Freetype::Freetype)
        list(APPEND EGUI_DESKTOP_LIBS Freetype::Freetype)
      else()
        list(APPEND EGUI_DESKTOP_INCS ${FREETYPE_INCLUDE_DIRS})
        list(APPEND EGUI_DESKTOP_LIBS ${FREETYPE_LIBRARIES})
      endif()
      find_package(PkgConfig QUIET)
      if(PkgConfig_FOUND)
        pkg_check_modules(FONTCONFIG QUIET fontconfig)
        if(FONTCONFIG_FOUND)
          list(APPEND EGUI_DESKTOP_DEFS EGUI_HAVE_FONTCONFIG=1)
          list(APPEND EGUI_DESKTOP_INCS ${FONTCONFIG_INCLUDE_DIRS})
          list(APPEND EGUI_DESKTOP_LIBS ${FONTCONFIG_LIBRARIES})
        endif()
      endif()
    endif()
  endif()

  add_library(egui_desktop STATIC ${EGUI_DESKTOP_SRCS})
  target_include_directories(egui_desktop PUBLIC ${EGUI_DESKTOP_INCS})
  target_compile_definitions(egui_desktop PUBLIC ${EGUI_DESKTOP_DEFS})
  target_link_libraries(egui_desktop PUBLIC ${EGUI_DESKTOP_LIBS})
  target_compile_options(egui_desktop PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  target_link_options(egui_desktop PUBLIC ${EGUI_SAN_FLAGS})

  set(PC_LIGHT_CSS ${CMAKE_CURRENT_SOURCE_DIR}/examples/pc_light.css)
  set(PC_LIGHT_OUT ${GEN_DIR}/pc_style_light.h)
  set(PC_DARK_CSS ${CMAKE_CURRENT_SOURCE_DIR}/examples/pc_dark.css)
  set(PC_DARK_OUT ${GEN_DIR}/pc_style_dark.h)
  set(PC_LOGO_OUT ${GEN_DIR}/pc_logo.h)

  add_custom_command(
    OUTPUT ${PC_LIGHT_OUT}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/css2c.py
            ${PC_LIGHT_CSS} --color-format argb8888 --class-bits 32 --prefix g_pc_light > ${PC_LIGHT_OUT}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/css2c.py ${PC_LIGHT_CSS}
    COMMENT "css2c: compiling ${PC_LIGHT_CSS} (PC light theme)"
    VERBATIM)

  add_custom_command(
    OUTPUT ${PC_DARK_OUT}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/css2c.py
            ${PC_DARK_CSS} --classes-from ${PC_LIGHT_CSS} --no-class-macros
            --color-format argb8888 --class-bits 32 --prefix g_pc_dark > ${PC_DARK_OUT}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/css2c.py ${PC_DARK_CSS} ${PC_LIGHT_CSS}
    COMMENT "css2c: compiling ${PC_DARK_CSS} (PC dark theme)"
    VERBATIM)

  add_custom_command(
    OUTPUT ${PC_LOGO_OUT}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/img2c.py
            --builtin-icon logo --format argb8888 --size 28x28
            --name g_pc_logo --out ${PC_LOGO_OUT}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/img2c.py
    COMMENT "img2c: generating PC workbench logo"
    VERBATIM)

  add_custom_target(egui_pc_gen ALL DEPENDS ${PC_LIGHT_OUT} ${PC_DARK_OUT} ${PC_LOGO_OUT})
endif()

if(EGUI_CHECK_MCU_PORTS)
  add_library(egui_port_stm32_stub OBJECT port/port_stm32.c)
  target_include_directories(egui_port_stm32_stub PRIVATE include)
  target_compile_definitions(egui_port_stm32_stub PRIVATE EGUI_PORT_STM32_STUB)
  target_compile_options(egui_port_stm32_stub PRIVATE ${EGUI_WARN})

  add_library(egui_port_esp32_stub OBJECT port/port_esp32.c)
  target_include_directories(egui_port_esp32_stub PRIVATE include)
  target_compile_definitions(egui_port_esp32_stub PRIVATE EGUI_PORT_ESP32_STUB)
  target_compile_options(egui_port_esp32_stub PRIVATE ${EGUI_WARN})
endif()

# ---- tests ----------------------------------------------------------------
if(EGUI_BUILD_TESTS)
  enable_testing()
  add_executable(egui_tests tests/test_egui.c)
  target_link_libraries(egui_tests PRIVATE egui_core)
  target_compile_options(egui_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  add_test(NAME egui_tests COMMAND egui_tests)
  add_test(NAME egui_tools_tests
           COMMAND ${Python3_EXECUTABLE} -m unittest discover
                   -s ${CMAKE_CURRENT_SOURCE_DIR}/tests -p "test_*.py" -v)
endif()

# Ensure SDL2::SDL2 imported target exists (CMake package or pkg-config fallback)
if(NOT TARGET SDL2::SDL2)
  find_package(SDL2 QUIET)
endif()
if(NOT TARGET SDL2::SDL2 AND SDL2_FOUND)
  # FindSDL2.cmake may set variables without creating the imported target
  add_library(SDL2::SDL2 UNKNOWN IMPORTED)
  set_target_properties(SDL2::SDL2 PROPERTIES
    IMPORTED_LOCATION "${SDL2_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${SDL2_INCLUDE_DIR}")
endif()
if(NOT TARGET SDL2::SDL2)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(PC_SDL2 QUIET sdl2)
    if(PC_SDL2_FOUND)
      add_library(SDL2::SDL2 UNKNOWN IMPORTED)
      set_target_properties(SDL2::SDL2 PROPERTIES
        IMPORTED_LOCATION "${PC_SDL2_LIBRARIES}"
        INTERFACE_INCLUDE_DIRECTORIES "${PC_SDL2_INCLUDE_DIRS}"
        INTERFACE_LINK_LIBRARIES "${PC_SDL2_LINK_LIBRARIES}")
    endif()
  endif()
endif()

# ---- SDL2 simulator -------------------------------------------------------
if(EGUI_BUILD_SIM)
  if(NOT TARGET SDL2::SDL2)
    message(FATAL_ERROR "SDL2 not found: required for simulator")
  endif()
  add_executable(egui_sim port/port_sdl2.c examples/main.c)
  target_include_directories(egui_sim PRIVATE ${GEN_DIR} port)
  target_link_libraries(egui_sim PRIVATE egui_core SDL2::SDL2)
  target_compile_options(egui_sim PRIVATE -Wall -Wextra -Wno-unused-parameter ${EGUI_SAN_FLAGS})
  if(EGUI_BUILD_TESTS)
    add_test(NAME egui_sim_headless
             COMMAND ${Python3_EXECUTABLE} -c
             "import subprocess, sys, pathlib; p = pathlib.Path(sys.argv[2]); subprocess.check_call([sys.argv[1], '--headless', '--key', 'tab', '--key', 'enter', '--key', 'd', '--dump', str(p)]); data = p.read_bytes(); hdr = b'P6\\n320 240\\n255\\n'; assert data.startswith(hdr) and len(data) == len(hdr) + 320 * 240 * 3; p.unlink()"
             $<TARGET_FILE:egui_sim>
             ${CMAKE_CURRENT_BINARY_DIR}/headless_smoke.ppm)
  endif()
endif()

# ---- PC desktop tests & native demo ---------------------------------------
if(EGUI_BUILD_DESKTOP)
  if(EGUI_BUILD_TESTS)
    find_package(Threads REQUIRED)
    add_executable(egui_desktop_tests tests/test_desktop.c)
    target_include_directories(egui_desktop_tests PRIVATE ${GEN_DIR})
    target_link_libraries(egui_desktop_tests PRIVATE egui_desktop Threads::Threads)
    target_compile_options(egui_desktop_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
    add_dependencies(egui_desktop_tests egui_pc_gen egui_gen)
    add_test(NAME egui_desktop_tests COMMAND egui_desktop_tests)
  endif()

  if(TARGET SDL2::SDL2)
    add_executable(egui_pc_demo port/port_pc_sdl2.c examples/pc_main.c examples/pc_worker.c)
    target_include_directories(egui_pc_demo PRIVATE ${GEN_DIR} port)
    target_link_libraries(egui_pc_demo PRIVATE egui_desktop SDL2::SDL2)
    target_compile_options(egui_pc_demo PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
    add_dependencies(egui_pc_demo egui_pc_gen egui_gen)

    if(EGUI_BUILD_TESTS)
      add_test(NAME egui_pc_demo_headless
               COMMAND ${Python3_EXECUTABLE} -c
               "import subprocess, sys, pathlib; p = pathlib.Path(sys.argv[2]); subprocess.check_call([sys.argv[1], '--headless', '--size', '960x640', '--focus-search', '--type', 'UTF8', '--slider', '85', '--spin', '45', '--select', '1', '--list-row', '42', '--wheel', '72', '--tab', '1', '--tick', '180', '--menu', '--modal', '--toast', '--theme', 'dark', '--resize', '640x480', '--dump', str(p)]); data = p.read_bytes(); hdr = b'P6\\n640 480\\n255\\n'; assert data.startswith(hdr) and len(data) == len(hdr) + 640 * 480 * 3; p.unlink()"
               $<TARGET_FILE:egui_pc_demo>
               ${CMAKE_CURRENT_BINARY_DIR}/pc_headless_smoke.ppm)
      add_test(NAME egui_pc_ai_headless
               COMMAND ${Python3_EXECUTABLE} -c
               "import subprocess, sys, pathlib; p = pathlib.Path(sys.argv[2]); subprocess.check_call([sys.argv[1], '--headless', '--size', '960x640', '--tab', '7', '--drop', '/tmp/egui_docview.c', '--ai-prompt', 'Inspect streaming Markdown blocks', '--tick', '120', '--tick', '480', '--tick', '1200', '--wheel', '-60', '--theme', 'dark', '--dump', str(p)]); data = p.read_bytes(); hdr = b'P6\\n960 640\\n255\\n'; assert data.startswith(hdr) and len(data) == len(hdr) + 960 * 640 * 3; p.unlink()"
               $<TARGET_FILE:egui_pc_demo>
               ${CMAKE_CURRENT_BINARY_DIR}/pc_ai_headless_smoke.ppm)
    endif()
  endif()
endif()