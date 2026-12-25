if(CONFIG_EGUI)
  include(${CMAKE_CURRENT_LIST_DIR}/../cmake/egui_sources.cmake)

  zephyr_library_named(egui)
  zephyr_library_compile_options(-std=c11)
  zephyr_include_directories(${CMAKE_CURRENT_LIST_DIR}/../include)
  zephyr_library_include_directories(${CMAKE_CURRENT_LIST_DIR}/../src)

  foreach(_egui_src IN LISTS EGUI_COMMON_SRCS)
    zephyr_library_sources(${CMAKE_CURRENT_LIST_DIR}/../${_egui_src})
  endforeach()
endif()
