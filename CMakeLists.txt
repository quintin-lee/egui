cmake_minimum_required(VERSION 3.16)
project(egui VERSION 1.0.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

include(GNUInstallDirs)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(EGUI_IS_TOP_LEVEL ON)
else()
  set(EGUI_IS_TOP_LEVEL OFF)
endif()

if(EGUI_IS_TOP_LEVEL AND "${CMAKE_EXPORT_COMPILE_COMMANDS}" STREQUAL "")
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()

option(EGUI_BUILD_TESTS "build the correctness suite" ${EGUI_IS_TOP_LEVEL})
option(EGUI_BUILD_SIM "build the SDL2 simulator" ${EGUI_IS_TOP_LEVEL})
option(EGUI_BUILD_DESKTOP "build PC desktop library" ON)
option(EGUI_BUILD_EXAMPLES "build desktop workbench and agent examples" ${EGUI_IS_TOP_LEVEL})
option(EGUI_USE_FREETYPE "use FreeType2 + Fontconfig for PC UTF-8 fonts" ON)
option(EGUI_ENABLE_SANITIZERS "enable ASan and UBSan" OFF)
option(EGUI_CHECK_MCU_PORTS "compile STM32/ESP32 port stubs" ${EGUI_IS_TOP_LEVEL})
option(EGUI_BUILD_WIDGET_DEMOS "build per-widget standalone demos" ${EGUI_IS_TOP_LEVEL})
option(EGUI_BUILD_SHARED "build eGUI libraries as shared libraries" OFF)
option(EGUI_BUILD_WASM_DEMO "build WebAssembly Canvas demo" OFF)
if(EGUI_IS_TOP_LEVEL AND NOT CMAKE_CROSSCOMPILING)
  set(EGUI_BENCHMARKS_DEFAULT ON)
else()
  set(EGUI_BENCHMARKS_DEFAULT OFF)
endif()
option(EGUI_BUILD_BENCHMARKS "build cross-platform benchmark binaries" ${EGUI_BENCHMARKS_DEFAULT})
option(EGUI_INSTALL "generate CMake install targets" ${EGUI_IS_TOP_LEVEL})

if(EGUI_BUILD_SHARED)
  set(EGUI_LIB_TYPE SHARED)
else()
  set(EGUI_LIB_TYPE STATIC)
endif()

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(MSVC)
  include(CheckCCompilerFlag)
  set(EGUI_WARN /W4 /utf-8 /D_CRT_SECURE_NO_WARNINGS /wd4100 /wd4244 /wd4267)
  set(EGUI_SIM_WARN /W3 /utf-8 /D_CRT_SECURE_NO_WARNINGS /wd4100 /wd4244 /wd4267)
  check_c_compiler_flag("/experimental:c11atomics" EGUI_MSVC_HAS_C11_ATOMICS)
  if(EGUI_MSVC_HAS_C11_ATOMICS)
    add_compile_options(/experimental:c11atomics)
  endif()
else()
  set(EGUI_WARN -Wall -Wextra -Wshadow -Wpointer-arith -Wcast-align -Wconversion
                 -Wstrict-prototypes -Wmissing-prototypes -Werror)
  set(EGUI_SIM_WARN -Wall -Wextra -Wno-unused-parameter)
endif()

set(EGUI_SAN_FLAGS "")
if(EGUI_ENABLE_SANITIZERS AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  set(EGUI_SAN_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer)
endif()

include(cmake/egui_sources.cmake)
include(cmake/egui_deps.cmake)
include(cmake/egui_assets.cmake)

set(GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)

# ---- AOT assets (only for tests, simulator, and examples) ----------------
if(EGUI_BUILD_TESTS OR EGUI_BUILD_SIM OR EGUI_BUILD_EXAMPLES OR EGUI_BUILD_BENCHMARKS OR EGUI_BUILD_WASM)
  egui_find_python()

  set(UI_CSS ${CMAKE_CURRENT_SOURCE_DIR}/examples/mcu_demo/ui.css)
  set(STYLE_OUT ${GEN_DIR}/ui_style.h)
  set(DARK_CSS ${CMAKE_CURRENT_SOURCE_DIR}/examples/mcu_demo/ui_dark.css)
  set(DARK_OUT ${GEN_DIR}/ui_style_dark.h)
  set(EGUI_FONT_TTF "" CACHE FILEPATH "Optional TTF font path baked by font2c.py")
  if(NOT EGUI_FONT_TTF)
    foreach(_egui_ttf_cand
            /usr/share/fonts/liberation/LiberationSans-Regular.ttf
            /usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf
            /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf
            /System/Library/Fonts/Supplemental/Arial.ttf)
      if(EXISTS "${_egui_ttf_cand}")
        set(EGUI_FONT_TTF "${_egui_ttf_cand}")
        break()
      endif()
    endforeach()
  endif()
  if(NOT EGUI_FONT_TTF)
    set(EGUI_FONT_TTF /usr/share/fonts/liberation/LiberationSans-Regular.ttf)
  endif()
  set(FONT_TTF "${EGUI_FONT_TTF}")
  set(FONT_OUT ${GEN_DIR}/font_ui.h)

  egui_add_css(
    OUTPUT ${STYLE_OUT}
    INPUT ${UI_CSS}
    PREFIX g_ui)

  egui_add_css(
    OUTPUT ${DARK_OUT}
    INPUT ${DARK_CSS}
    CLASSES_FROM ${UI_CSS}
    NO_CLASS_MACROS
    PREFIX g_dark
    COMMENT "css2c: compiling ${DARK_CSS} (dark theme)")

  egui_add_font(
    OUTPUT ${FONT_OUT}
    NAME g_font_ui
    TTF ${FONT_TTF}
    SIZE 14)

  add_custom_target(egui_gen DEPENDS ${STYLE_OUT} ${DARK_OUT} ${FONT_OUT})

  set(TEST_UI_OUT ${GEN_DIR}/test_layout_ui.h)
  egui_add_ui(
    OUTPUT ${TEST_UI_OUT}
    INPUT ${CMAKE_CURRENT_SOURCE_DIR}/tests/mcu/test_layout.ui
    CSS ${UI_CSS}
    PREFIX g_test_ui)
  add_custom_target(egui_test_ui_gen DEPENDS ${TEST_UI_OUT})
endif()

# ---- core library (MCU profile) -------------------------------------------
add_library(egui_core ${EGUI_LIB_TYPE} ${EGUI_COMMON_SRCS})
add_library(egui::core ALIAS egui_core)
set_target_properties(egui_core PROPERTIES EXPORT_NAME core)
target_include_directories(egui_core
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_options(egui_core PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
target_link_options(egui_core PUBLIC ${EGUI_SAN_FLAGS})
if(EGUI_BUILD_SHARED)
  set_target_properties(egui_core PROPERTIES
    C_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR})
  target_compile_definitions(egui_core PUBLIC EGUI_SHARED PRIVATE EGUI_BUILDING_DLL)
endif()

# ---- desktop library (PC profile) -----------------------------------------
set(EGUI_FOUND_FREETYPE FALSE)
set(EGUI_FOUND_FONTCONFIG FALSE)
if(EGUI_BUILD_DESKTOP)
  add_library(egui_desktop ${EGUI_LIB_TYPE} ${EGUI_COMMON_SRCS})
  add_library(egui::desktop ALIAS egui_desktop)
  set_target_properties(egui_desktop PROPERTIES EXPORT_NAME desktop)
  target_include_directories(egui_desktop
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
      $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_definitions(egui_desktop PUBLIC EGUI_DESKTOP=1)
  if(EGUI_USE_FREETYPE)
    egui_configure_freetype(egui_desktop)
  endif()
  target_compile_options(egui_desktop PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  target_link_options(egui_desktop PUBLIC ${EGUI_SAN_FLAGS})
  if(EGUI_BUILD_SHARED)
    set_target_properties(egui_desktop PROPERTIES
      C_VISIBILITY_PRESET hidden
      VISIBILITY_INLINES_HIDDEN ON
      VERSION ${PROJECT_VERSION}
      SOVERSION ${PROJECT_VERSION_MAJOR})
    target_compile_definitions(egui_desktop PUBLIC EGUI_SHARED PRIVATE EGUI_BUILDING_DLL)
  endif()

  if(EGUI_BUILD_TESTS OR EGUI_BUILD_EXAMPLES OR EGUI_BUILD_BENCHMARKS)
    set(PC_LIGHT_CSS ${CMAKE_CURRENT_SOURCE_DIR}/examples/pc_workbench/pc_light.css)
    set(PC_LIGHT_OUT ${GEN_DIR}/pc_style_light.h)
    set(PC_DARK_CSS ${CMAKE_CURRENT_SOURCE_DIR}/examples/pc_workbench/pc_dark.css)
    set(PC_DARK_OUT ${GEN_DIR}/pc_style_dark.h)
    set(PC_LOGO_OUT ${GEN_DIR}/pc_logo.h)

    egui_add_css(
      OUTPUT ${PC_LIGHT_OUT}
      INPUT ${PC_LIGHT_CSS}
      DESKTOP
      PREFIX g_pc_light
      COMMENT "css2c: compiling ${PC_LIGHT_CSS} (PC light theme)")

    egui_add_css(
      OUTPUT ${PC_DARK_OUT}
      INPUT ${PC_DARK_CSS}
      CLASSES_FROM ${PC_LIGHT_CSS}
      NO_CLASS_MACROS
      DESKTOP
      PREFIX g_pc_dark
      COMMENT "css2c: compiling ${PC_DARK_CSS} (PC dark theme)")

    egui_add_image(
      OUTPUT ${PC_LOGO_OUT}
      NAME g_pc_logo
      BUILTIN_ICON logo
      FORMAT argb8888
      SIZE 28x28
      COMMENT "img2c: generating PC workbench logo")

    add_custom_target(egui_pc_gen DEPENDS ${PC_LIGHT_OUT} ${PC_DARK_OUT} ${PC_LOGO_OUT})

    set(AGENT_LIGHT_CSS ${CMAKE_CURRENT_SOURCE_DIR}/examples/agent/agent_light.css)
    set(AGENT_LIGHT_OUT ${GEN_DIR}/agent_style_light.h)
    set(AGENT_DARK_CSS ${CMAKE_CURRENT_SOURCE_DIR}/examples/agent/agent_dark.css)
    set(AGENT_DARK_OUT ${GEN_DIR}/agent_style_dark.h)

    egui_add_css(
      OUTPUT ${AGENT_LIGHT_OUT}
      INPUT ${AGENT_LIGHT_CSS}
      DESKTOP
      PREFIX g_agent_light
      COMMENT "css2c: compiling ${AGENT_LIGHT_CSS} (Agent light theme)")

    egui_add_css(
      OUTPUT ${AGENT_DARK_OUT}
      INPUT ${AGENT_DARK_CSS}
      CLASSES_FROM ${AGENT_LIGHT_CSS}
      NO_CLASS_MACROS
      DESKTOP
      PREFIX g_agent_dark
      COMMENT "css2c: compiling ${AGENT_DARK_CSS} (Agent dark theme)")

    add_custom_target(egui_agent_gen DEPENDS ${AGENT_LIGHT_OUT} ${AGENT_DARK_OUT})
  endif()
endif()

# ---- MCU port stubs -------------------------------------------------------
if(EGUI_CHECK_MCU_PORTS)
  add_library(egui_port_stm32_stub OBJECT port/mcu/port_stm32.c)
  target_include_directories(egui_port_stm32_stub PRIVATE include)
  target_compile_definitions(egui_port_stm32_stub PRIVATE EGUI_PORT_STM32_STUB)
  target_compile_options(egui_port_stm32_stub PRIVATE ${EGUI_WARN})

  add_library(egui_port_esp32_stub OBJECT port/mcu/port_esp32.c)
  target_include_directories(egui_port_esp32_stub PRIVATE include)
  target_compile_definitions(egui_port_esp32_stub PRIVATE EGUI_PORT_ESP32_STUB)
  target_compile_options(egui_port_esp32_stub PRIVATE ${EGUI_WARN})
endif()

# ---- tests ----------------------------------------------------------------
if(EGUI_BUILD_TESTS)
  enable_testing()
  add_executable(egui_tests
    tests/mcu/test_egui.c
    tests/mcu/test_mcu_core.c
    tests/mcu/test_mcu_widgets.c
    tests/mcu/test_mcu_hmi.c
    tests/mcu/test_mcu_ai.c
    tests/mcu/test_mcu_coverage.c)
  target_include_directories(egui_tests PRIVATE ${GEN_DIR})
  target_link_libraries(egui_tests PRIVATE egui_core)
  target_compile_options(egui_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  add_dependencies(egui_tests egui_gen egui_test_ui_gen)
  add_test(NAME egui_tests COMMAND egui_tests)

  set(EGUI_MIN_DEFS
    EGUI_USE_DOCVIEW=0
    EGUI_USE_RICHTEXT=0
    EGUI_USE_TEXTAREA=0
    EGUI_USE_CHART=0
    EGUI_USE_GAUGE=0
    EGUI_USE_KEYBOARD=0
    EGUI_USE_PICKERS=0
    EGUI_USE_GRIDVIEW=0
    EGUI_USE_TREE=0
    EGUI_USE_OVERLAYS=0
    EGUI_USE_NAV=0
    EGUI_USE_COMBOBOX=0
    EGUI_USE_LIST=0
    EGUI_USE_MENU=0
    EGUI_USE_TABS=0
    EGUI_USE_ARC_LED=0
    EGUI_USE_POPOVER_DRAWER=0
    EGUI_USE_ACCORDION=0
    EGUI_USE_PAGEVIEW=0
    EGUI_USE_ROLLER=0
    EGUI_USE_SPLITTER=0
    EGUI_USE_CUSTOM_WIDGETS=0
    EGUI_USE_TRANSITIONS=0)
  add_library(egui_core_min STATIC ${EGUI_COMMON_SRCS})
  target_include_directories(egui_core_min
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_definitions(egui_core_min PUBLIC ${EGUI_MIN_DEFS})
  target_compile_options(egui_core_min PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  target_link_options(egui_core_min PUBLIC ${EGUI_SAN_FLAGS})

  add_executable(egui_mcu_minimal tests/mcu/test_mcu_minimal.c)
  target_include_directories(egui_mcu_minimal PRIVATE ${GEN_DIR})
  target_link_libraries(egui_mcu_minimal PRIVATE egui_core_min)
  target_compile_options(egui_mcu_minimal PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  add_dependencies(egui_mcu_minimal egui_gen)
  add_test(NAME egui_mcu_minimal COMMAND egui_mcu_minimal)

  add_library(egui_core_usercfg STATIC ${EGUI_COMMON_SRCS})
  target_include_directories(egui_core_usercfg
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/tests/mcu>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_definitions(egui_core_usercfg PUBLIC EGUI_USER_CONFIG="test_user_config.h")
  target_compile_options(egui_core_usercfg PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  target_link_options(egui_core_usercfg PUBLIC ${EGUI_SAN_FLAGS})

  add_executable(egui_user_config_tests tests/mcu/test_mcu_user_config.c)
  target_include_directories(egui_user_config_tests PRIVATE ${GEN_DIR})
  target_link_libraries(egui_user_config_tests PRIVATE egui_core_usercfg)
  target_compile_options(egui_user_config_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  add_dependencies(egui_user_config_tests egui_gen)
  add_test(NAME egui_user_config_tests COMMAND egui_user_config_tests)

  add_test(NAME egui_tools_tests
           COMMAND ${Python3_EXECUTABLE} -m unittest discover
                   -s ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools -p "test_*.py" -v)

  add_executable(egui_port_stm32_tests
    tests/mcu/test_port_stm32.c
    port/mcu/port_stm32.c)
  target_include_directories(egui_port_stm32_tests PRIVATE include tests/mcu/mock_hal)
  target_compile_options(egui_port_stm32_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  target_link_options(egui_port_stm32_tests PRIVATE ${EGUI_SAN_FLAGS})
  add_test(NAME egui_port_stm32_tests COMMAND egui_port_stm32_tests)

  add_executable(egui_port_esp32_tests
    tests/mcu/test_port_esp32.c
    port/mcu/port_esp32.c)
  target_include_directories(egui_port_esp32_tests PRIVATE include tests/mcu/mock_hal)
  target_compile_options(egui_port_esp32_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  target_link_options(egui_port_esp32_tests PRIVATE ${EGUI_SAN_FLAGS})
  add_test(NAME egui_port_esp32_tests COMMAND egui_port_esp32_tests)
endif()

if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
  include(CheckIncludeFile)
  check_include_file("linux/fb.h" EGUI_HAVE_LINUX_FB_H)
  if(EGUI_HAVE_LINUX_FB_H)
    add_library(egui_port_fbdev ${EGUI_LIB_TYPE} port/linux/port_fbdev.c)
    add_library(egui::port_fbdev ALIAS egui_port_fbdev)
    set_target_properties(egui_port_fbdev PROPERTIES EXPORT_NAME port_fbdev)
    target_include_directories(egui_port_fbdev
      PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/port/linux>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/egui/port/linux>)
    target_link_libraries(egui_port_fbdev PUBLIC egui_core)
    target_compile_options(egui_port_fbdev PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
    target_link_options(egui_port_fbdev PUBLIC ${EGUI_SAN_FLAGS})
    if(EGUI_BUILD_SHARED)
      set_target_properties(egui_port_fbdev PROPERTIES
        C_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR})
      target_compile_definitions(egui_port_fbdev PRIVATE EGUI_PORT_BUILDING_DLL)
    endif()

    if(EGUI_BUILD_TESTS)
      add_executable(egui_port_fbdev_tests tests/mcu/test_port_fbdev.c)
      target_link_libraries(egui_port_fbdev_tests PRIVATE egui::port_fbdev)
      target_compile_options(egui_port_fbdev_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
      target_link_options(egui_port_fbdev_tests PRIVATE ${EGUI_SAN_FLAGS})
      add_test(NAME egui_port_fbdev_tests COMMAND egui_port_fbdev_tests)
    endif()
  endif()
endif()

if(EGUI_BUILD_SIM OR EGUI_BUILD_DESKTOP)
  egui_find_sdl2()
endif()

# ---- SDL2 simulator -------------------------------------------------------
if(EGUI_BUILD_SIM)
  if(NOT TARGET SDL2::SDL2)
    message(FATAL_ERROR "SDL2 not found: required for simulator")
  endif()
  add_library(egui_port_sim ${EGUI_LIB_TYPE} port/sim/port_sdl2.c)
  add_library(egui::port_sim ALIAS egui_port_sim)
  set_target_properties(egui_port_sim PROPERTIES EXPORT_NAME port_sim)
  target_include_directories(egui_port_sim
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/port/sim>
      $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/egui/port/sim>)
  target_link_libraries(egui_port_sim PUBLIC egui_core PRIVATE SDL2::SDL2)
  target_compile_options(egui_port_sim PRIVATE ${EGUI_SIM_WARN} ${EGUI_SAN_FLAGS})
  target_link_options(egui_port_sim PUBLIC ${EGUI_SAN_FLAGS})
  if(EGUI_BUILD_SHARED)
    set_target_properties(egui_port_sim PROPERTIES
      C_VISIBILITY_PRESET hidden
      VISIBILITY_INLINES_HIDDEN ON
      VERSION ${PROJECT_VERSION}
      SOVERSION ${PROJECT_VERSION_MAJOR})
    target_compile_definitions(egui_port_sim PRIVATE EGUI_PORT_BUILDING_DLL)
  endif()

  add_executable(egui_sim examples/mcu_demo/main.c)
  target_include_directories(egui_sim PRIVATE ${GEN_DIR})
  target_link_libraries(egui_sim PRIVATE egui::port_sim)
  target_compile_options(egui_sim PRIVATE ${EGUI_SIM_WARN} ${EGUI_SAN_FLAGS})
  add_dependencies(egui_sim egui_gen)

  # Phone demo: home screen + 6 apps
  set(PHONE_CSS ${CMAKE_CURRENT_SOURCE_DIR}/examples/mcu_phone/phone.css)
  set(PHONE_STYLE_H ${GEN_DIR}/phone_style.h)
  egui_add_css(
    OUTPUT ${PHONE_STYLE_H}
    INPUT ${PHONE_CSS}
    PREFIX g_phone
    COMMENT "css2c: phone.css -> phone_style.h (MCU 16-class)")
  add_custom_target(phone_gen DEPENDS ${PHONE_STYLE_H})

  add_executable(egui_phone examples/mcu_phone/phone_demo.c)
  target_include_directories(egui_phone PRIVATE ${GEN_DIR})
  target_link_libraries(egui_phone PRIVATE egui::port_sim)
  target_compile_options(egui_phone PRIVATE ${EGUI_SIM_WARN} ${EGUI_SAN_FLAGS})
  add_dependencies(egui_phone phone_gen egui_gen)
  if(EGUI_BUILD_TESTS)
    add_test(NAME egui_sim_headless
             COMMAND ${Python3_EXECUTABLE} -c
             "import subprocess, sys, pathlib; p = pathlib.Path(sys.argv[2]); subprocess.check_call([sys.argv[1], '--headless', '--key', 'tab', '--key', 'enter', '--key', 'd', '--dump', str(p)]); data = p.read_bytes(); hdr = b'P6\\n320 240\\n255\\n'; assert data.startswith(hdr) and len(data) == len(hdr) + 320 * 240 * 3; p.unlink()"
             $<TARGET_FILE:egui_sim>
             ${CMAKE_CURRENT_BINARY_DIR}/headless_smoke.ppm)
    add_test(NAME egui_phone_headless
             COMMAND ${Python3_EXECUTABLE} -c
             "import subprocess, sys, pathlib; p = pathlib.Path(sys.argv[2]); subprocess.check_call([sys.argv[1], '--headless', '--swipe', '260,110,40,110', '--tick', '200', '--app', 'weather', '--tick', '400', '--swipe', '30,130,240,130', '--tick', '200', '--click', '160,10', '--tick', '220', '--dump', str(p)]); data = p.read_bytes(); hdr = b'P6\\n320 240\\n255\\n'; assert data.startswith(hdr) and len(data) == len(hdr) + 320 * 240 * 3; body = data[len(hdr):]; assert len(set(body)) > 16; p.unlink()"
             $<TARGET_FILE:egui_phone>
             ${CMAKE_CURRENT_BINARY_DIR}/phone_headless_smoke.ppm)
  endif()

  if(EGUI_BUILD_WIDGET_DEMOS)
    set(WIDGETS_CSS ${CMAKE_CURRENT_SOURCE_DIR}/examples/widgets/widgets.css)
    set(WIDGETS_STYLE_H ${GEN_DIR}/widgets_style.h)
    egui_add_css(
      OUTPUT ${WIDGETS_STYLE_H}
      INPUT ${WIDGETS_CSS}
      PREFIX g_wstyle
      COMMENT "css2c: widgets.css -> widgets_style.h (MCU 16-class)")
    add_custom_target(egui_widgets_gen DEPENDS ${WIDGETS_STYLE_H})

    file(GLOB EGUI_WIDGET_DEMO_SRCS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/examples/widgets/demo_*.c")
    list(SORT EGUI_WIDGET_DEMO_SRCS)
    set(EGUI_WIDGET_DEMO_BINS "")
    foreach(DEMO_SRC IN LISTS EGUI_WIDGET_DEMO_SRCS)
      get_filename_component(DEMO_STEM ${DEMO_SRC} NAME_WE)
      set(DEMO_TGT "egui_${DEMO_STEM}")
      add_executable(${DEMO_TGT} ${DEMO_SRC})
      target_include_directories(${DEMO_TGT} PRIVATE ${GEN_DIR} examples/widgets)
      target_link_libraries(${DEMO_TGT} PRIVATE egui::port_sim)
      target_compile_options(${DEMO_TGT} PRIVATE ${EGUI_SIM_WARN} ${EGUI_SAN_FLAGS})
      add_dependencies(${DEMO_TGT} egui_widgets_gen egui_gen)
      list(APPEND EGUI_WIDGET_DEMO_BINS $<TARGET_FILE:${DEMO_TGT}>)
    endforeach()

    if(EGUI_BUILD_TESTS AND EGUI_WIDGET_DEMO_BINS)
      add_test(NAME egui_widget_demos_headless
               COMMAND ${Python3_EXECUTABLE} -c
               "import subprocess, sys, pathlib; p = pathlib.Path(sys.argv[1]); hdr = b'P6\\n320 240\\n255\\n'; bins = sys.argv[2:]; [subprocess.check_call([b, '--headless', '--tick', '120', '--dump', str(p)]) or (lambda d: (_ for _ in ()).throw(AssertionError(b)) if not (d.startswith(hdr) and len(d) == len(hdr) + 320 * 240 * 3 and len(set(d[len(hdr):])) > 8) else None)(p.read_bytes()) for b in bins]; p.unlink(missing_ok=True); print(f'verified {len(bins)} widget demos')"
               ${CMAKE_CURRENT_BINARY_DIR}/widget_demo_smoke.ppm
               ${EGUI_WIDGET_DEMO_BINS})
    endif()
  endif()
endif()

# ---- PC desktop tests & native demo ---------------------------------------
if(EGUI_BUILD_DESKTOP)
  if(TARGET SDL2::SDL2)
    find_package(OpenGL QUIET)
    add_library(egui_port_desktop ${EGUI_LIB_TYPE}
      port/desktop/port_pc_sdl2.c
      port/desktop/port_pc_gpu.c)
    add_library(egui::port_desktop ALIAS egui_port_desktop)
    set_target_properties(egui_port_desktop PROPERTIES EXPORT_NAME port_desktop)
    target_include_directories(egui_port_desktop
      PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/port/desktop>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/egui/port/desktop>)
    target_link_libraries(egui_port_desktop PUBLIC egui_desktop PRIVATE SDL2::SDL2)
    if(TARGET OpenGL::GL)
      target_link_libraries(egui_port_desktop PRIVATE OpenGL::GL)
      if(UNIX)
        target_link_libraries(egui_port_desktop PRIVATE m)
      endif()
      target_compile_definitions(egui_port_desktop PRIVATE EGUI_HAVE_GL=1)
    endif()
    target_compile_options(egui_port_desktop PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
    target_link_options(egui_port_desktop PUBLIC ${EGUI_SAN_FLAGS})
    if(EGUI_BUILD_SHARED)
      set_target_properties(egui_port_desktop PROPERTIES
        C_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR})
      target_compile_definitions(egui_port_desktop PRIVATE EGUI_PORT_BUILDING_DLL)
    endif()
  endif()

  add_library(egui_css_dev ${EGUI_LIB_TYPE} port/desktop/egui_css_hotreload.c)
  add_library(egui::css_dev ALIAS egui_css_dev)
  set_target_properties(egui_css_dev PROPERTIES EXPORT_NAME css_dev)
  target_include_directories(egui_css_dev
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/port/desktop>
      $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/egui/port/desktop>)
  target_link_libraries(egui_css_dev PUBLIC egui_desktop)
  target_compile_options(egui_css_dev PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  target_link_options(egui_css_dev PUBLIC ${EGUI_SAN_FLAGS})
  if(EGUI_BUILD_SHARED)
    set_target_properties(egui_css_dev PROPERTIES
      C_VISIBILITY_PRESET hidden
      VISIBILITY_INLINES_HIDDEN ON
      VERSION ${PROJECT_VERSION}
      SOVERSION ${PROJECT_VERSION_MAJOR})
    target_compile_definitions(egui_css_dev PRIVATE EGUI_PORT_BUILDING_DLL)
  endif()

  if(EGUI_BUILD_TESTS)
    add_executable(egui_css_hotreload_tests tests/desktop/test_css_hotreload.c)
    target_link_libraries(egui_css_hotreload_tests PRIVATE egui::css_dev)
    target_compile_definitions(egui_css_hotreload_tests
      PRIVATE EGUI_TEST_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_options(egui_css_hotreload_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
    target_link_options(egui_css_hotreload_tests PRIVATE ${EGUI_SAN_FLAGS})
    add_test(NAME egui_css_hotreload_tests COMMAND egui_css_hotreload_tests)
  endif()

  add_library(egui_port_wasm ${EGUI_LIB_TYPE}
    port/wasm/port_wasm.c)
  add_library(egui::port_wasm ALIAS egui_port_wasm)
  set_target_properties(egui_port_wasm PROPERTIES EXPORT_NAME port_wasm)
  target_include_directories(egui_port_wasm
    PUBLIC
      $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/port/wasm>
      $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/egui/port/wasm>)
  target_link_libraries(egui_port_wasm PUBLIC egui_desktop)
  target_compile_options(egui_port_wasm PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  target_link_options(egui_port_wasm PUBLIC ${EGUI_SAN_FLAGS})
  if(EGUI_BUILD_SHARED)
    set_target_properties(egui_port_wasm PROPERTIES
      C_VISIBILITY_PRESET hidden
      VISIBILITY_INLINES_HIDDEN ON
      VERSION ${PROJECT_VERSION}
      SOVERSION ${PROJECT_VERSION_MAJOR})
    target_compile_definitions(egui_port_wasm PRIVATE EGUI_PORT_BUILDING_DLL)
  endif()

  if(EMSCRIPTEN OR EGUI_BUILD_WASM_DEMO)
    egui_find_python()
    set(WASM_STYLE_OUT ${GEN_DIR}/wasm_style.h)
    egui_add_css(
      OUTPUT ${WASM_STYLE_OUT}
      INPUT ${CMAKE_CURRENT_SOURCE_DIR}/examples/mcu_demo/ui.css
      PREFIX g_ui
      DESKTOP
      COMMENT "css2c: compiling examples/mcu_demo/ui.css (wasm 32-bit)")
    add_custom_target(egui_wasm_gen DEPENDS ${WASM_STYLE_OUT})
    add_executable(egui_wasm_demo examples/wasm_demo/main.c)
    target_include_directories(egui_wasm_demo PRIVATE ${GEN_DIR})
    target_link_libraries(egui_wasm_demo PRIVATE egui::port_wasm)
    target_compile_options(egui_wasm_demo PRIVATE ${EGUI_WARN})
    add_dependencies(egui_wasm_demo egui_gen egui_wasm_gen)
    if(EMSCRIPTEN)
      target_link_options(egui_wasm_demo PRIVATE
        "-sEXPORTED_RUNTIME_METHODS=ccall"
        "-sEXPORTED_FUNCTIONS=_main,_demo_init,_demo_frame,_demo_pointer,_demo_wheel,_demo_key,_demo_text,_demo_resize")
    endif()
  endif()

  if(EGUI_BUILD_TESTS)
    add_executable(egui_port_wasm_tests tests/desktop/test_port_wasm.c)
    target_link_libraries(egui_port_wasm_tests PRIVATE egui::port_wasm)
    target_compile_options(egui_port_wasm_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
    target_link_options(egui_port_wasm_tests PRIVATE ${EGUI_SAN_FLAGS})
    add_test(NAME egui_port_wasm_tests COMMAND egui_port_wasm_tests)

    find_package(Threads REQUIRED)
    add_executable(egui_desktop_tests
      tests/desktop/test_desktop.c
      tests/desktop/test_desktop_core.c
      tests/desktop/test_desktop_widgets.c
      tests/desktop/test_desktop_hmi.c
      tests/desktop/test_desktop_ai.c
      tests/desktop/test_desktop_coverage.c)
    target_include_directories(egui_desktop_tests PRIVATE ${GEN_DIR})
    target_link_libraries(egui_desktop_tests PRIVATE egui_desktop Threads::Threads)
    target_compile_options(egui_desktop_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
    add_dependencies(egui_desktop_tests egui_pc_gen egui_gen)
    add_test(NAME egui_desktop_tests COMMAND egui_desktop_tests)

    if(NOT WIN32)
      add_executable(egui_agent_tests
        tests/desktop/test_agent_store.c
        examples/agent/agent_store.c
        examples/agent/agent_git.c)
      target_include_directories(egui_agent_tests PRIVATE include examples/agent)
      target_compile_options(egui_agent_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
      target_link_options(egui_agent_tests PRIVATE ${EGUI_SAN_FLAGS})
      add_test(NAME egui_agent_tests COMMAND egui_agent_tests)
    endif()
  endif()

  if(TARGET egui_port_desktop AND EGUI_BUILD_EXAMPLES AND NOT WIN32)
    add_executable(egui_pc_demo
      examples/pc_workbench/pc_main.c
      examples/pc_workbench/pc_worker.c)
    target_include_directories(egui_pc_demo PRIVATE ${GEN_DIR})
    target_link_libraries(egui_pc_demo PRIVATE egui::port_desktop SDL2::SDL2)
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

    add_executable(egui_agent
      examples/agent/agent_main.c
      examples/agent/agent_store.c
      examples/agent/agent_git.c
      examples/pc_workbench/pc_worker.c)
    target_include_directories(egui_agent PRIVATE ${GEN_DIR} examples/pc_workbench)
    target_link_libraries(egui_agent PRIVATE egui::port_desktop SDL2::SDL2)
    target_compile_options(egui_agent PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
    add_dependencies(egui_agent egui_agent_gen egui_gen)

    if(EGUI_BUILD_TESTS)
      add_test(NAME egui_agent_headless
               COMMAND ${Python3_EXECUTABLE} -c
               "import subprocess, sys, pathlib; p = pathlib.Path(sys.argv[2]); subprocess.check_call([sys.argv[1], '--headless', '--size', '1040x720', '--drop', '/tmp/egui_core.c', '--ai-prompt', '/diff', '--wait-ai', '--toggle-sidebar', '--toggle-sidebar', '--cmd-palette', '--theme', 'dark', '--dump', str(p)]); data = p.read_bytes(); hdr = b'P6\\n1040 720\\n255\\n'; assert data.startswith(hdr) and len(data) == len(hdr) + 1040 * 720 * 3; p.unlink()"
               $<TARGET_FILE:egui_agent>
               ${CMAKE_CURRENT_BINARY_DIR}/agent_headless_smoke.ppm)
    endif()
  endif()
  if(TARGET SDL2::SDL2 AND EGUI_BUILD_TESTS AND NOT WIN32)
    add_executable(egui_worker_tests
      tests/desktop/test_pc_worker.c
      examples/pc_workbench/pc_worker.c)
    target_include_directories(egui_worker_tests PRIVATE include examples/pc_workbench)
    target_link_libraries(egui_worker_tests PRIVATE egui_desktop SDL2::SDL2)
    target_compile_options(egui_worker_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
    add_test(NAME egui_worker_tests COMMAND egui_worker_tests)
  endif()
  if(TARGET egui_port_desktop AND EGUI_BUILD_TESTS)
    add_executable(egui_multi_window_tests tests/desktop/test_multi_window.c)
    target_link_libraries(egui_multi_window_tests PRIVATE egui::port_desktop)
    target_compile_options(egui_multi_window_tests PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
    target_link_options(egui_multi_window_tests PRIVATE ${EGUI_SAN_FLAGS})
    add_test(NAME egui_multi_window_tests COMMAND egui_multi_window_tests)
  endif()
endif()

if(EGUI_BUILD_TESTS)
  add_executable(egui_fuzz_markdown_smoke tests/fuzz/fuzz_markdown.c)
  target_link_libraries(egui_fuzz_markdown_smoke PRIVATE egui_core)
  target_compile_definitions(egui_fuzz_markdown_smoke PRIVATE EGUI_FUZZ_SMOKE)
  target_compile_options(egui_fuzz_markdown_smoke PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  add_test(NAME egui_fuzz_markdown_smoke COMMAND egui_fuzz_markdown_smoke)

  add_executable(egui_fuzz_utf8_smoke tests/fuzz/fuzz_utf8.c)
  target_include_directories(egui_fuzz_utf8_smoke PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(egui_fuzz_utf8_smoke PRIVATE egui_core_min)
  target_compile_definitions(egui_fuzz_utf8_smoke PRIVATE EGUI_FUZZ_SMOKE)
  target_compile_options(egui_fuzz_utf8_smoke PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  add_test(NAME egui_fuzz_utf8_smoke COMMAND egui_fuzz_utf8_smoke)

  add_executable(egui_fuzz_richtext_smoke tests/fuzz/fuzz_richtext.c)
  target_link_libraries(egui_fuzz_richtext_smoke PRIVATE egui_core)
  target_compile_definitions(egui_fuzz_richtext_smoke PRIVATE EGUI_FUZZ_SMOKE)
  target_compile_options(egui_fuzz_richtext_smoke PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  add_test(NAME egui_fuzz_richtext_smoke COMMAND egui_fuzz_richtext_smoke)

  include(CheckLanguage)
  check_language(CXX)
  if(CMAKE_CXX_COMPILER)
    enable_language(CXX)
    if(MSVC)
      set(EGUI_CXX_OPTS /W4 /utf-8 /EHs-c- /GR-)
    else()
      set(EGUI_CXX_OPTS -Wall -Wextra -Wshadow -Wconversion -Werror -fno-exceptions -fno-rtti)
    endif()
    add_executable(egui_cpp_mcu_tests tests/cpp/test_egui_cpp.cpp)
    target_link_libraries(egui_cpp_mcu_tests PRIVATE egui_core)
    set_target_properties(egui_cpp_mcu_tests PROPERTIES
      CXX_STANDARD 20
      CXX_STANDARD_REQUIRED ON
      CXX_EXTENSIONS OFF)
    target_compile_options(egui_cpp_mcu_tests PRIVATE ${EGUI_CXX_OPTS} ${EGUI_SAN_FLAGS})
    target_link_options(egui_cpp_mcu_tests PRIVATE ${EGUI_SAN_FLAGS})
    add_test(NAME egui_cpp_mcu_tests COMMAND egui_cpp_mcu_tests)

    if(TARGET egui_desktop)
      add_executable(egui_cpp_desktop_tests tests/cpp/test_egui_cpp.cpp)
      target_link_libraries(egui_cpp_desktop_tests PRIVATE egui_desktop)
      set_target_properties(egui_cpp_desktop_tests PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF)
      target_compile_options(egui_cpp_desktop_tests PRIVATE ${EGUI_CXX_OPTS} ${EGUI_SAN_FLAGS})
      target_link_options(egui_cpp_desktop_tests PRIVATE ${EGUI_SAN_FLAGS})
      add_test(NAME egui_cpp_desktop_tests COMMAND egui_cpp_desktop_tests)
    endif()
  endif()

  if(TARGET egui_sim OR TARGET egui_phone OR TARGET egui_pc_demo OR TARGET egui_agent)
    set(EGUI_VIS_ARGS)
    if(TARGET egui_sim)
      list(APPEND EGUI_VIS_ARGS --sim $<TARGET_FILE:egui_sim>)
    endif()
    if(TARGET egui_phone)
      list(APPEND EGUI_VIS_ARGS --phone $<TARGET_FILE:egui_phone>)
    endif()
    if(TARGET egui_pc_demo)
      list(APPEND EGUI_VIS_ARGS --pc-demo $<TARGET_FILE:egui_pc_demo>)
    endif()
    if(TARGET egui_agent)
      list(APPEND EGUI_VIS_ARGS --agent $<TARGET_FILE:egui_agent>)
    endif()
    add_test(NAME egui_visual_regression
             COMMAND ${Python3_EXECUTABLE}
                     ${CMAKE_CURRENT_SOURCE_DIR}/tests/tools/test_visual_regression.py
                     ${EGUI_VIS_ARGS})
  endif()
endif()

if(EGUI_BUILD_BENCHMARKS)
  add_executable(egui_bench_mcu benchmarks/bench_egui.c)
  target_include_directories(egui_bench_mcu PRIVATE ${GEN_DIR})
  target_link_libraries(egui_bench_mcu PRIVATE egui_core)
  target_compile_options(egui_bench_mcu PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
  target_link_options(egui_bench_mcu PRIVATE ${EGUI_SAN_FLAGS})
  add_dependencies(egui_bench_mcu egui_gen)

  set(EGUI_BENCH_ARGS --smoke --mcu $<TARGET_FILE:egui_bench_mcu>)
  if(TARGET egui_desktop)
    add_executable(egui_bench_desktop benchmarks/bench_egui.c)
    target_include_directories(egui_bench_desktop PRIVATE ${GEN_DIR})
    target_link_libraries(egui_bench_desktop PRIVATE egui_desktop)
    target_compile_options(egui_bench_desktop PRIVATE ${EGUI_WARN} ${EGUI_SAN_FLAGS})
    target_link_options(egui_bench_desktop PRIVATE ${EGUI_SAN_FLAGS})
    add_dependencies(egui_bench_desktop egui_pc_gen egui_gen)
    list(APPEND EGUI_BENCH_ARGS --desktop $<TARGET_FILE:egui_bench_desktop>)
  endif()

  if(EGUI_BUILD_TESTS)
    add_test(NAME egui_benchmarks_smoke
             COMMAND ${Python3_EXECUTABLE}
                     ${CMAKE_CURRENT_SOURCE_DIR}/scripts/run_benchmarks.py
                     ${EGUI_BENCH_ARGS})
  endif()
endif()

# ---- install & package config ---------------------------------------------
if(EGUI_INSTALL)
  include(CMakePackageConfigHelpers)

  set(_egui_install_targets egui_core)
  set(EGUI_HAS_DESKTOP OFF)
  set(EGUI_HAS_FREETYPE OFF)
  set(EGUI_HAS_FONTCONFIG OFF)
  set(EGUI_HAS_PORT_DESKTOP OFF)
  set(EGUI_HAS_PORT_SIM OFF)
  set(EGUI_HAS_OPENGL OFF)

  if(TARGET egui_desktop)
    list(APPEND _egui_install_targets egui_desktop)
    set(EGUI_HAS_DESKTOP ON)
    if(EGUI_FOUND_FREETYPE)
      set(EGUI_HAS_FREETYPE ON)
    endif()
    if(EGUI_FOUND_FONTCONFIG)
      set(EGUI_HAS_FONTCONFIG ON)
    endif()
  endif()
  if(TARGET egui_css_dev)
    list(APPEND _egui_install_targets egui_css_dev)
    install(FILES port/desktop/egui_css_hotreload.h
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/egui/port/desktop)
  endif()
  if(TARGET egui_port_fbdev)
    list(APPEND _egui_install_targets egui_port_fbdev)
    install(FILES port/linux/fbdev_port.h
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/egui/port/linux)
  endif()
  if(TARGET egui_port_wasm)
    list(APPEND _egui_install_targets egui_port_wasm)
    install(FILES port/wasm/wasm_port.h
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/egui/port/wasm)
  endif()
  if(TARGET egui_port_desktop)
    list(APPEND _egui_install_targets egui_port_desktop)
    set(EGUI_HAS_PORT_DESKTOP ON)
    if(TARGET OpenGL::GL)
      set(EGUI_HAS_OPENGL ON)
    endif()
    install(FILES port/desktop/pc_port.h
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/egui/port/desktop)
  endif()
  if(TARGET egui_port_sim)
    list(APPEND _egui_install_targets egui_port_sim)
    set(EGUI_HAS_PORT_SIM ON)
    install(FILES port/sim/sim_port.h
            DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/egui/port/sim)
  endif()

  install(TARGETS ${_egui_install_targets}
          EXPORT eguiTargets
          ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
          LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
          RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

  install(DIRECTORY include/
          DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

  set(EGUI_TOOLS_INSTALL_DIR ${CMAKE_INSTALL_DATADIR}/egui/tools)
  install(FILES tools/css2c.py tools/font2c.py tools/img2c.py tools/ui2c.py
          DESTINATION ${EGUI_TOOLS_INSTALL_DIR})

  set(EGUI_CMAKE_INSTALL_DIR ${CMAKE_INSTALL_LIBDIR}/cmake/egui)
  install(FILES cmake/egui_assets.cmake cmake/egui_deps.cmake
          DESTINATION ${EGUI_CMAKE_INSTALL_DIR})

  install(EXPORT eguiTargets
          FILE eguiTargets.cmake
          NAMESPACE egui::
          DESTINATION ${EGUI_CMAKE_INSTALL_DIR})

  configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/eguiConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/eguiConfig.cmake
    INSTALL_DESTINATION ${EGUI_CMAKE_INSTALL_DIR}
    PATH_VARS EGUI_TOOLS_INSTALL_DIR)

  write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/eguiConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)

  install(FILES
          ${CMAKE_CURRENT_BINARY_DIR}/eguiConfig.cmake
          ${CMAKE_CURRENT_BINARY_DIR}/eguiConfigVersion.cmake
          DESTINATION ${EGUI_CMAKE_INSTALL_DIR})

  set(EGUI_PC_SHARED_CFLAGS "")
  if(EGUI_BUILD_SHARED)
    set(EGUI_PC_SHARED_CFLAGS "-DEGUI_SHARED")
  endif()
  configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/egui.pc.in
    ${CMAKE_CURRENT_BINARY_DIR}/egui.pc
    @ONLY)
  install(FILES ${CMAKE_CURRENT_BINARY_DIR}/egui.pc
          DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)

  if(TARGET egui_desktop)
    set(EGUI_PC_DESKTOP_CFLAGS "")
    set(EGUI_PC_DESKTOP_REQUIRES "")
    if(EGUI_HAS_FREETYPE)
      set(EGUI_PC_DESKTOP_CFLAGS "-DEGUI_USE_FREETYPE=1")
      set(EGUI_PC_DESKTOP_REQUIRES "freetype2")
      if(EGUI_HAS_FONTCONFIG)
        set(EGUI_PC_DESKTOP_REQUIRES "freetype2 fontconfig")
      endif()
    endif()
    configure_file(
      ${CMAKE_CURRENT_SOURCE_DIR}/cmake/egui-desktop.pc.in
      ${CMAKE_CURRENT_BINARY_DIR}/egui-desktop.pc
      @ONLY)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/egui-desktop.pc
            DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
  endif()
endif()
