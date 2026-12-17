# AOT asset compilation helpers for eGUI (CSS -> C, TTF/mono -> C, Image/icon -> C).

function(_egui_resolve_tools_dir out_var)
  if(DEFINED EGUI_TOOLS_DIR AND EXISTS "${EGUI_TOOLS_DIR}/css2c.py")
    set(${out_var} "${EGUI_TOOLS_DIR}" PARENT_SCOPE)
    return()
  endif()
  set(_candidates
    "${CMAKE_CURRENT_LIST_DIR}/../tools"
    "${CMAKE_CURRENT_LIST_DIR}/tools"
    "${CMAKE_CURRENT_LIST_DIR}/../../../share/egui/tools")
  foreach(_dir IN LISTS _candidates)
    get_filename_component(_abs "${_dir}" ABSOLUTE)
    if(EXISTS "${_abs}/css2c.py")
      set(${out_var} "${_abs}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  message(FATAL_ERROR "eGUI: could not locate AOT tools directory (css2c.py)")
endfunction()

macro(_egui_ensure_python)
  if(NOT COMMAND egui_find_python)
    include("${CMAKE_CURRENT_LIST_DIR}/egui_deps.cmake")
  endif()
  egui_find_python()
endmacro()

# egui_add_css(
#   OUTPUT <header.h>
#   INPUT <style.css>
#   [PREFIX <g_ui>]
#   [CLASSES_FROM <base.css>]
#   [NO_CLASS_MACROS]
#   [COLOR_FORMAT rgb565|argb8888]
#   [CLASS_BITS 16|32]
#   [DESKTOP]
#   [COMMENT <text>])
function(egui_add_css)
  cmake_parse_arguments(ARG
    "NO_CLASS_MACROS;DESKTOP"
    "OUTPUT;INPUT;PREFIX;CLASSES_FROM;COLOR_FORMAT;CLASS_BITS;COMMENT"
    ""
    ${ARGN})
  if(NOT ARG_OUTPUT OR NOT ARG_INPUT)
    message(FATAL_ERROR "egui_add_css: OUTPUT and INPUT are required")
  endif()

  _egui_ensure_python()
  _egui_resolve_tools_dir(_tools_dir)

  if(NOT ARG_PREFIX)
    set(ARG_PREFIX "g_ui")
  endif()
  if(ARG_DESKTOP)
    if(NOT ARG_COLOR_FORMAT)
      set(ARG_COLOR_FORMAT "argb8888")
    endif()
    if(NOT ARG_CLASS_BITS)
      set(ARG_CLASS_BITS "32")
    endif()
  else()
    if(NOT ARG_COLOR_FORMAT)
      set(ARG_COLOR_FORMAT "rgb565")
    endif()
    if(NOT ARG_CLASS_BITS)
      set(ARG_CLASS_BITS "16")
    endif()
  endif()

  get_filename_component(_out_dir "${ARG_OUTPUT}" DIRECTORY)
  if(_out_dir)
    file(MAKE_DIRECTORY "${_out_dir}")
  endif()

  set(_cmd
    "${Python3_EXECUTABLE}" "${_tools_dir}/css2c.py"
    --prefix "${ARG_PREFIX}"
    --color-format "${ARG_COLOR_FORMAT}"
    --class-bits "${ARG_CLASS_BITS}")
  set(_deps "${_tools_dir}/css2c.py" "${ARG_INPUT}")

  if(ARG_CLASSES_FROM)
    list(APPEND _cmd --classes-from "${ARG_CLASSES_FROM}")
    list(APPEND _deps "${ARG_CLASSES_FROM}")
  endif()
  if(ARG_NO_CLASS_MACROS)
    list(APPEND _cmd --no-class-macros)
  endif()
  list(APPEND _cmd "${ARG_INPUT}" "${ARG_OUTPUT}")

  if(NOT ARG_COMMENT)
    set(ARG_COMMENT "css2c: compiling ${ARG_INPUT}")
  endif()

  add_custom_command(
    OUTPUT "${ARG_OUTPUT}"
    COMMAND ${_cmd}
    DEPENDS ${_deps}
    COMMENT "${ARG_COMMENT}"
    VERBATIM)
endfunction()

# egui_add_font(
#   OUTPUT <font.h>
#   [NAME <g_font>]
#   [TTF <font.ttf>]
#   [SIZE <px>]
#   [RANGE <0x20-0x7E>]
#   [FALLBACK_MONO]
#   [COMMENT <text>])
function(egui_add_font)
  cmake_parse_arguments(ARG
    "FALLBACK_MONO"
    "OUTPUT;NAME;TTF;SIZE;RANGE;BPP;CHARSET;CHARSET_FILE;COMMENT"
    ""
    ${ARGN})
  if(NOT ARG_OUTPUT)
    message(FATAL_ERROR "egui_add_font: OUTPUT is required")
  endif()

  _egui_ensure_python()
  _egui_resolve_tools_dir(_tools_dir)

  if(NOT ARG_NAME)
    set(ARG_NAME "g_font")
  endif()
  if(NOT ARG_SIZE)
    set(ARG_SIZE "14")
  endif()

  get_filename_component(_out_dir "${ARG_OUTPUT}" DIRECTORY)
  if(_out_dir)
    file(MAKE_DIRECTORY "${_out_dir}")
  endif()

  set(_deps "${_tools_dir}/font2c.py")
  if(NOT ARG_FALLBACK_MONO AND ARG_TTF AND EXISTS "${ARG_TTF}")
    set(_cmd
      "${EGUI_PYTHON}" "${_tools_dir}/font2c.py"
      --ttf "${ARG_TTF}"
      --size "${ARG_SIZE}"
      --name "${ARG_NAME}"
      --out "${ARG_OUTPUT}")
    list(APPEND _deps "${ARG_TTF}")
    if(NOT ARG_COMMENT)
      set(ARG_COMMENT "font2c: baking ${ARG_TTF} (${ARG_SIZE}px)")
    endif()
  else()
    set(_cmd
      "${Python3_EXECUTABLE}" "${_tools_dir}/font2c.py"
      --fallback-mono
      --name "${ARG_NAME}"
      --out "${ARG_OUTPUT}")
    if(NOT ARG_COMMENT)
      set(ARG_COMMENT "font2c: using built-in fallback font")
    endif()
  endif()
  if(ARG_RANGE)
    list(APPEND _cmd --range "${ARG_RANGE}")
  endif()
  if(ARG_BPP)
    list(APPEND _cmd --bpp "${ARG_BPP}")
  endif()
  if(ARG_CHARSET)
    list(APPEND _cmd --charset "${ARG_CHARSET}")
  endif()
  if(ARG_CHARSET_FILE)
    list(APPEND _cmd --charset-file "${ARG_CHARSET_FILE}")
    list(APPEND _deps "${ARG_CHARSET_FILE}")
  endif()

  add_custom_command(
    OUTPUT "${ARG_OUTPUT}"
    COMMAND ${_cmd}
    DEPENDS ${_deps}
    COMMENT "${ARG_COMMENT}"
    VERBATIM)
endfunction()

# egui_add_image(
#   OUTPUT <image.h>
#   NAME <symbol>
#   (INPUT <path> | BUILTIN_ICON <logo|info|warn|check>)
#   [FORMAT rgb565|argb8888|a8]
#   [SIZE <WxH>]
#   [COMMENT <text>])
function(egui_add_image)
  cmake_parse_arguments(ARG
    ""
    "OUTPUT;NAME;INPUT;BUILTIN_ICON;FORMAT;SIZE;COMMENT"
    ""
    ${ARGN})
  if(NOT ARG_OUTPUT OR NOT ARG_NAME)
    message(FATAL_ERROR "egui_add_image: OUTPUT and NAME are required")
  endif()
  if(NOT ARG_INPUT AND NOT ARG_BUILTIN_ICON)
    message(FATAL_ERROR "egui_add_image: either INPUT or BUILTIN_ICON is required")
  endif()

  _egui_ensure_python()
  _egui_resolve_tools_dir(_tools_dir)

  get_filename_component(_out_dir "${ARG_OUTPUT}" DIRECTORY)
  if(_out_dir)
    file(MAKE_DIRECTORY "${_out_dir}")
  endif()

  set(_cmd
    "${EGUI_PYTHON}" "${_tools_dir}/img2c.py"
    --name "${ARG_NAME}"
    --out "${ARG_OUTPUT}")
  set(_deps "${_tools_dir}/img2c.py")

  if(ARG_FORMAT)
    list(APPEND _cmd --format "${ARG_FORMAT}")
  endif()
  if(ARG_SIZE)
    list(APPEND _cmd --size "${ARG_SIZE}")
  endif()
  if(ARG_BUILTIN_ICON)
    list(APPEND _cmd --builtin-icon "${ARG_BUILTIN_ICON}")
  else()
    list(APPEND _cmd --in "${ARG_INPUT}")
    list(APPEND _deps "${ARG_INPUT}")
  endif()

  if(NOT ARG_COMMENT)
    set(ARG_COMMENT "img2c: generating ${ARG_OUTPUT}")
  endif()

  add_custom_command(
    OUTPUT "${ARG_OUTPUT}"
    COMMAND ${_cmd}
    DEPENDS ${_deps}
    COMMENT "${ARG_COMMENT}"
    VERBATIM)
endfunction()

# egui_add_ui(
#   OUTPUT <ui.h>
#   INPUT <in.ui>
#   [CSS <style.css>...]
#   [PREFIX <sym>]
#   [DESKTOP]
#   [CLASS_BITS <16|32>]
#   [COMMENT <text>])
function(egui_add_ui)
  cmake_parse_arguments(ARG
    "DESKTOP"
    "OUTPUT;INPUT;PREFIX;CLASS_BITS;COMMENT"
    "CSS"
    ${ARGN})
  if(NOT ARG_OUTPUT OR NOT ARG_INPUT)
    message(FATAL_ERROR "egui_add_ui: OUTPUT and INPUT are required")
  endif()

  _egui_ensure_python()
  _egui_resolve_tools_dir(_tools_dir)

  get_filename_component(_out_dir "${ARG_OUTPUT}" DIRECTORY)
  if(_out_dir)
    file(MAKE_DIRECTORY "${_out_dir}")
  endif()

  set(_cmd
    "${EGUI_PYTHON}" "${_tools_dir}/ui2c.py"
    --out "${ARG_OUTPUT}")
  set(_deps "${_tools_dir}/ui2c.py" "${ARG_INPUT}")

  if(ARG_PREFIX)
    list(APPEND _cmd --prefix "${ARG_PREFIX}")
  endif()
  if(ARG_DESKTOP)
    list(APPEND _cmd --desktop)
  elseif(ARG_CLASS_BITS)
    list(APPEND _cmd --class-bits "${ARG_CLASS_BITS}")
  endif()
  foreach(_css IN LISTS ARG_CSS)
    list(APPEND _cmd --css "${_css}")
    list(APPEND _deps "${_css}")
  endforeach()
  list(APPEND _cmd "${ARG_INPUT}")

  if(NOT ARG_COMMENT)
    set(ARG_COMMENT "ui2c: compiling ${ARG_INPUT} -> ${ARG_OUTPUT}")
  endif()

  add_custom_command(
    OUTPUT "${ARG_OUTPUT}"
    COMMAND ${_cmd}
    DEPENDS ${_deps}
    COMMENT "${ARG_COMMENT}"
    VERBATIM)
endfunction()
